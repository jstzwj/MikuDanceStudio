#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikudancestudio/menu_commands.h"
#include <Windows.h>
#include <d3d9.h>

#include <cstdint>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/mme_bridge.hpp"
#include "mikudancestudio/ported_funcs.hpp"

#include "fx_slots.hpp"
#include "shadow_resources.hpp"

namespace mikudancestudio {
namespace {

template <class T> void ReleaseResource(T*& resource) {
    if (resource) {
        resource->Release();
        resource = nullptr;
    }
}

} // namespace

void ReleaseShadowResources(D3DRenderer& renderer) {
    ReleaseResource(renderer.shadowSurface);
    ReleaseResource(renderer.hdrTexture);
    ReleaseResource(renderer.shadowDepthSurface);
}

bool PostDeviceReset(MMDApp* app) {
    ReleaseResource(app->CaptureTexture());
    ReleaseResource(app->AviBackgroundTexture());
    ReleaseResource(app->AviBackgroundSurface());
    ReleaseResource(app->CaptureRenderTarget());
    ReleaseResource(app->CaptureSystemSurface());

    auto* renderer = app->Renderer();
    if (!renderer)
        return false;
    ReleaseResource(renderer->captureSurface);
    ReleaseResource(renderer->depthStencilSurface);
    ReleaseResource(renderer->backbufferSurface);
    ReleaseShadowResources(*renderer);

    if (renderer->effect)
        fx::OnLostDevice(renderer->effect);
    mme::OnLostDevice(app);

    auto* device = renderer->device;
    if (!device)
        return false;
    // MME wraps Reset itself. The scene effect resumes after the device states are restored.
    if (FAILED(device->Reset(&renderer->presentParameters)))
        return false;
    mme::OnResetDevice(app);
    InitRenderStates(app);

    const auto menu = GetMenu(static_cast<HWND>(app->state.hwnd));
    const auto flags = GetMenuState(menu, MDS_CMD_TOGGLE_ANTIALIASING, MF_BYCOMMAND);
    device->SetRenderState(D3DRS_MULTISAMPLEANTIALIAS, (flags & MF_CHECKED) != 0);
    if (renderer->effect)
        fx::OnResetDevice(renderer->effect);

    if (app->FullscreenMode())
        RefreshSeparateWindowViewport(app);
    else
        RefreshMainWindowViewport(app);

    app->state.recentFile0[0] = 0;
    app->state.recentFile1[0] = 0;
    app->state.recentFile2[0] = 0;
    return true;
}

} // namespace mikudancestudio
