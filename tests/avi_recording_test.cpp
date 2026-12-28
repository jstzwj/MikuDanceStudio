#include "scene_fixture.hpp"
#include "BulletDynamics/ConstraintSolver/btSequentialImpulseConstraintSolver.h"

#include <algorithm>
#include <cmath>
#include <dshow.h>
#include <vfw.h>

namespace {

constexpr LONG eyeWidth = 16;
constexpr LONG frameHeight = 8;
constexpr DWORD colors[][2] = {{0xFFEF2233, 0xFF1144DD}, {0xFF27AA42, 0xFFDD8833}};

struct RecordingDevice : SnapshotDeviceFixture {
    using SnapshotDeviceFixture::SnapshotDeviceFixture;
    int binds = 0;
    int frame = 0;
    bool stereo = false;
    bool failRight = false;
    bool failReadback = false;
    bool loseDevice = false;
    HRESULT STDMETHODCALLTYPE GetRenderTargetData(IDirect3DSurface9* target,
                                                  IDirect3DSurface9* copy) override {
        return failReadback ? D3DERR_INVALIDCALL : real->GetRenderTargetData(target, copy);
    }
    HRESULT STDMETHODCALLTYPE Present(const RECT* from, const RECT* to, HWND window,
                                      const RGNDATA* dirty) override {
        if (loseDevice)
            return D3DERR_DEVICELOST;
        return real->Present(from, to, window, dirty);
    }
    HRESULT STDMETHODCALLTYPE TestCooperativeLevel() override {
        return loseDevice ? D3DERR_DEVICENOTRESET : real->TestCooperativeLevel();
    }

    HRESULT STDMETHODCALLTYPE SetRenderTarget(DWORD slot, IDirect3DSurface9* target) override {
        ++binds;
        return real->SetRenderTarget(slot, target);
    }

