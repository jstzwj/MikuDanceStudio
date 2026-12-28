#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <wrl/client.h>

#include "capture.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/mme_bridge.hpp"
#include "mikudancestudio/ported_funcs.hpp"

namespace mikudancestudio::capture {
namespace {

bool Resize(MMDApp& app, int width, int height) {
    auto& renderer = *app.Renderer();
    renderer.screenWidth = width;
    renderer.screenHeight = height;
    renderer.presentParameters.BackBufferWidth = width;
    renderer.presentParameters.BackBufferHeight = height;
    return PostDeviceReset(&app);
}

RECT CropFourByThree(RECT area) {
#ifdef _WIN64
    using Scalar = float;
#else
    using Scalar = double;
#endif
    const Scalar width = area.right - area.left;
    const Scalar height = area.bottom - area.top;
    const Scalar fittedWidth = height * 4 / 3;
    if (width > fittedWidth) {
        const Scalar sum = area.left + area.right;
        area.left = static_cast<LONG>((sum - fittedWidth) / 2);
        area.right = static_cast<LONG>((sum + fittedWidth) / 2);
    } else {
        const Scalar sum = area.top + area.bottom;
        const Scalar fittedHeight = width * 3 / 4;
        area.top = static_cast<LONG>((sum - fittedHeight) / 2);
        area.bottom = static_cast<LONG>((sum + fittedHeight) / 2);
    }
    return area;
}

} // namespace

bool PrepareSize(MMDApp& app) {
    const auto* renderer = app.Renderer();
    const int width = app.RenderWidth();
    const int height = app.RenderHeight();
    if (!renderer || !renderer->device || width <= 0 || height <= 0)
        return false;

    app.state.savedScreenWidth = renderer->screenWidth;
    app.state.savedScreenHeight = renderer->screenHeight;
    if (width <= renderer->screenWidth && height <= renderer->screenHeight)
        return true;
    // If either dimension grows, MMD switches both dimensions to the output size.
    if (Resize(app, width, height))
        return true;
    RestoreSize(app);
    return false;
}

void RestoreSize(MMDApp& app, bool resetRequired) {
    const auto* renderer = app.Renderer();
    const auto width = app.state.savedScreenWidth;
    const auto height = app.state.savedScreenHeight;
    if (renderer &&
        (resetRequired || renderer->screenWidth > width || renderer->screenHeight > height))
        Resize(app, width, height);
}

bool PrepareTarget(D3DRenderer& renderer) {
    auto* device = renderer.device;
    if (!device)
        return false;
    if (renderer.multisampleAvailable)
        return true;

    // Reset drops the cached lockable surface. Allocation failure falls back
    // to rendering directly into the back buffer at the requested resolution.
    if (!renderer.captureSurface &&
        device->CreateRenderTarget(renderer.screenWidth, renderer.screenHeight,
                                   renderer.backbufferFormat, D3DMULTISAMPLE_NONE, 0, TRUE,
                                   &renderer.captureSurface, nullptr) != D3D_OK) {
        renderer.multisampleAvailable = 1;
        return true;
    }
    return renderer.captureSurface != nullptr;
}

bool BindTarget(D3DRenderer& renderer) {
    if (!PrepareTarget(renderer))
        return false;
    return renderer.multisampleAvailable ||
           SUCCEEDED(renderer.device->SetRenderTarget(0, renderer.captureSurface));
}

IDirect3DSurface9* BackBuffer(D3DRenderer& renderer) {
    if (!renderer.backbufferSurface && renderer.device &&
        FAILED(renderer.device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO,
                                              &renderer.backbufferSurface)))
        return nullptr;
    return renderer.backbufferSurface;
}

bool RestoreTarget(D3DRenderer& renderer) {
    if (renderer.multisampleAvailable)
        return true;
    auto* backBuffer = BackBuffer(renderer);
    return renderer.device && backBuffer &&
           SUCCEEDED(renderer.device->SetRenderTarget(0, backBuffer));
}

HRESULT CopyRect(IDirect3DDevice9* device, IDirect3DSurface9* source, const RECT& from,
                 IDirect3DSurface9* target, const RECT* to) {
    mme::PreRenderTargetCopy(device, source);
    HRESULT hr = device->StretchRect(source, &from, target, to, D3DTEXF_LINEAR);
    if (hr != D3D_OK)
        hr = device->StretchRect(source, &from, target, to, D3DTEXF_NONE);
    return hr;
}

HRESULT ReadTarget(IDirect3DDevice9* device, IDirect3DSurface9* source, IDirect3DSurface9* system) {
    mme::PreRenderTargetCopy(device, source);
    return device->GetRenderTargetData(source, system);
}

void UpdateAccessoryTexture(MMDApp& app) {
    const auto mode = app.CaptureMode();
    if (mode != ScreenCaptureMode::FullFrame && mode != ScreenCaptureMode::CropFourByThree)
        return;

    auto& renderer = *app.Renderer();
    auto* device = renderer.device;
    auto*& texture = app.CaptureTexture();
    if (!texture) {
        const auto create = [&](UINT size) {
            return device->CreateTexture(size, size, 1, D3DUSAGE_RENDERTARGET, D3DFMT_X8R8G8B8,
                                         D3DPOOL_DEFAULT, &texture, nullptr);
        };
        const auto hr = create(1024);
        if (hr == D3DERR_OUTOFVIDEOMEMORY || hr == E_OUTOFMEMORY)
            create(512);
        if (!texture)
            return;
    }

    Microsoft::WRL::ComPtr<IDirect3DSurface9> target;
    if (FAILED(texture->GetSurfaceLevel(0, &target)))
        return;
    auto* backBuffer = BackBuffer(renderer);
    if (!backBuffer)
        return;
    RECT area = app.RecordingWindow() ? RECT{0, 0, app.RenderWidth(), app.RenderHeight()}
                                      : app.ViewportRect();
    if (mode == ScreenCaptureMode::CropFourByThree)
        area = CropFourByThree(area);
    CopyRect(device, backBuffer, area, target.Get());
}

} // namespace mikudancestudio::capture
