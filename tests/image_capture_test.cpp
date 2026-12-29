#include "scene_fixture.hpp"
#include "../src/app/image_capture.hpp"
#include "../src/main/frame_loop.hpp"
#include "../src/render/capture.hpp"

#include <wrl/client.h>

namespace {
using Microsoft::WRL::ComPtr;

enum class Failure {
    None,
    Reset,
    Bind,
    SystemSurface,
    BackBuffer,
    TextureMemory,
    Readback,
    Upload,
    Copy,
    Present,
    Begin
};

struct CaptureDevice : SnapshotDeviceFixture {
    using SnapshotDeviceFixture::SnapshotDeviceFixture;
    Failure failure{};
    unsigned resets = 0, uploads = 0, copies = 0;
    unsigned scenes = 0, presents = 0;
    HWND presentedWindow = nullptr;
    D3DVIEWPORT9 sceneViewport{}, presentViewport{};
    RECT source{};
    HRESULT STDMETHODCALLTYPE Reset(D3DPRESENT_PARAMETERS* parameters) override {
        ++resets;
        if (failure == Failure::Reset) {
            failure = Failure::None;
            return D3DERR_DEVICELOST;
        }
        return real->Reset(parameters);
    }
    HRESULT STDMETHODCALLTYPE SetRenderTarget(DWORD slot, IDirect3DSurface9* target) override {
        if (failure == Failure::Bind) {
            failure = Failure::None;
            return E_FAIL;
        }
        return real->SetRenderTarget(slot, target);
    }
    HRESULT STDMETHODCALLTYPE CreateOffscreenPlainSurface(UINT width, UINT height, D3DFORMAT format,
                                                          D3DPOOL pool, IDirect3DSurface9** surface,
                                                          HANDLE* shared) override {
        if (failure == Failure::SystemSurface)
            return E_OUTOFMEMORY;
        return real->CreateOffscreenPlainSurface(width, height, format, pool, surface, shared);
    }
    HRESULT STDMETHODCALLTYPE GetBackBuffer(UINT chain, UINT index, D3DBACKBUFFER_TYPE type,
                                            IDirect3DSurface9** surface) override {
        if (failure == Failure::BackBuffer)
            return D3DERR_DEVICELOST;
        return real->GetBackBuffer(chain, index, type, surface);
    }
    HRESULT STDMETHODCALLTYPE CreateTexture(UINT width, UINT height, UINT levels, DWORD usage,
                                            D3DFORMAT format, D3DPOOL pool,
                                            IDirect3DTexture9** texture, HANDLE* shared) override {
        if (failure == Failure::TextureMemory && width == 1024)
            return D3DERR_OUTOFVIDEOMEMORY;
        return real->CreateTexture(width, height, levels, usage, format, pool, texture, shared);
    }
    HRESULT STDMETHODCALLTYPE BeginScene() override {
        ++scenes;
        Check(SUCCEEDED(real->GetViewport(&sceneViewport)), "viewport at BeginScene");
        return failure == Failure::Begin ? E_FAIL : real->BeginScene();
    }
    HRESULT STDMETHODCALLTYPE GetRenderTargetData(IDirect3DSurface9* rt,
                                                  IDirect3DSurface9* system) override {
        return failure == Failure::Readback ? E_FAIL : real->GetRenderTargetData(rt, system);
    }
    HRESULT STDMETHODCALLTYPE UpdateSurface(IDirect3DSurface9* from, const RECT* rect,
                                            IDirect3DSurface9* to, const POINT* point) override {
        ++uploads;
        return failure == Failure::Upload ? E_FAIL : real->UpdateSurface(from, rect, to, point);
    }
    HRESULT STDMETHODCALLTYPE StretchRect(IDirect3DSurface9* from, const RECT* rect,
                                          IDirect3DSurface9* to, const RECT* dst,
                                          D3DTEXTUREFILTERTYPE filter) override {
        if (rect)
            source = *rect;
        ++copies;
        if (failure == Failure::Copy)
            return filter == D3DTEXF_LINEAR ? S_FALSE : E_FAIL;
        return real->StretchRect(from, rect, to, dst, filter);
    }
    HRESULT STDMETHODCALLTYPE Present(const RECT* from, const RECT* to, HWND window,
                                      const RGNDATA* dirty) override {
        ++presents;
        presentedWindow = window;
        Check(SUCCEEDED(real->GetViewport(&presentViewport)), "viewport at Present");
        return failure == Failure::Present ? D3DERR_DEVICELOST
                                           : real->Present(from, to, window, dirty);
    }
    HRESULT STDMETHODCALLTYPE TestCooperativeLevel() override {
        return failure == Failure::Present ? D3DERR_DEVICENOTRESET : real->TestCooperativeLevel();
    }
};

void CheckEditor(MMDApp& app) {
    auto& renderer = *app.Renderer();
    Check(!app.RecordingWindow() && !app.state.imageCaptureRequested && !app.state.imageSavePending,
          "capture window and both pending flags cleared");
    Check(renderer.screenWidth == 64 && renderer.screenHeight == 64 &&
              renderer.presentParameters.BackBufferWidth == 64 &&
              renderer.presentParameters.BackBufferHeight == 64,
          "restore back buffer dimensions");
    ComPtr<IDirect3DSurface9> bound;
    Check(SUCCEEDED(renderer.device->GetRenderTarget(0, &bound)) &&
              bound.Get() == capture::BackBuffer(renderer),
          "restore editor render target");
}

void CheckFilter(MMDApp& app) {
    auto& r = *app.Renderer();
    app.RenderWidth() = 24;
    app.RenderHeight() = 40;
    Check(capture::BindTarget(r), "bind full resolution target");
    D3DLOCKED_RECT lock{};
    Check(SUCCEEDED(r.captureSurface->LockRect(&lock, nullptr, 0)), "lock pattern");
    for (int y = 0; y < 64; ++y) {
        auto* pixels = reinterpret_cast<DWORD*>(static_cast<BYTE*>(lock.pBits) + y * lock.Pitch);
        for (int x = 0; x < 64; ++x)
            pixels[x] = D3DCOLOR_ARGB(255, 3 * x, 3 * y, (x + y * 11) % 13);
    }
    r.captureSurface->UnlockRect();
    Check(capture::Downsample(app), "non-integral downsample");
    ComPtr<IDirect3DSurface9> copy;
    Check(SUCCEEDED(r.device->CreateOffscreenPlainSurface(64, 64, r.backbufferFormat,
                                                          D3DPOOL_SYSTEMMEM, &copy, nullptr)) &&
              SUCCEEDED(r.device->GetRenderTargetData(r.backbufferSurface, copy.Get())) &&
              SUCCEEDED(copy->LockRect(&lock, nullptr, D3DLOCK_READONLY)),
          "read filtered image");
    // Reference each repeated input sample independently. Horizontal averaging
    // truncates before the vertical pass, and later rows start one pixel ahead.
    const bool packed = lock.Pitch == 64 * 4;
    for (int y = 0; y < 40; ++y) {
        const auto* row = static_cast<BYTE*>(lock.pBits) + y * lock.Pitch;
        for (int x = 0; x < 24; ++x) {
            int sums[4]{};
            for (int j = 0; j < 8; ++j) {
                const int sy = (8 * y + j) / 5;
                int h[4]{};
                for (int i = 0; i < 8; ++i) {
                    int sx = (8 * x + i) / 3 + (sy != 0);
                    int rowIndex = sy;
                    if (sx == 64) {
                        if (!packed || sy == 63)
                            continue;
                        sx = 0;
                        ++rowIndex;
                    }
                    h[0] += (sx + rowIndex * 11) % 13;
                    h[1] += 3 * rowIndex;
                    h[2] += 3 * sx;
                    h[3] += 255;
                }
                for (int c = 0; c < 4; ++c)
                    sums[c] += h[c] / 8;
            }
            for (int c = 0; c < 4; ++c)
                Check(row[4 * x + c] == sums[c] / 8, "rational box filter");
        }
    }
    copy->UnlockRect();
    app.RenderWidth() = 0;
    Check(!capture::Downsample(app), "reject zero output");
    app.RenderWidth() = 65;
    Check(!capture::Downsample(app), "reject upsampling in place");
    capture::RestoreTarget(r);
}

void CheckScreenTexture(MMDApp& app, CaptureDevice& device) {
    app.ViewportRect() = {3, 2, 60, 29};
    app.CaptureMode() = ScreenCaptureMode::FullFrame;
    device.failure = Failure::TextureMemory;
    capture::UpdateAccessoryTexture(app);
    device.failure = Failure::None;
    D3DSURFACE_DESC desc{};
    Check(app.CaptureTexture() && SUCCEEDED(app.CaptureTexture()->GetLevelDesc(0, &desc)) &&
              desc.Width == 512 && desc.Height == 512,
          "retry screen texture at half size");
    Check(EqualRect(&device.source, &app.ViewportRect()), "full viewport texture");
    const auto copies = device.copies;
    device.failure = Failure::Copy;
    capture::UpdateAccessoryTexture(app);
    device.failure = Failure::None;
    Check(device.copies == copies + 2, "retry a nonzero linear copy result without filtering");
    app.CaptureMode() = ScreenCaptureMode::CropFourByThree;
    capture::UpdateAccessoryTexture(app);
    const RECT wide{13, 2, 49, 29};
    Check(EqualRect(&device.source, &wide), "center horizontal crop");
    app.ViewportRect() = {2, 1, 42, 60};
    capture::UpdateAccessoryTexture(app);
    const RECT tall{2, 15, 42, 45};
    Check(EqualRect(&device.source, &tall), "center vertical crop");
    app.CaptureMode() = ScreenCaptureMode::Disabled;
    RefreshMainWindowViewport(&app);
}

bool expectWindowError = false;
bool savingAtDestroy = false;

LRESULT CALLBACK ObservePreview(HWND window, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_DESTROY && g_Block && g_Block->RecordingWindow() == window)
        savingAtDestroy = g_Block->state.imageSavePending != 0;
    return RecWndProc(window, msg, wp, lp);
}
LRESULT CALLBACK ConfirmCancel(int code, WPARAM window, LPARAM data) {
    HWND dialog = reinterpret_cast<HWND>(window);
    if (code == HCBT_ACTIVATE && expectWindowError) {
        wchar_t title[64]{};
        GetWindowTextW(dialog, title, _countof(title));
        if (std::wcscmp(title, L"create main window") == 0) {
            expectWindowError = false;
            PostMessageW(dialog, WM_CLOSE, 0, 0);
            return 0;
        }
    }
    if (code == HCBT_ACTIVATE && g_Block && g_Block->RecordingWindow() &&
        GetWindow(dialog, GW_OWNER) == g_Block->RecordingWindow() && GetDlgItem(dialog, IDYES)) {
        PostMessageW(dialog, WM_COMMAND, IDYES, 0);
        return 0;
    }
    return CloseUnexpectedDialog(code, window, data);
}