    HRESULT STDMETHODCALLTYPE StretchRect(IDirect3DSurface9* src, const RECT* from,
                                          IDirect3DSurface9* dst, const RECT* to,
                                          D3DTEXTUREFILTERTYPE filter) override {
        if (!stereo)
            return real->StretchRect(src, from, dst, to, filter);
        if (filter == D3DTEXF_LINEAR)
            return S_FALSE;
        Check(filter == D3DTEXF_NONE, "retry without filtering");
        const LONG screenWidth = GetSystemMetrics(SM_CXSCREEN);
        if (to->right == 2 * screenWidth) {
            // Supply the two driver-provided eyes in the reverse stereo blit.
            D3DLOCKED_RECT lock{};
            Check(dst->LockRect(&lock, nullptr, 0) == D3D_OK, "lockable stereo surface");
            dst->UnlockRect();
            const RECT screen{0, 0, screenWidth, GetSystemMetrics(SM_CYSCREEN)};
            const RECT pair{0, 0, 2 * screenWidth, screen.bottom};
            Check(EqualRect(from, &screen) && EqualRect(to, &pair), "full stereo screen");
            Check(real->ColorFill(dst, nullptr, 0xFFFF00FF) == D3D_OK, "stereo margins");
            for (int eye = 0; eye < 2; ++eye) {
                const LONG x = eye * screenWidth;
                const RECT patch{x, 0, x + eyeWidth, frameHeight};
                Check(real->ColorFill(dst, &patch, colors[frame][eye]) == D3D_OK, "eye image");
                const RECT bottom{x, frameHeight - 1, x + eyeWidth, frameHeight};
                Check(real->ColorFill(dst, &bottom, colors[1 - frame][eye]) == D3D_OK,
                      "eye bottom row");
            }
            return D3D_OK;
        }
        if (failRight && to->left == eyeWidth)
            return E_FAIL;
        const HRESULT hr = real->StretchRect(src, from, dst, to, filter);
        // On the second frame a nonzero left-eye result still permits the right eye.
        return frame == 1 && to->left == 0 && hr == D3D_OK ? S_FALSE : hr;
    }
};

void CheckAvi(const std::filesystem::path& path, bool stereo) {
    PAVISTREAM stream = nullptr;
    Check(AVIStreamOpenFromFileW(&stream, path.c_str(), streamtypeVIDEO, 0, OF_READ, nullptr) == 0,
          "open recorded video");
    BITMAPINFOHEADER header{};
    LONG size = sizeof header;
    const LONG width = eyeWidth * (stereo ? 2 : 1);
    Check(AVIStreamReadFormat(stream, 0, &header, &size) == 0 && header.biWidth == width &&
              header.biHeight == frameHeight && header.biCompression == BI_RGB &&
              header.biBitCount == 32 && AVIStreamLength(stream) == 2,
          "recorded video dimensions, format and frame count");
    std::vector<DWORD> pixels(width * frameHeight);
    for (LONG frame = 0; frame < 2; ++frame) {
        LONG bytes = 0;
        Check(AVIStreamRead(stream, frame, 1, pixels.data(), LONG(pixels.size() * 4), &bytes,
                            nullptr) == 0 &&
                  bytes == LONG(pixels.size() * 4),
              "read uncompressed frame");
        for (LONG y = 0; y < frameHeight; ++y) {
            const auto& row = colors[y == 0 ? 1 - frame : frame];
            for (LONG x = 0; x < width; ++x)
                Check(((pixels[y * width + x] ^ row[x / eyeWidth]) & 0xFFFFFF) == 0,
                      "recorded RGB");
        }
    }
    AVIStreamRelease(stream);
}

enum class RecordingCase { Windowed, CancelBeforeFirstFrame, CancelWindowed, CancelDuringDrain, Stereo };

LRESULT CALLBACK AnswerRecordingDialog(int code, WPARAM window, LPARAM data) {
    HWND dialog = reinterpret_cast<HWND>(window);
    if (code == HCBT_ACTIVATE && g_Block && g_Block->RecordingWindow() &&
        GetWindow(dialog, GW_OWNER) == g_Block->RecordingWindow() && GetDlgItem(dialog, IDYES)) {
        PostMessageW(dialog, WM_COMMAND, IDYES, 0);
        return 0;
    }
    return CloseUnexpectedDialog(code, window, data);
}

void Record(Fixture& f, RecordingDevice& device, RecordingCase recording) {
    const bool stereo = recording == RecordingCase::Stereo;
    auto& app = *f.app;
    auto& renderer = *f.renderer;
    const auto path = f.directory / (stereo ? L"stereo.avi" : L"ordinary.avi");
    wcscpy_s(app.AviOutputPath(), 256, path.c_str());
    DShowRecorder recorder{};
    unsigned char ready = 1;
    app.Recorder() = &recorder;
    app.RecordingCompletionFlag() = &ready;
    app.AviStereoOutput() = stereo;
    app.AviStereoWidthMultiplier() = stereo ? 2 : 1;
    device.stereo = stereo;
    const auto editFrame = app.CurrentFrame();
    app.Physics()->solver->setRandSeed(57);
    if (stereo) {
        // Keep the test swap chain windowed while exercising the fullscreen recording entry.
        app.Hwnd() = nullptr;
        StartAviRecordFullscreen(&app);
    } else {
        const auto creates = device.colorCreates;
        const auto binds = device.binds;
        StartAviRecordWindow(&app);
        Check(device.colorCreates == creates && device.binds == binds + 1,
              "rebind cached recording surface");
    }
    auto* push = recorder.framePush;
    Check(push && renderer.captureSurface && !renderer.multisampleAvailable, "recording start");
    Check(app.state.recordPlaybackStartPending && !app.FrameStepPlayback(),
          "the first preview precedes submission");
    Check(app.Physics()->solver->getRandSeed() == 0 && app.CurrentFrame() == app.AviRecordStartFrame() &&
              app.state.recordSavedFrame == editFrame, "prepare recording pose and reset solver");
    if (recording == RecordingCase::CancelBeforeFirstFrame) {
        SendMessageW(app.RecordingWindow(), WM_CLOSE, 0, 0);
        BeginAviPlayback(app);
        FinishAviRecord(&app);
        Check(!app.state.recordPlaybackStartPending && !app.FrameStepPlayback() &&
                  !app.PlaybackActive() && !app.RecordingWindow() && !recorder.framePush &&
                  app.CurrentFrame() == editFrame,
              "closing the initial preview cancels the pending start");
        app.Recorder() = nullptr;
        app.RecordingCompletionFlag() = nullptr;
        return;
    }
    BeginAviPlayback(app);
    Check(app.FrameStepPlayback() && app.PlaybackActive() && !app.state.recordPlaybackStartPending &&
              app.CurrentFrame() == app.state.recordSavedFrame && app.state.recordedFrameCount == 0,
          "playback starts with the saved editing frame");
    IDirect3DSurface9* bound = nullptr;
    Check(device.GetRenderTarget(0, &bound) == D3D_OK && bound == renderer.captureSurface,
          "capture surface bound at slot zero");
    bound->Release();
    Check(!app.CaptureReadbackPixels(), "no pixel buffer before the first readback");
    app.state.messageSeen = 1;
    const std::uint8_t* firstFrame = nullptr;
    for (int frame = 0; frame < 2; ++frame) {
        device.frame = frame;
        if (!stereo) {
            IDirect3DSurface9* back = nullptr;
            Check(device.GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back) == D3D_OK,
                  "recording back buffer");
            Check(device.Clear(0, nullptr, D3DCLEAR_TARGET, colors[frame][0], 1, 0) == D3D_OK &&
                      device.StretchRect(renderer.captureSurface, nullptr, back, nullptr,
                                         D3DTEXF_NONE) == D3D_OK,
                  "ordinary image from bound recording target");
            const RECT bottom{0, frameHeight - 1, eyeWidth, frameHeight};
            Check(device.ColorFill(back, &bottom, colors[1 - frame][0]) == D3D_OK,
                  "ordinary bottom row");
            back->Release();
        }
        Check(RecordingReadbackPass(&app), "submit recording frame");
        if (frame == 0) {
            firstFrame = app.CaptureReadbackPixels();
            PlaybackCatchup(&app, 0);
            Check(app.state.recordedFrameCount == 1 && app.FrameStepPlayback(),
                  "the end frame is included");
        }
        Check(firstFrame && firstFrame == app.CaptureReadbackPixels(),
              "reuse the pixel buffer across frames");
    }
    const auto deadline = GetTickCount64() + 5000;
    while (push->GetStreamingState(&ready) == S_OK && !ready && GetTickCount64() < deadline)
        Sleep(1);
    Check(ready != 0, "last frame consumed");
    if (stereo) {
        device.failRight = true;
        Check(!RecordingReadbackPass(&app) && recorder.framePush == nullptr,
              "right-eye failure finishes recording");
    } else if (recording == RecordingCase::CancelWindowed) {
        SendMessageW(app.RecordingWindow(), WM_KEYDOWN, VK_ESCAPE, 0);
    } else {
        if (recording == RecordingCase::CancelDuringDrain) {
            // An unconnected source holds its frame until the posted close is dispatched.
            TeardownDShowGraph(&recorder);
            Check(SUCCEEDED(CoCreateInstance(kMmdxShowClsid, nullptr, CLSCTX_INPROC_SERVER,
                                             IID_PPV_ARGS(&recorder.framePush))),
                  "create a source without a downstream consumer");
            Check(recorder.framePush->StartStreaming(reinterpret_cast<DWORD_PTR>(firstFrame)) == S_OK &&
                      recorder.framePush->GetStreamingState(&ready) == S_OK && !ready,
                  "the last submitted frame is still pending");
            Check(PostMessageW(app.RecordingWindow(), WM_CLOSE, 0, 0), "cancel during drain");
        }
        PlaybackCatchup(&app, 0);
    }
    Check(!app.CaptureReadbackPixels() && !app.CaptureRenderTarget() &&
              !app.CaptureSystemSurface() && !recorder.framePush && !app.RecordingWindow() &&
              !app.PlaybackActive() && !app.FrameStepPlayback() && !app.state.recordPlaybackStartPending,
          "ending the recording releases the graph, readback resources and playback state");
    app.Hwnd() = f.window;
    app.Recorder() = nullptr;
    app.RecordingCompletionFlag() = nullptr;
    CheckAvi(path, stereo);
}

