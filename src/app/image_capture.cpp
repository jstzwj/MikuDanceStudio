#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <wrl/client.h>

#include <cwchar>
#include <optional>

#include "image_capture.hpp"
#include "../render/capture.hpp"
#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"

namespace mikudancestudio {
namespace {

constexpr char kWindowTitle[] = "\x98\x5E\x89\xE6\x92\x86(0 frame)";
constexpr char kCreateWindowJp[] =
    "\x98\x5E\x89\xE6\x83\x45\x83\x42\x83\x93\x83\x68\x83\x45\x8D\xEC\x90\xAC";

std::optional<D3DXIMAGE_FILEFORMAT> ImageFormat(const wchar_t* path) {
    // MMD searches the complete path in this order, including directory names.
    static constexpr struct {
        const wchar_t* extension;
        D3DXIMAGE_FILEFORMAT format;
    } formats[] = {
        {L".bmp", D3DXIFF_BMP}, {L".jpg", D3DXIFF_JPG}, {L".png", D3DXIFF_PNG},
        {L".dds", D3DXIFF_DDS}, {L".dib", D3DXIFF_DIB}, {L".pfm", D3DXIFF_PFM},
        {L".hdr", D3DXIFF_HDR},
    };
    for (const auto& entry : formats)
        if (std::wcsstr(path, entry.extension))
            return entry.format;
    return std::nullopt;
}

bool SaveImage(MMDApp& app) {
    const auto format = ImageFormat(app.CaptureSavePath());
    if (!format)
        return false;

    auto& renderer = *app.Renderer();
    auto* device = renderer.device;
    const RECT area{0, 0, app.RenderWidth(), app.RenderHeight()};
    Microsoft::WRL::ComPtr<IDirect3DSurface9> image;
    if (device->CreateRenderTarget(area.right, area.bottom, renderer.backbufferFormat,
                                   D3DMULTISAMPLE_NONE, 0, FALSE, &image, nullptr) != D3D_OK)
        return false;
    auto* source = capture::BackBuffer(renderer);
    if (!source || capture::CopyRect(device, source, area, image.Get(), &area) != D3D_OK)
        return false;
    return SUCCEEDED(
        d3dx::Api::saveSurfaceToFileW(app.CaptureSavePath(), *format, image.Get(), nullptr, &area));
}

void CloseImageWindow(MMDApp& app, bool deviceLost = false) {
    const bool reset = deviceLost || (app.Renderer() && !capture::RestoreTarget(*app.Renderer()));
    if (app.RecordingWindow())
        DestroyWindow(app.RecordingWindow());
    app.RecordingWindow() = nullptr;
    capture::RestoreSize(app, reset);
    RefreshMainWindowViewport(&app);
    app.state.imageSavePending = 0;
    app.state.imageCaptureRequested = 0;
}

} // namespace

bool StartImageCapture(MMDApp& app, const wchar_t* path) {
    if (app.RecordingWindow() || app.ImageCaptureActive() || !path || !*path ||
        std::wcslen(path) >= _countof(app.CaptureSavePath()) || !capture::PrepareSize(app))
        return false;
    wcscpy_s(app.CaptureSavePath(), path);

    RECT bounds{0, 0, app.RenderWidth(), app.RenderHeight()};
    const DWORD style = WS_POPUP | WS_CAPTION;
    AdjustWindowRect(&bounds, style, FALSE);
    const auto window = CreateWindowExA(0, "RecWindow", kWindowTitle, style | WS_SYSMENU,
                                        app.SidebarWidth() + 50, 100, bounds.right - bounds.left,
                                        bounds.bottom - bounds.top, app.MainWindow(), nullptr,
                                        static_cast<HINSTANCE>(app.HInstance()), nullptr);
    if (!window) {
        capture::RestoreSize(app);
        MessageBoxA(app.MainWindow(), "CreateWindow failed",
                    app.EnglishUI() ? "create main window" : kCreateWindowJp, MB_TOPMOST);
        return false;
    }
    app.RecordingWindow() = window;
    ShowWindow(window, SW_SHOW);
    UpdateWindow(window);
    if (!capture::BindTarget(*app.Renderer())) {
        CloseImageWindow(app);
        return false;
    }
    if ((app.AviBackgroundEnabled() == 1 ||
         app.CaptureMode() == ScreenCaptureMode::BackgroundRefresh) &&
        app.AviStream())
        AviBgOverlayRefresh(&app);
    RefreshMainWindowViewport(&app);
    InvalidateRect(app.MainWindow(), &app.ViewportRect(), FALSE);
    app.MessageSeen() = 1;
    app.state.imageCaptureRequested = 1;
    return true;
}

void CancelImageCapture(MMDApp& app, bool deviceLost) {
    if (app.ImageCaptureActive())
        CloseImageWindow(app, deviceLost);
}

void AdvanceImageCapture(MMDApp& app) {
    // The first capture frame primes the scene and its screen textures.
    if (app.state.imageSavePending) {
        if (!SaveImage(app))
            OutputDebugStringW(L"Could not save the rendered image.\n");
        CloseImageWindow(app);
    } else if (app.state.imageCaptureRequested) {
        app.state.imageSavePending = 1;
        app.state.imageCaptureRequested = 0;
    }
}

} // namespace mikudancestudio
