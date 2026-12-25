#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <mmsystem.h> // WAVEFORMATEX for dsound.h
#include <dsound.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <process.h>
#include <utility>
#include <cstring>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cwchar>

#include "../window/window_timers.hpp"
#include "mikudancestudio/globals.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/wave_audio_context.hpp"
#include "mikudancestudio/wave_data_chunk.hpp"

namespace mikudancestudio {
namespace {

static const char kMsgWaveNoSoundJp[] =
    "DirectSound\x82\xCC\x8F\x89\x8A\xFA\x89\xBB\x82\xC9\x8E\xB8\x94\x73"
    "\x82\xB5\x82\xC4\x82\xA2\x82\xE9\x82\xBD\x82\xDF\x81\x41WAV\x82\xCD"
    "\x96\xC2\x82\xE7\x82\xB9\x82\xDC\x82\xB9\x82\xF1";
// 0x52BB68: "DirectSoundエラー"
static const char kMsgWaveErrCaptionJp[] = "DirectSound\x83\x47\x83\x89\x81\x5B";
// 0x531728: "WAVE file not found"
static const char kMsgWaveNotFoundJp[] =
    "WAVE\x83\x74\x83\x40\x83\x43\x83\x8B\x82\xAA\x8C\xA9\x82\xC2\x82\xA9"
    "\x82\xE8\x82\xDC\x82\xB9\x82\xF1";
// 0x531748: "Load WAVE"
static const char kMsgWaveCaptionJp[] = "WAVE\x93\xC7\x8D\x9E";
// 0x5316D0: "WAVE(PCM)ファイルではありません"
static const char kMsgWaveNotPcmJp[] =
    "WAVE(PCM)\x83\x74\x83\x40\x83\x43\x83\x8B\x82\xC5\x82\xCD\x82\xA0"
    "\x82\xE8\x82\xDC\x82\xB9\x82\xF1";


enum class WaveOpenResult { Ready, Missing, NotPcm, Invalid };

WaveOpenResult OpenWave(WaveAudioContext& audio) {
    CloseDataFile(&audio);
    audio.format = {};
    FILE* stream = nullptr;
    if (_wfopen_s(&stream, audio.path, L"rb") != 0)
        return WaveOpenResult::Missing;
    std::unique_ptr<FILE, decltype(&std::fclose)> input(stream, std::fclose);

    // The original reader expects the PCM format at byte 20, then scans for "data".
    char signature[4];
    auto& format = audio.format;
    if (std::fread(signature, 1, 4, stream) != 4 || std::memcmp(signature, "RIFF", 4) != 0 ||
        std::fseek(stream, 20, SEEK_SET) != 0 ||
        std::fread(&format, offsetof(WAVEFORMATEX, cbSize), 1, stream) != 1 ||
        format.wFormatTag != WAVE_FORMAT_PCM)
        return WaveOpenResult::NotPcm;
    format.cbSize = sizeof(WAVEFORMATEX);
    if (!format.nChannels || !format.nBlockAlign || !format.nAvgBytesPerSec ||
        format.nAvgBytesPerSec > DSBSIZE_MAX / 2 ||
        !ScanWaveDataChunk(stream, audio.dataSize, audio.dataOffset))
        return WaveOpenResult::Invalid;
    audio.bufferBytes = static_cast<int>(format.nAvgBytesPerSec * 2);
    audio.readCursor = 0;
    audio.failureCount = 0;
    HANDLE file = CreateFileW(audio.path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return WaveOpenResult::Invalid;
    if (SetFilePointer(file, audio.dataOffset, nullptr, FILE_BEGIN) == INVALID_SET_FILE_POINTER) {
        CloseHandle(file);
        return WaveOpenResult::Invalid;
    }
    audio.fileHandle = file;
    return WaveOpenResult::Ready;
}

#ifdef _WIN64
using WaveScalar = float;
#else
using WaveScalar = double;
#endif

void MeasureColumn(WaveAudioContext& audio, int column, const signed char* data, int bytes) {
    const int stride = audio.format.nBlockAlign;
    const int channels = audio.format.nChannels == 1 ? 1 : 2;
    const int width = stride == channels ? 1 : 2;
    int low = 0, high = 0;
    for (int offset = 0; offset < bytes; offset += stride) {
        for (int channel = 0; channel < channels; ++channel) {
            const auto* p = data + offset + channel * width;
            // MMD treats both PCM bytes as signed when drawing the waveform.
            const int sample = width == 1 ? p[0] : p[0] + p[1] * 256;
            low = std::min(low, sample);
            high = std::max(high, sample);
        }
    }
    const int shift = width * 8 - 1;
    audio.waveformMax[column] = static_cast<BYTE>(((25 * high) >> shift) + 25);
    audio.waveformMin[column] = static_cast<BYTE>(((25 * low) >> shift) + 25);
}

bool BuildWaveform(WaveAudioContext& audio) {
    const int align = audio.format.nBlockAlign;
    const int channels = audio.format.nChannels == 1 ? 1 : 2;
    if (align != channels && align < channels * 2)
        return false;
    const WaveScalar rate = static_cast<WaveScalar>(audio.format.nAvgBytesPerSec);
    const int bytes = static_cast<int>(rate * 0.033333f / 13 / align) * align;
    if (bytes <= 0 || audio.dataSize / bytes == INT_MAX)
        return false;
    const int columns = audio.dataSize / bytes + 1;
    auto scratch = std::unique_ptr<signed char[]>(new (std::nothrow) signed char[bytes]{});
    auto* maxima = static_cast<BYTE*>(std::calloc(columns, 1));
    auto* minima = static_cast<BYTE*>(std::calloc(columns, 1));
    if (!scratch || !maxima || !minima) {
        std::free(maxima);
        std::free(minima);
        return false;
    }
    std::free(std::exchange(audio.waveformMax, maxima));
    std::free(std::exchange(audio.waveformMin, minima));
    audio.waveformColumns = columns;
    std::int64_t position = 0;
    for (int i = 0; i < columns; ++i) {
        const auto target = static_cast<std::int64_t>(static_cast<WaveScalar>(i) / 390 * rate);
        auto skip = (target - position) / align * align;
        while (skip > 0) {
            const int chunk = static_cast<int>(std::min<std::int64_t>(skip, bytes));
            WaveStreamFeed(&audio, scratch.get(), chunk, nullptr, 0);
            skip -= chunk;
            position += chunk;
        }
        const bool full = WaveStreamFeed(&audio, scratch.get(), bytes, nullptr, 0);
        MeasureColumn(audio, i, scratch.get(), bytes);
        if (!full)
            break;
        position += bytes;
    }
    return true;
}

bool FillBufferHalf(WaveAudioContext& audio, DWORD offset, DWORD& next) {
    auto* buffer = audio.streamingBuffer;
    void* first = nullptr;
    void* second = nullptr;
    DWORD firstBytes = 0, secondBytes = 0;
    const auto lock = [&] {
        return buffer->Lock(offset, audio.format.nAvgBytesPerSec, &first, &firstBytes, &second,
                            &secondBytes, 0);
    };
    HRESULT hr = lock();
    if (hr == DSERR_BUFFERLOST) {
        buffer->Restore();
        hr = lock();
    }
    if (FAILED(hr))
        return false;
    if (firstBytes || secondBytes)
        WaveStreamFeed(&audio, first, firstBytes, second, secondBytes);
    hr = buffer->Unlock(first, firstBytes, second, secondBytes);
    if (FAILED(hr) || (!firstBytes && !secondBytes))
        return false;
    next = (offset + firstBytes + secondBytes) % audio.bufferBytes;
    return true;
}

bool WaitForPlayCursor(WaveAudioContext& audio, DWORD offset, bool wrapped) {
    DWORD previous = 0;
    while (!audio.ReadStopFlag()) {
        DWORD cursor;
        if (FAILED(audio.streamingBuffer->GetCurrentPosition(&cursor, nullptr)))
            break;
        if (wrapped) {
            if (cursor <= previous)
                wrapped = false;
        } else if (cursor > offset) {
            return true;
        }
        previous = cursor;
        for (int i = 0; i < 10 && !audio.ReadStopFlag(); ++i)
            Sleep(10);
    }
    return false;
}

unsigned __stdcall WaveFeedThread(void* context) {
    auto& audio = *static_cast<WaveAudioContext*>(context);
    auto* buffer = audio.streamingBuffer;
    DWORD offset;
    if (FillBufferHalf(audio, 0, offset) && SUCCEEDED(buffer->Play(0, 0, DSBPLAY_LOOPING))) {
        bool wrapped = false;
        while (!audio.ReadStopFlag()) {
            DWORD next;
            if (!FillBufferHalf(audio, offset, next) || audio.failureCount > 2 ||
                !WaitForPlayCursor(audio, offset, wrapped))
                break;
            wrapped = next < offset;
            offset = next;
        }
    }
    buffer->Stop();
    audio.WriteStopFlag(2);
    return 0;
}

} // namespace

void InitAudioContext(WaveAudioContext* audio) {
    *audio = {};
}

void CloseDataFile(WaveAudioContext* audio) {
    if (!audio)
        return;
    if (HANDLE thread = std::exchange(audio->feedThread, nullptr)) {
        InterlockedCompareExchange(&audio->stopFlag, 1, 0);
        WaitForSingleObject(thread, INFINITE);
        CloseHandle(thread);
    }
    if (auto* buffer = std::exchange(audio->streamingBuffer, nullptr))
        buffer->Release();
    if (auto* stream = std::exchange(audio->parseStream, nullptr))
        std::fclose(stream);
    if (HANDLE file = std::exchange(audio->fileHandle, nullptr))
        CloseHandle(file);
}

bool WaveStreamRead(WaveAudioContext* audio, void* buffer, int bytes) {
    if (bytes <= 0)
        return bytes == 0;
    const int remaining = std::max(0, audio->dataSize - audio->readCursor);
    DWORD got = 0;
    if (remaining && !ReadFile(audio->fileHandle, buffer, std::min(remaining, bytes), &got, nullptr))
        got = 0;
    audio->readCursor += static_cast<int>(got);
    if (got == static_cast<DWORD>(bytes))
        return true;
    if (audio->format.wBitsPerSample == 8 || audio->format.wBitsPerSample == 16)
        std::memset(static_cast<BYTE*>(buffer) + got,
                    audio->format.wBitsPerSample == 8 ? 0x80 : 0, bytes - got);
    return false;
}

bool WaveStreamFeed(WaveAudioContext* audio, void* first, int bytes, void* second, int bytes2) {
    if (WaveStreamRead(audio, first, bytes) && (!second || WaveStreamRead(audio, second, bytes2)))
        return true;
    ++audio->failureCount;
    return false;
}

bool WaveLoadFile(WaveAudioContext* audio, const wchar_t* path, PathResolutionWorkspace& paths) {
    ResolveUserFilePath(paths, path);
    wcscpy_s(audio->path, paths.resolvedPath);
    switch (OpenWave(*audio)) {
    case WaveOpenResult::Missing:
        MessageBoxA(audio->mainWindow, audio->englishUI ? "Cannot find Wave file!!" : kMsgWaveNotFoundJp,
                    audio->englishUI ? "open wave" : kMsgWaveCaptionJp, MB_OK);
        return false;
    case WaveOpenResult::NotPcm:
        MessageBoxA(audio->mainWindow, audio->englishUI ? "This is not WAVE(PCM) file" : kMsgWaveNotPcmJp,
                    "WAVE", MB_OK);
        return false;
    case WaveOpenResult::Invalid:
        return false;
    case WaveOpenResult::Ready:
        const bool loaded = BuildWaveform(*audio);
        CloseDataFile(audio);
        return loaded;
    }
    return false;
}

bool WaveStartPlayback(WaveAudioContext* audio) {
    if (!audio || OpenWave(*audio) != WaveOpenResult::Ready)
        return false;
    DSBUFFERDESC desc{};
    desc.dwSize = sizeof desc;
    desc.dwFlags = DSBCAPS_CTRLFREQUENCY | DSBCAPS_CTRLPAN | DSBCAPS_CTRLVOLUME |
                   DSBCAPS_CTRLPOSITIONNOTIFY | DSBCAPS_GETCURRENTPOSITION2;
    desc.dwBufferBytes = audio->bufferBytes;
    desc.lpwfxFormat = &audio->format;
    const auto hr = audio->directSound
        ? audio->directSound->CreateSoundBuffer(&desc, &audio->streamingBuffer, nullptr)
        : DSERR_UNINITIALIZED;
#ifdef MIKUDANCESTUDIO_DIAG
    if (const char* path = std::getenv("MIKUDANCESTUDIO_TRACE_WAVE")) {
        if (FILE* trace = std::fopen(path, "a")) {
            std::fprintf(trace, "CSB hr=%08lx rate=%lu align=%u bits=%u bytes=%lu\n", hr,
                         audio->format.nSamplesPerSec, audio->format.nBlockAlign,
                         audio->format.wBitsPerSample, desc.dwBufferBytes);
            std::fclose(trace);
        }
    }
#endif
    if (FAILED(hr)) {
        CloseDataFile(audio);
        return false;
    }
    return true;
}

void SetFrameNormalized(int volumePercent) {
    auto* audio = g_Block->Audio();
    if (!audio || !audio->streamingBuffer)
        return;
    const float level = static_cast<float>(static_cast<WaveScalar>(volumePercent) / 100);
    if (level <= 0)
        audio->volume = DSBVOLUME_MIN;
    else if (level >= 1)
        audio->volume = DSBVOLUME_MAX;
    else {
        const float logLevel = static_cast<float>(std::log10(static_cast<WaveScalar>(level)));
        audio->volume = static_cast<LONG>(static_cast<WaveScalar>(logLevel) * 33.2f * 100);
    }
    audio->streamingBuffer->SetVolume(audio->volume);
}

void WaveSeekAndFeed(WaveAudioContext* audio, double seconds) {
    if (!audio || !audio->streamingBuffer || audio->feedThread || !audio->fileHandle)
        return;
    const int align = audio->format.nBlockAlign;
    if (!align || !std::isfinite(seconds))
        return;
    const double position = audio->format.nAvgBytesPerSec * seconds / align * align;
    const auto bytes = static_cast<int>(std::clamp(position, 0.0, static_cast<double>(audio->dataSize)));
    const auto aligned = bytes - bytes % align;
    LARGE_INTEGER offset{};
    offset.QuadPart = static_cast<LONGLONG>(audio->dataOffset) + aligned;
    if (!SetFilePointerEx(audio->fileHandle, offset, nullptr, FILE_BEGIN))
        return;
    audio->readCursor = aligned;
    audio->failureCount = 0;
    audio->WriteStopFlag(0);
    audio->feedThread = reinterpret_cast<HANDLE>(_beginthreadex(nullptr, 0, WaveFeedThread, audio,
                                                              0, nullptr));
    if (!audio->feedThread)
        audio->WriteStopFlag(2);
}

void WaveRestartAt(WaveAudioContext* audio, double seconds) {
    KillTimer(audio->mainWindow, timer::kAudioSeek);
    if (!WaveStartPlayback(audio))
        return;
    audio->streamingBuffer->SetVolume(audio->volume);
    WaveSeekAndFeed(audio, seconds);
    if (audio->feedThread)
        SetTimer(audio->mainWindow, timer::kAudioSeek, timer::kAudioSeekIntervalMs, nullptr);
}

bool CheckDirectSound(MMDApp& app) {
    if (app.DirectSoundAvailable())
        return true;
    MessageBoxA(app.MainWindow(),
                app.EnglishUI() ? "You cannot play WAVE because failed initialization of DirectSound!"
                                : kMsgWaveNoSoundJp,
                app.EnglishUI() ? "DirectSound error" : kMsgWaveErrCaptionJp, MB_OK);
    return false;
}

void LoadWaveFile(MMDApp* app) {
    auto& s = *app;
    if (!CheckDirectSound(s))
        return;
    HWND hwnd = s.MainWindow();
    auto* audio = s.Audio(); // app+0xCC
    KillTimer(hwnd, timer::kAudioSeek);
    s.AudioSeekReady() = 0;
    if (!WaveLoadFile(audio, s.WavePath(), app->PathWorkspace()) || !WaveStartPlayback(audio)) {
        s.WaveEnabled() = 0;                  // 0x41858C
        swprintf_s(s.WavePath(), 0x100, L""); // 0x507499
        // blank the timeline strip (hdc = app+0x2E0) 0x41859A..0x418667
        HDC hdc = s.TimelineDC();
        HPEN white = CreatePen(PS_SOLID, 1, 0xFFFFFF);
        HBRUSH brush = CreateSolidBrush(0xFFFFFF);
        HGDIOBJ oldPen = SelectObject(hdc, white);
        HGDIOBJ oldBrush = SelectObject(hdc, brush);
        Rectangle(hdc, 0, 0, 0xEF, 0x31);
        SelectObject(hdc, oldPen);
        SelectObject(hdc, oldBrush);
        DeleteObject(white);
        DeleteObject(brush);
        HPEN black = CreatePen(PS_SOLID, 1, 0);
        HGDIOBJ oldPen2 = SelectObject(hdc, black);
        MoveToEx(hdc, 0, 0x19, nullptr);
        LineTo(hdc, 0xEF, 0x19);
        SelectObject(hdc, oldPen2);
        DeleteObject(black);
        RECT rect{6, 0x64, 0xF7, 0x97}; // 0x41866A..
        InvalidateRect(hwnd, &rect, FALSE);
        return;
    }

    wcscpy_s(s.WavePath(), 0x100, audio->path); // 0x4186B6
    s.WaveEnabled() = 1;                        // 0x4186DD
    TimelineDrawTicks(s.TimelineStartFrame(), s.SidebarWidth());
    RECT rect{6, 0x5F, s.SidebarWidth() - 3, 0x92}; // 0x4186F5..
    InvalidateRect(hwnd, &rect, FALSE);
    PanelPaint(app);                            // 0x414610
    SetFrameNormalized(s.FrameNormalization()); // 0x4C2B80
}

} // namespace mikudancestudio