void CheckShutdownWithRecordingBuffer() {
    auto app = std::make_unique<MMDApp>();
    std::memset(&app->state, 0, sizeof app->state);
    app->CaptureReadbackPixels() = new std::uint8_t[eyeWidth * frameHeight * 4];
    ShutdownCleanup(app.get());
    Check(!app->CaptureReadbackPixels(), "shutdown clears a live recording buffer");
}

void RecordWithWave(Fixture& f, RecordingDevice& device) {
    constexpr unsigned sampleRate = 48000;
    constexpr unsigned sampleCount = sampleRate * 2 / 30;
    Bytes wave;
    wave.Text("RIFF", 4);
    wave.U(36 + sampleCount);
    wave.Text("WAVEfmt ", 8);
    wave.U(16);
    wave.U(WAVE_FORMAT_PCM, 2);
    wave.U(1, 2); // mono
    wave.U(sampleRate);
    wave.U(sampleRate); // one byte per sample
    wave.U(1, 2);
    wave.U(8, 2);
    wave.Text("data", 4);
    wave.U(sampleCount);
    for (unsigned i = 0; i < sampleCount; ++i)
        wave.U(i, 1);
    const auto path = f.directory / L"recording.wav";
    wave.Save(path);

    auto& app = *f.app;
    wcscpy_s(app.WavePath(), 256, path.c_str());
    app.AviIncludeWave() = 1;
    Record(f, device, RecordingCase::Windowed);
    app.AviIncludeWave() = 0;

    PAVISTREAM stream = nullptr;
    Check(AVIStreamOpenFromFileW(&stream, app.AviOutputPath(), streamtypeAUDIO, 0, OF_READ,
                                 nullptr) == 0, "open recorded audio");
    WAVEFORMATEX format{};
    LONG size = sizeof format;
    Check(AVIStreamReadFormat(stream, 0, &format, &size) == 0 &&
              format.wFormatTag == WAVE_FORMAT_PCM && format.nChannels == 1 &&
              format.nSamplesPerSec == sampleRate && format.wBitsPerSample == 8,
          "recorded audio retains the WAV format");
    std::uint8_t samples[sampleCount]{};
    LONG bytes = 0;
    Check(AVIStreamRead(stream, 0, sizeof samples, samples, sizeof samples, &bytes, nullptr) == 0 &&
              bytes == sizeof samples, "read recorded PCM samples");
    for (unsigned i = 0; i < sizeof samples; ++i)
        Check(samples[i] == static_cast<std::uint8_t>(i), "recorded PCM sample sequence");
    AVIStreamRelease(stream);
}

