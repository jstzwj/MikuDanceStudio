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

void Record(Fixture& f, RecordingDevice& device, bool stereo) {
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
    }
    const auto deadline = GetTickCount64() + 5000;
    while (push->GetStreamingState(&ready) == S_OK && !ready && GetTickCount64() < deadline)
        Sleep(1);
    Check(ready != 0, "last frame consumed");
    if (stereo) {
        device.failRight = true;
        Check(!RecordingReadbackPass(&app) && recorder.framePush == nullptr,
              "right-eye failure finishes recording");
    } else {
        FinishAviRecord(&app);
    }
    app.Hwnd() = f.window;
    app.Recorder() = nullptr;
    app.RecordingCompletionFlag() = nullptr;
    CheckAvi(path, stereo);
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
    wc.lpfnWndProc = DefWindowProcW;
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
    Record(f, device, false);
    Record(f, device, true);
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
    SetWindowsHookExW(WH_CBT, CloseUnexpectedDialog, nullptr, GetCurrentThreadId());
    try {
        return Run(argv[1], argv[2]);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
