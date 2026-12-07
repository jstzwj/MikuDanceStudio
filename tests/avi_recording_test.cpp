#include "scene_fixture.hpp"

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
        for (LONG y = 0; y < frameHeight; ++y)
            for (LONG x = 0; x < width; ++x)
                Check(((pixels[y * width + x] ^ colors[frame][x / eyeWidth]) & 0xFFFFFF) == 0,
                      "recorded RGB");
    }
    AVIStreamRelease(stream);
}

enum class RecordingCase { Windowed, CancelWindowed, Stereo };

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
    auto* push = static_cast<IPushSource*>(recorder.framePush);
    Check(push && renderer.captureSurface && !renderer.multisampleAvailable, "recording start");
    IDirect3DSurface9* bound = nullptr;
    Check(device.GetRenderTarget(0, &bound) == D3D_OK && bound == renderer.captureSurface,
          "capture surface bound at slot zero");
    bound->Release();
    Check(!app.CaptureReadbackPixels(), "no pixel buffer before the first readback");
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
            back->Release();
        }
        Check(RecordingReadbackPass(&app), "submit recording frame");
        if (frame == 0)
            firstFrame = app.CaptureReadbackPixels();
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
        FinishAviRecord(&app);
    }
    Check(!app.CaptureReadbackPixels() && !recorder.framePush && !app.RecordingWindow(),
          "ending the recording releases its pixel buffer and graph");
    app.Hwnd() = f.window;
    app.Recorder() = nullptr;
    app.RecordingCompletionFlag() = nullptr;
    CheckAvi(path, stereo);
}

void CheckShutdownWithRecordingBuffer() {
    auto app = std::make_unique<MMDApp>();
    std::memset(&app->state, 0, sizeof app->state);
    app->CaptureReadbackPixels() = new std::uint8_t[eyeWidth * frameHeight * 4];
    AVIFileInit();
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
    std::uint8_t samples[32]{};
    LONG bytes = 0;
    Check(AVIStreamRead(stream, 0, sizeof samples, samples, sizeof samples, &bytes, nullptr) == 0 &&
              bytes == sizeof samples, "read recorded PCM samples");
    for (unsigned i = 0; i < sizeof samples; ++i)
        Check(samples[i] == i, "recorded audio starts at the first WAV sample");
    AVIStreamRelease(stream);
}

int Run(const wchar_t* appExe, const wchar_t* filter) {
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
    wcscpy_s(app.AviOutputPath(), 256, probe.c_str());
    device.colorResults.push_back(S_FALSE);
    for (int attempt = 0; attempt < 2; ++attempt) {
        StartAviRecordWindow(&app);
        Check(renderer.multisampleAvailable && !renderer.captureSurface && device.binds == 0 &&
                  device.colorCreates == 1,
              "failed allocation selects the back-buffer path");
        DestroyWindow(app.RecordingWindow());
    }
    renderer.multisampleAvailable = 0;
    StartAviRecordWindow(&app);
    Check(renderer.captureSurface && device.colorCreates == 2 && device.binds == 1,
          "allocate and bind recording target");
    DestroyWindow(app.RecordingWindow());

    const auto exe = f.directory / L"MikuDanceStudio.exe";
    std::filesystem::copy_file(appExe, exe);
    std::filesystem::create_directory(f.directory / L"Data");
    std::filesystem::copy_file(filter, f.directory / L"Data/MMDxShow.dll");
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
    Record(f, device, RecordingCase::Windowed);
    Record(f, device, RecordingCase::CancelWindowed);
    RecordWithWave(f, device);
    Record(f, device, RecordingCase::Stereo);
    AVIFileExit();
    CoUninitialize();
    DeactivateActCtx(0, cookie);
    ReleaseActCtx(handle);
    renderer.device = f.device;
    return dialogs ? 1 : 0;
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc != 3)
        return 1;
    SetWindowsHookExW(WH_CBT, AnswerRecordingDialog, nullptr, GetCurrentThreadId());
    try {
        CheckShutdownWithRecordingBuffer();
        return Run(argv[1], argv[2]);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