void CheckVideoBackground(Fixture& f) {
    auto& app = *f.app;
    const auto saved = app.CurrentFrame();
    app.CurrentFrame() = 0;
    app.AviDrawDib() = DrawDibOpen();
    Check(app.AviDrawDib() != nullptr, "open video drawing context");
    wcscpy_s(app.AviBackgroundPath(), 256, app.AviOutputPath());
    LoadAviFile(&app);
    Check(app.AviBackgroundEnabled() && app.AviFrameReader() && app.AviBackgroundTexture() &&
              app.AviUsesThirtyFpsTiming() && app.AviFrameWidth() == eyeWidth &&
              app.AviFrameHeight() == frameHeight && app.AviStreamEndFrame() == 2,
          "open the recorded AVI with a separate audio stream");
    const auto checkFrame = [&](int frame) {
        D3DLOCKED_RECT lock{};
        auto* surface = app.AviBackgroundSurface();
        Check(surface && surface->LockRect(&lock, nullptr, D3DLOCK_READONLY) == D3D_OK,
              "read video background surface");
        const DWORD pixel = *static_cast<DWORD*>(lock.pBits);
        surface->UnlockRect();
        Check(((pixel ^ colors[frame][0]) & 0xFFFFFF) == 0, "video background pixel");
    };
    checkFrame(0);
    app.CurrentFrame() = 100;
    FrameDriver(&app);
    checkFrame(1);
    app.CurrentFrame() = 0;
    app.AviBackgroundEnabled() = 0;
    FrameDriver(&app);
    checkFrame(1);
    app.CaptureMode() = ScreenCaptureMode::BackgroundRefresh;
    FrameDriver(&app);
    checkFrame(0);
    app.CaptureMode() = ScreenCaptureMode::Disabled;
    app.AviBackgroundEnabled() = 1;
    app.PlaybackActive() = 1;
    app.PlaybackCursorSeconds() = 0;
    AviBgOverlayRefresh(&app);
    checkFrame(0);
    app.state.aviPlaybackSampleOffset = 1;
    AviBgOverlayRefresh(&app);
    checkFrame(1);
    app.FrameStepPlayback() = 1;
    app.state.aviBackgroundSample = 0;
    for (float fps : {24.0f, 29.97f, 60.0f}) {
        app.AviRecordFps() = fps;
        AviBgOverlayRefresh(&app);
        checkFrame(1);
        Check(app.state.aviBackgroundSample == 0, "time-based sampling preserves the 30 fps counter");
    }
    app.state.aviPlaybackSampleOffset = 0;
    app.PlaybackCursorSeconds() = .04f;
    AviBgOverlayRefresh(&app);
    checkFrame(1);
    app.state.aviPlaybackSampleOffset = 1;
    app.AviRecordFps() = 30;
    AviBgOverlayRefresh(&app);
    checkFrame(0);
    Check(app.state.aviBackgroundSample == 1, "30 fps uses sequential samples without offset");
    app.FrameStepPlayback() = 0;
    app.state.aviPlaybackSampleOffset = 0;
    app.PlaybackActive() = 0;

    DShowRecorder recorder{};
    BYTE ready = 1;
    app.Recorder() = &recorder;
    app.RecordingCompletionFlag() = &ready;
    const auto path = f.directory / L"with-background.avi";
    wcscpy_s(app.AviOutputPath(), 256, path.c_str());
    app.AviRecordEndFrame() = 3;
    StartAviRecordWindow(&app);
    const auto& view = app.ViewportRect();
    const float expectedScale = (view.right - view.left) * 1.2f / 1280;
    Check(app.RecordingWindow() && std::abs(f.renderer->viewScale - expectedScale) < 1e-6f,
          "background scale uses the editor viewport during recording");
    FrameDriver(&app);
    Check(app.FrameStepPlayback() && app.state.aviBackgroundSample == 0,
          "the recording preview leaves the first background sample pending");
    checkFrame(0);
    FrameDriver(&app);
    checkFrame(0);
    FrameDriver(&app);
    checkFrame(1);
    Check(app.state.aviBackgroundSample == 2, "30 fps recording advances once per frame");
    FrameDriver(&app);
    FrameDriver(&app);
    Check(!app.RecordingWindow() && !recorder.graph, "finish recording with a background");
    app.AviRecordEndFrame() = 1;
    app.Recorder() = nullptr;
    app.RecordingCompletionFlag() = nullptr;
    app.CurrentFrame() = saved;
    ClearVideoBackground(app);
    Check(!app.AviFile() && !app.AviStream() && !app.AviFrameReader() &&
              !app.AviBackgroundSurface() && !app.AviBackgroundTexture() &&
              !app.AviBackgroundEnabled() && !app.AviBackgroundPath()[0], "clear video resources");
    DrawDibClose(static_cast<HDRAWDIB>(app.AviDrawDib()));
    app.AviDrawDib() = nullptr;
}