void CheckFrameClock(MMDApp& app) {
    FrameClock clock(100);
    DWORD delay = INFINITE;
    const auto wait = [&](DWORD ms) { delay = ms; };
    app.FpsLimit() = 60;
    clock.advance(app, 101, wait);
    Check(delay == 15 && app.TimeNowLow() == 116 && app.TimeNowHigh() == 0,
          "idle editor advances from the requested delay");
    Near(app.DeltaTime(), 1.0f / 60, "apply the fractional part of the editor interval");
    delay = INFINITE;
    clock.advance(app, 132, wait);
    Check(delay == 0 && app.TimeNowLow() == 132, "yield for a sub-millisecond wait");
    delay = INFINITE;
    app.RecordingWindow() = app.MainWindow();
    clock.advance(app, 133, wait);
    app.RecordingWindow() = nullptr;
    Check(delay == INFINITE && app.TimeNowLow() == 133 && app.DeltaTime() == .001f,
          "an open preview bypasses the editor frame limit");
    clock.advance(app, 134, wait);
    Check(delay == 15 && app.TimeNowLow() == 149, "resume the editor clock after capture");
}

void CheckImages(Fixture& f, CaptureDevice& device) {
    auto& app = *f.app;
    app.RenderWidth() = 32;
    app.RenderHeight() = 24;
    app.state.frameVolumeControlEnabled = 1;
    app.state.messageSeen = 0;
    const auto start = [&](const wchar_t* name) {
        const auto file = f.directory / name;
        Check(StartImageCapture(app, file.c_str()), "start image capture");
        Check(!StartImageCapture(app, file.c_str()), "reject overlapping capture");
        return file;
    };
    const auto render = [&](const wchar_t* name) {
        const auto scenes = device.scenes;
        const auto presents = device.presents;
        savingAtDestroy = false;
        const auto path = start(name);
        HWND preview = app.RecordingWindow();
        Check(GetWindow(preview, GW_OWNER) == app.MainWindow() && app.MessageSeen() == 1,
              "image command wakes the idle editor and owns its preview");
        FrameDriver(&app);
        Check(!app.state.imageCaptureRequested && app.state.imageSavePending &&
                  app.RecordingWindow() && !std::filesystem::exists(path),
              "preview precedes save");
        Check(app.MessageSeen() == 2 && device.scenes == scenes + 1 &&
                  device.presents == presents + 1 && device.presentedWindow == preview,
              "first capture frame presents to the preview");
        const auto viewport = device.sceneViewport;
        FrameDriver(&app);
        CheckEditor(app);
        Check(savingAtDestroy && !IsWindow(preview) && app.MessageSeen() == 3,
              "save stays pending until preview destruction");
        Check(device.scenes == scenes + 2 && device.presents == presents + 2 &&
                  device.presentedWindow == app.MainWindow() &&
                  device.sceneViewport.Width == viewport.Width &&
                  device.sceneViewport.Height == viewport.Height,
              "save draws at capture size and presents to the editor without a third scene");
        const auto& view = app.ViewportRect();
        Check(device.presentViewport.X == static_cast<DWORD>(view.left) &&
                  device.presentViewport.Y == static_cast<DWORD>(view.top) &&
                  device.presentViewport.Width == static_cast<DWORD>(view.right - view.left) &&
                  device.presentViewport.Height == static_cast<DWORD>(view.bottom - view.top),
              "restore the editor viewport before the save frame's Present");
        return path;
    };
    for (auto name : {L"image.bmp", L"image.jpg", L"image.png", L"image.dds", L"image.dib",
                      L"image.pfm", L"image.hdr", L"image.png.jpg"}) {
        const auto file = render(name);
        Check(std::filesystem::file_size(file) > 32, "saved image");
        if (file.filename() == L"image.png.jpg") {
            std::ifstream input(file, std::ios::binary);
            Check(input.get() == 0xff && input.get() == 0xd8, "JPG takes priority over PNG");
        }
    }
    const auto scenes = device.scenes;
    const auto presents = device.presents;
    FrameDriver(&app);
    Check(!app.MessageSeen() && device.scenes == scenes && device.presents == presents,
          "an idle low power tick does not replace the capture textures");
    Check(!std::filesystem::exists(render(L"unknown.PNG")), "case-sensitive format selection");
    Check(!std::filesystem::exists(render(L"missing/failure.png")), "D3DX save failure");
    const auto beforeCancel = device.scenes;
    const auto cancel = start(L"cancel.png");
    Check(PostMessageW(app.RecordingWindow(), WM_CLOSE, 0, 0), "queue cancellation");
    MSG message{};
    while (app.RecordingWindow() && DispatchPendingMessage(message))
        Check(message.message != WM_QUIT, "closing a preview must not quit the editor");
    CheckEditor(app);
    Check(!std::filesystem::exists(cancel) && device.scenes == beforeCancel,
          "queued close takes priority over the first preview frame");
    start(L"cancel.png");
    FrameDriver(&app);
    SendMessageW(app.RecordingWindow(), WM_KEYDOWN, VK_ESCAPE, 0);
    CheckEditor(app);
    Check(!std::filesystem::exists(cancel), "cancel after preview");

    const auto fail = f.directory / L"failure.png";
    device.failure = Failure::Bind;
    Check(!StartImageCapture(app, fail.c_str()), "binding failure");
    CheckEditor(app);
    for (auto failure : {Failure::Begin, Failure::SystemSurface, Failure::Readback, Failure::Upload,
                         Failure::Present, Failure::BackBuffer, Failure::Copy}) {
        if (failure == Failure::BackBuffer)
            Check(PostDeviceReset(&app), "drop cached back buffer");
        start(L"failure.png");
        if (failure == Failure::Copy)
            FrameDriver(&app);
        const auto copies = device.copies;
        device.failure = failure;
        FrameDriver(&app);
        device.failure = Failure::None;
        CheckEditor(app);
        Check(!std::filesystem::exists(fail), "failed frame is not saved");
        if (failure == Failure::Copy)
            Check(device.copies == copies + 2, "retry failed linear copy exactly once");
    }
    start(L"failure.png");
    FrameDriver(&app);
    device.colorResults.push_back(E_OUTOFMEMORY);
    FrameDriver(&app);
    CheckEditor(app);
    Check(!std::filesystem::exists(fail), "failed resolve surface allocation");

    app.RenderWidth() = 96;
    device.failure = Failure::Reset;
    Check(!StartImageCapture(app, fail.c_str()), "failed growth");
    CheckEditor(app);
    const auto resets = device.resets;
    const auto wide = render(L"wide.png");
    Check(device.resets == resets + 2 && std::filesystem::exists(wide),
          "grow both dimensions, save, then reset to the editor size");
    const auto uploads = device.uploads;
    app.RenderWidth() = 32;
    device.colorResults.push_back(E_OUTOFMEMORY);
    Check(std::filesystem::exists(render(L"backbuffer.png")) && device.uploads == uploads &&
              app.Renderer()->multisampleAvailable,
          "direct back buffer fallback");
}

