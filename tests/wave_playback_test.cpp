#include "scene_fixture.hpp"

namespace {

struct Playback {
    std::unique_ptr<MMDApp> app = std::make_unique<MMDApp>();
    WaveAudioContext audio{};
    wchar_t file[MAX_PATH]{};

    Playback() {
        wchar_t dir[MAX_PATH]{};
        Check(GetTempPathW(MAX_PATH, dir) && GetTempFileNameW(dir, L"wav", 0, file),
              "temporary PCM file");
        audio.mainWindow = CreateWindowW(L"STATIC", L"Audio", WS_OVERLAPPED, 0, 0, 1, 1,
                                         nullptr, nullptr, nullptr, nullptr);
        Check(audio.mainWindow != nullptr, "audio owner");
        app->state = {};
        g_Block = app.get();
        app->Audio() = &audio;
    }
    ~Playback() {
        CloseDataFile(&audio);
        if (audio.directSound)
            audio.directSound->Release();
        std::free(audio.waveformMax);
        std::free(audio.waveformMin);
        DestroyWindow(audio.mainWindow);
        DeleteFileW(file);
        g_Block = nullptr;
    }

    void WriteWave(unsigned bits, unsigned channels, unsigned frames) {
        constexpr unsigned rate = 15600;
        const unsigned align = channels * bits / 8;
        Bytes pcm;
        pcm.Text("RIFF", 4);
        pcm.U(36 + frames * align);
        pcm.Text("WAVEfmt ", 8);
        pcm.U(16);
        pcm.U(WAVE_FORMAT_PCM, 2);
        pcm.U(channels, 2);
        pcm.U(rate);
        pcm.U(rate * align);
        pcm.U(align, 2);
        pcm.U(bits, 2);
        pcm.Text("data", 4);
        pcm.U(frames * align);
        for (unsigned i = 0; i < frames * channels; ++i)
            pcm.U((i & 1 ? 0x80 : 0x7f) << (bits - 8), bits / 8);
        pcm.Save(file);
    }
};

void CheckPcm(Playback& player) {
    auto& audio = player.audio;
    for (const auto bits : {8u, 16u}) {
        for (const auto channels : {1u, 2u}) {
            player.WriteWave(bits, channels, 390);
            Check(WaveLoadFile(&audio, player.file, player.app->PathWorkspace()), "parse PCM");
            Check(audio.dataOffset == 44 && audio.waveformColumns == 11 &&
                      audio.waveformMax[0] == 49 && audio.waveformMin[0] == 0,
                  "390 columns per second with the original rounded frame duration");
            Check(!audio.parseStream && !audio.fileHandle, "waveform pass closes both readers");
            audio.fileHandle = CreateFileW(player.file, GENERIC_READ, FILE_SHARE_READ, nullptr,
                                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            Check(audio.fileHandle != INVALID_HANDLE_VALUE, "open PCM data");
            SetFilePointer(audio.fileHandle, audio.dataOffset + audio.dataSize - 1, nullptr, FILE_BEGIN);
            audio.readCursor = audio.dataSize - 1;
            BYTE tail[4]{};
            audio.failureCount = 0;
            Check(!WaveStreamFeed(&audio, tail, sizeof tail, nullptr, 0) &&
                      audio.readCursor == audio.dataSize && audio.failureCount == 1 &&
                      tail[0] == 0x80 && tail[1] == (bits == 8 ? 0x80 : 0) && tail[3] == tail[1],
                  "one short read pads with PCM silence");
            CloseDataFile(&audio);
        }
    }
    Check(!WaveStartPlayback(&audio) && !audio.fileHandle, "no device leaves no open file");
    player.app->WaveEnabled() = 1;
    player.app->AudioSeekReady() = 1;
    ClearSceneMedia(*player.app);
    ClearSceneMedia(*player.app);
    Check(!audio.waveformMax && !audio.waveformMin && !audio.waveformColumns &&
              !player.app->WaveEnabled() && !player.app->AudioSeekReady(),
          "scene reset clears the old waveform and pending seek");
}

int CheckPlayback(Playback& player) {
    auto& audio = player.audio;
    if (FAILED(DirectSoundCreate(nullptr, &audio.directSound, nullptr)))
        return 77;
    Check(SUCCEEDED(audio.directSound->SetCooperativeLevel(audio.mainWindow, DSSCL_NORMAL)),
          "DirectSound cooperation");
    player.WriteWave(16, 2, 31200);
    Check(WaveLoadFile(&audio, player.file, player.app->PathWorkspace()), "open playback file");
    Check(WaveStartPlayback(&audio) && audio.bufferBytes == 124800, "two-second sound buffer");
    for (const auto [percent, expected] : {std::pair{50, -999L}, {100, 0L}, {0, -10000L}}) {
        SetFrameNormalized(percent);
        LONG volume;
        DWORD frequency;
        Check(audio.streamingBuffer->GetVolume(&volume) == DS_OK && volume == expected &&
                  audio.streamingBuffer->GetFrequency(&frequency) == DS_OK && frequency == 15600,
              "volume follows the logarithmic slider without changing sample rate");
    }
    WaveSeekAndFeed(&audio, 0.12501);
    Check(audio.feedThread != nullptr, "started audio worker");
    for (int i = 0; i < 3; ++i) {
        WaveRestartAt(&audio, i / 30.0);
        Check(audio.feedThread && audio.streamingBuffer, "replace a running worker");
    }
    CloseDataFile(&audio);
    CloseDataFile(&audio);
    Check(!audio.feedThread && !audio.fileHandle && !audio.streamingBuffer &&
              audio.ReadStopFlag() == 2, "stopped and joined");
    Check(DeleteFileW(player.file), "playback no longer owns the file");
    WaveRestartAt(&audio, 0);
    Check(!audio.feedThread && !audio.streamingBuffer && !audio.fileHandle,
          "missing file on seek does not restart the worker");
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    try {
        Playback player;
        if (argc == 2 && std::strcmp(argv[1], "--pcm") == 0) {
            CheckPcm(player);
            return 0;
        }
        return CheckPlayback(player);
    } catch (const std::exception&) {
        return 1;
    }
}