void CheckRecordingIntervals(Fixture& f, RecordingDevice& device) {
    auto& app = *f.app;
    DShowRecorder recorder{};
    unsigned char ready = 1;
    app.Recorder() = &recorder;
    app.RecordingCompletionFlag() = &ready;
    app.AviRecordStartFrame() = 3;
    app.AviRecordEndFrame() = 7;
    app.AviIncludeWave() = 1;
    app.AviRecordFps() = 0.5f;
    const auto previousSize = std::filesystem::file_size(app.AviOutputPath());
    StartAviRecordWindow(&app);
    Check(!app.RecordingWindow() && std::filesystem::file_size(app.AviOutputPath()) == previousSize,
          "invalid frame interval leaves the previous output intact");

    struct Rate { float fps; int frames; };
    for (const auto [fps, frames] : {Rate{24, 4}, Rate{29.97f, 5}, Rate{60, 10}}) {
        app.AviRecordFps() = fps;
        StartAviRecordWindow(&app);
        Check(recorder.framePush && !recorder.waveSource, "nonzero range omits the WAV stream");
        AM_MEDIA_TYPE type{};
        Check(recorder.sourceOutput->ConnectionMediaType(&type) == S_OK &&
                  type.formattype == FORMAT_VideoInfo && type.cbFormat >= sizeof(VIDEOINFOHEADER) &&
                  reinterpret_cast<VIDEOINFOHEADER*>(type.pbFormat)->AvgTimePerFrame ==
                      10000000 / static_cast<int>(fps),
              "negotiated timestamp interval truncates FPS before division");
        CoTaskMemFree(type.pbFormat);
        if (type.pUnk)
            type.pUnk->Release();
        BeginAviPlayback(app);
        for (int i = 0; i < frames; ++i) {
            Check(app.FrameStepPlayback() && RecordingReadbackPass(&app), "record frame in range");
            PlaybackCatchup(&app, 0);
        }
        Check(!app.FrameStepPlayback() && !recorder.graph, "stop after the inclusive interval");
        PAVISTREAM stream = nullptr;
        Check(AVIStreamOpenFromFileW(&stream, app.AviOutputPath(), streamtypeVIDEO, 0, OF_READ,
                                     nullptr) == 0 && AVIStreamLength(stream) == frames,
              "AVI contains exactly the requested samples");
        AVIStreamRelease(stream);
    }
    app.AviRecordStartFrame() = 0;
    app.AviRecordEndFrame() = 1;
    app.AviRecordFps() = 30;
    app.AviIncludeWave() = 0;

    StartAviRecordWindow(&app);
    BeginAviPlayback(app);
    device.failReadback = true;
    Check(recorder.graph && !RecordingReadbackPass(&app) && !recorder.graph &&
              !app.FrameStepPlayback() && !app.CaptureReadbackPixels() &&
              !app.CaptureSystemSurface() && !app.CaptureRenderTarget(),
          "readback failure releases the graph and surfaces before the next recording");
    device.failReadback = false;

    app.Hwnd() = nullptr;
    app.AviStereoOutput() = 1;
    app.AviStereoWidthMultiplier() = 2;
    StartAviRecordFullscreen(&app);
    BeginAviPlayback(app);
    device.loseDevice = true;
    Check(recorder.graph && !RecordingReadbackPass(&app) && !recorder.graph &&
              !app.FrameStepPlayback() && !app.CaptureReadbackPixels(),
          "device loss restores the editor and frees the recording buffer");
    device.loseDevice = false;
    app.Hwnd() = f.window;
    app.Recorder() = nullptr;
    app.RecordingCompletionFlag() = nullptr;
}