void CheckMultisampling(Fixture& f, CaptureDevice& device, D3DDEVTYPE type) {
    auto& app = *f.app;
    auto& renderer = *f.renderer;
    auto& pp = renderer.presentParameters;
    for (auto mode : {D3DMULTISAMPLE_4_SAMPLES, D3DMULTISAMPLE_2_SAMPLES}) {
        if (FAILED(f.d3d->CheckDeviceMultiSampleType(0, type, pp.BackBufferFormat, TRUE, mode,
                                                     nullptr)) ||
            FAILED(f.d3d->CheckDeviceMultiSampleType(0, type, pp.AutoDepthStencilFormat, TRUE, mode,
                                                     nullptr)))
            continue;
        pp.MultiSampleType = mode;
        renderer.multisampleAvailable = 1;
        Check(PostDeviceReset(&app), "enable MSAA");
        const auto file = f.directory / L"multisample.png";
        const auto uploads = device.uploads;
        Check(StartImageCapture(app, file.c_str()), "start MSAA capture");
        FrameDriver(&app);
        FrameDriver(&app);
        CheckEditor(app);
        Check(device.uploads == uploads && std::filesystem::file_size(file) > 32,
              "resolve a multisampled back buffer without CPU filtering");
        std::printf("Exported with %d samples per pixel\n", static_cast<int>(mode));
        return;
    }
    std::puts("No compatible multisample mode for the color/depth pair");
}

