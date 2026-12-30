#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikudancestudio/menu_commands.h"
#include <Windows.h>
#include <d3d9.h>

#include "device_lifecycle.hpp"

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/mme_bridge.hpp"
#include "mikudancestudio/ported_funcs.hpp"

#include <d3dx9.h>
#include "shadow_resources.hpp"

namespace mikudancestudio {

void ReleaseShadowResources(D3DRenderer& renderer) {
    ReleaseResource(renderer.shadowSurface);
    ReleaseResource(renderer.shadowMapTexture);
    ReleaseResource(renderer.shadowDepthSurface);
}

static void ReleaseReadbackSurfaces(MMDApp& app) {
    ReleaseResource(app.CaptureRenderTarget());
    ReleaseResource(app.CaptureSystemSurface());
}

void ReleaseRecordingBuffers(MMDApp& app) {
    ReleaseReadbackSurfaces(app);
    app.ReleaseCaptureReadbackPixels();
}

void ReleaseDeviceSurfaces(MMDApp& app) {
    ReleaseResource(app.CaptureTexture());
    ReleaseResource(app.AviBackgroundTexture());
    ReleaseResource(app.AviBackgroundSurface());
    ReleaseReadbackSurfaces(app);
    if (auto* renderer = app.Renderer()) {
        ReleaseResource(renderer->captureSurface);
        ReleaseResource(renderer->depthStencilSurface);
        ReleaseResource(renderer->backbufferSurface);
        ReleaseShadowResources(*renderer);
    }
}

bool PostDeviceReset(MMDApp* app) {
    auto* renderer = app->Renderer();
    auto& state = app->ResetState();
    if (!renderer || !renderer->device || state == DeviceResetState::Resetting)
        return false;

    // Reset can dispatch window messages. Keep nested requests out of this transition.
    const bool firstAttempt =
        std::exchange(state, DeviceResetState::Resetting) == DeviceResetState::Ready;
    ReleaseDeviceSurfaces(*app);
    if (firstAttempt) {
        if (renderer->effect)
            renderer->effect->OnLostDevice();
        mme::OnLostDevice(app);
    }

    auto* device = renderer->device;
    auto& parameters = renderer->presentParameters;
    const auto requested = parameters;
    if (FAILED(device->Reset(&parameters))) {
        parameters = requested;
        state = DeviceResetState::Pending;
        return false;
    }

    mme::OnResetDevice(app);
    InitRenderStates(app);

    const auto menu = GetMenu(app->MainWindow());
    const auto flags = GetMenuState(menu, MDS_CMD_TOGGLE_ANTIALIASING, MF_BYCOMMAND);
    device->SetRenderState(D3DRS_MULTISAMPLEANTIALIAS, (flags & MF_CHECKED) != 0);
    if (renderer->effect)
        renderer->effect->OnResetDevice();

    if (app->FullscreenMode())
        RefreshSeparateWindowViewport(app);
    else
        RefreshMainWindowViewport(app);

    app->state.recentFile0[0] = 0;
    app->state.recentFile1[0] = 0;
    app->state.recentFile2[0] = 0;
    state = DeviceResetState::Ready;
    return true;
}

bool WaitForDeviceReset(MMDApp& app) {
    auto* device = app.Renderer()->device;
    const bool stereo = app.AviStereoOutput() != 0;
    for (;;) {
        const HRESULT status = device->TestCooperativeLevel();
        if (status != D3DERR_DEVICELOST)
            return status == D3DERR_DEVICENOTRESET;
        Sleep(1);
        MSG msg{};
        if (!app.FullscreenMode() && !stereo) {
            if (PeekMessageA(&msg, nullptr, WM_CLOSE, WM_CLOSE, PM_NOREMOVE))
                return false;
            continue;
        }
        if (!PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE))
            continue;
        if (msg.message == WM_QUIT) {
            PostQuitMessage(static_cast<int>(msg.wParam));
            return false;
        }
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
        if (stereo && !app.FrameStepPlayback())
            return false;
    }
}

bool ResumeRendering(MMDApp& app) {
    if (app.ResetState() == DeviceResetState::Ready)
        return true;
    if (app.ResetState() == DeviceResetState::Resetting)
        return false;
    auto* renderer = app.Renderer();
    if (!renderer || !renderer->device)
        return false;
    const HRESULT status = renderer->device->TestCooperativeLevel();
    if (status != D3D_OK && status != D3DERR_DEVICENOTRESET)
        return false;
    return PostDeviceReset(&app);
}

} // namespace mikudancestudio