int RecordWithDevice() {
    Fixture f;
    if (!f.ready)
        return 77;
    auto& app = *f.app;
    auto& renderer = *f.renderer;
    RecordingDevice device(f.device);
    renderer.device = &device;
    renderer.screenWidth = renderer.screenHeight = 64;
    renderer.backbufferFormat = D3DFMT_A8R8G8B8;
    IDirect3DSwapChain9* chain = nullptr;
    D3DDEVICE_CREATION_PARAMETERS creation{};
    Check(device.GetCreationParameters(&creation) == D3D_OK, "device type");
    if (creation.DeviceType == D3DDEVTYPE_NULLREF)
        return 77;
    Check(device.GetSwapChain(0, &chain) == D3D_OK &&
              chain->GetPresentParameters(&renderer.presentParameters) == D3D_OK,
          "windowed swap chain");
    chain->Release();
    app.RenderWidth() = eyeWidth;
    app.RenderHeight() = frameHeight;
    app.AviRecordFps() = 30;
    app.AviRecordStartFrame() = 0;
    app.AviRecordEndFrame() = 1;
    app.AviIncludeWave() = 0;
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = RecWndProc;
    wc.lpszClassName = L"RecWindow";
    Check(RegisterClassW(&wc) != 0, "register recording window");

    const auto probe = f.directory / L"probe.avi";
    app.Physics()->solver->setRandSeed(23);
    wcscpy_s(app.AviOutputPath(), 256, probe.c_str());
    device.colorResults.push_back(S_FALSE);
    for (int attempt = 0; attempt < 2; ++attempt) {
        StartAviRecordWindow(&app);
        Check(renderer.multisampleAvailable && !renderer.captureSurface && device.binds == 0 &&
                  device.colorCreates == 1,
              "failed allocation selects the back-buffer path");
        Check(!app.RecordingWindow() && app.Physics()->solver->getRandSeed() == 23,
              "failed graph startup closes the recording window before resetting the solver");
    }
    renderer.multisampleAvailable = 0;
    StartAviRecordWindow(&app);
    Check(renderer.captureSurface && device.colorCreates == 2 && device.binds == 2 &&
              !app.RecordingWindow() && !app.state.recordPlaybackStartPending,
          "failed startup restores the back buffer and keeps the reusable capture target");

    app.CurrentFrame() = 12;
    app.EditMode() = ViewportEditMode::BoneBox;
    Record(f, device, RecordingCase::CancelBeforeFirstFrame);
    Record(f, device, RecordingCase::Windowed);
    Check(!app.AviBackgroundTexture() && !dialogs,
          "bone selection does not activate background video when stopping");
    Record(f, device, RecordingCase::CancelWindowed);
    Record(f, device, RecordingCase::CancelDuringDrain);
    RecordWithWave(f, device);
    CheckVideoBackground(f);
    CheckRecordingIntervals(f, device);
    Record(f, device, RecordingCase::Stereo);
    renderer.device = f.device;
    return dialogs ? 1 : 0;
}
void CheckGraph(const std::filesystem::path& directory) {
    auto app = std::make_unique<MMDApp>();
    app->state = {};
    DShowRecorder recorder{};
    BYTE ready = 1;
    app->Recorder() = &recorder;
    app->RecordingCompletionFlag() = &ready;
    auto combo = CreateWindowW(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST, 0, 0, 0, 0,
                               nullptr, nullptr, nullptr, nullptr);
    Check(combo != nullptr, "codec list");
    const int raw = FillCodecCombo(&recorder, combo, 1);
    Check(raw >= 0 && raw == SendMessageW(combo, CB_GETCOUNT, 0, 0) - 1 &&
              raw == SendMessageW(combo, CB_GETCURSEL, 0, 0), "uncompressed video is last and selected");
    const int rawIndex = static_cast<int>(SendMessageW(combo, CB_GETITEMDATA, raw, 0));
    Check(rawIndex == -1, "raw output is independent of the installed codec count");
    RebindCodecOnComboChange(&recorder, rawIndex, combo, 1);
    Check(!recorder.compressor && !recorder.compressorDialogs && !IsWindowEnabled(combo),
          "raw selection has no codec settings");
    DestroyWindow(combo);

    BITMAPINFOHEADER format{};
    format.biSize = sizeof format;
    format.biWidth = eyeWidth;
    format.biHeight = frameHeight;
    format.biPlanes = 1;
    format.biBitCount = 32;
    format.biSizeImage = eyeWidth * frameHeight * 4;
    const auto file = directory / L"graph.avi";
    const auto start = [&] {
        Check(BuildRecordingGraph(&recorder, nullptr, 1, file.c_str(), format, 30, nullptr, 0),
              "start DirectShow capture without a display");
    };

    start();
    app->FrameStepPlayback() = 1;
    std::vector<DWORD> pixels(eyeWidth * frameHeight);
    for (int frame = 0; frame < 2; ++frame) {
        std::fill_n(pixels.begin(), eyeWidth, colors[1 - frame][0]);
        std::fill(pixels.begin() + eyeWidth, pixels.end(), colors[frame][0]);
        Check(recorder.framePush->StartStreaming(reinterpret_cast<DWORD_PTR>(pixels.data())) == S_OK &&
                  WaitForRecordedFrame(*app) && ready, "pin acknowledges the submitted buffer");
    }
    app->FrameStepPlayback() = 0;
    TeardownDShowGraph(&recorder);
    CheckAvi(file, false);

    start();
    Check(recorder.mediaControl && SUCCEEDED(recorder.mediaControl->Stop()),
          "graph stops while its source is waiting for the first frame");
    TeardownDShowGraph(&recorder);
    Check(!recorder.graph, "stopped graph needs no completion event");

    start();
    IMediaEventSink* sink = nullptr;
    Check(recorder.graph->QueryInterface(IID_PPV_ARGS(&sink)) == S_OK, "recording event sink");
    Check(SUCCEEDED(sink->Notify(EC_ERRORABORT, E_FAIL, 0)), "inject encoder failure");
    sink->Release();
    Check(!WaitForRecordedFrame(*app) && !recorder.mediaEvent, "encoder failure interrupts frame wait");
    TeardownDShowGraph(&recorder);
    TeardownDShowGraph(&recorder);
    Check(!recorder.graph && !recorder.framePush, "error teardown does not wait for a second event");
}