int Run() {
    Fixture f;
    if (!f.ready)
        return 77;
    auto& app = *f.app;
    auto& r = *f.renderer;
    D3DDEVICE_CREATION_PARAMETERS creation{};
    Check(SUCCEEDED(f.device->GetCreationParameters(&creation)), "device type");
    if (creation.DeviceType == D3DDEVTYPE_NULLREF)
        return 77;

    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = ObservePreview;
    wc.lpszClassName = L"RecWindow";
    CaptureDevice device(f.device);
    r.device = &device;
    r.screenWidth = r.screenHeight = 64;
    r.backbufferFormat = D3DFMT_A8R8G8B8;
    auto& pp = r.presentParameters;
    pp = {};
    pp.Windowed = TRUE;
    pp.hDeviceWindow = f.window;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.BackBufferWidth = pp.BackBufferHeight = 64;
    pp.BackBufferFormat = r.backbufferFormat;
    pp.EnableAutoDepthStencil = TRUE;
    pp.AutoDepthStencilFormat = D3DFMT_D24S8;
    Check(PostDeviceReset(&app), "initialize capture device");
    app.RenderWidth() = 80;
    app.RenderHeight() = 32;
    expectWindowError = true;
    Check(!StartImageCapture(app, (f.directory / L"no-window.png").c_str()) && !expectWindowError,
          "window creation failure after growing the target");
    CheckEditor(app);
    Check(RegisterClassW(&wc) != 0, "register capture window");
    CheckFrameClock(app);
    CheckFilter(app);
    CheckScreenTexture(app, device);
    CheckImages(f, device);
    CheckMultisampling(f, device, creation.DeviceType);
    Check(PostDeviceReset(&app), "release all default pool surfaces");
    r.device = f.device;
    return dialogs ? 1 : 0;
}

} // namespace

int main() {
    SetWindowsHookExW(WH_CBT, ConfirmCancel, nullptr, GetCurrentThreadId());
    try {
        return Run();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