int Run(const wchar_t* appExe, const wchar_t* filter, bool graphOnly) {
    wchar_t temp[MAX_PATH], unique[MAX_PATH];
    Check(GetTempPathW(MAX_PATH, temp) && GetTempFileNameW(temp, L"mds", 0, unique),
          "temporary manifest directory");
    DeleteFileW(unique);
    const std::filesystem::path directory = unique;
    std::filesystem::create_directory(directory);
    const auto exe = directory / L"MikuDanceStudio.exe";
    std::filesystem::copy_file(appExe, exe);
    std::filesystem::create_directory(directory / L"Data");
    std::filesystem::copy_file(filter, directory / L"Data/MMDxShow.dll");
    ACTCTXW context{};
    context.cbSize = sizeof context;
    context.dwFlags = ACTCTX_FLAG_RESOURCE_NAME_VALID;
    context.lpSource = exe.c_str();
    context.lpResourceName = MAKEINTRESOURCEW(1);
    HANDLE handle = CreateActCtxW(&context);
    ULONG_PTR cookie = 0;
    Check(handle != INVALID_HANDLE_VALUE && ActivateActCtx(handle, &cookie), "app COM manifest");
    Check(SUCCEEDED(CoInitialize(nullptr)), "COM initialization");
    AVIFileInit();
    int result = 0;
    if (graphOnly) {
        CheckGraph(directory);
        result = dialogs ? 1 : 0;
    } else {
        result = RecordWithDevice();
    }
    AVIFileExit();
    CoUninitialize();
    DeactivateActCtx(0, cookie);
    ReleaseActCtx(handle);
    std::error_code ignored;
    std::filesystem::remove_all(directory, ignored);
    return result;
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc != 3 && argc != 4)
        return 1;
    SetWindowsHookExW(WH_CBT, AnswerRecordingDialog, nullptr, GetCurrentThreadId());
    try {
        CheckShutdownWithRecordingBuffer();
        return Run(argv[1], argv[2], argc == 4 && std::wcscmp(argv[3], L"--graph") == 0);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
