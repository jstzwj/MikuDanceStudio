#include "camera.hpp"
#include "capture.hpp"
#include "model_materials.hpp"
#include "shadow_resources.hpp"

#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/ported_funcs.hpp"

#include <cmath>

namespace mikudancestudio {

bool UseEffectModelRenderer(MMDApp* app) {
    // The frame driver reads bit zero of both byte flags on each pass.
    const bool active = (app->PlaybackActive() & 1) || app->UsesViewportTool();
    return active && app->SelfShadowMode() > 0 && (app->state.selfShadowEnabled & 1);
}

namespace {

D3DXMATRIX WorldViewProjection(const D3DXMATRIX& world, const D3DXMATRIX& view,
                               const D3DXMATRIX& projection) {
    D3DXMATRIX worldView, result;
    D3DXMatrixMultiply(&worldView, &world, &view);
    D3DXMatrixMultiply(&result, &worldView, &projection);
    return result;
}

struct ShadowProjection {
    float scale;
    float perspective;
    float offset;
};

ShadowProjection ShadowProfile(const D3DVECTOR& light, float distance, bool modeOne) {
    D3DXVECTOR3 direction(light.x, light.y, light.z);
    D3DXVec3Normalize(&direction, &direction);
    // The projection tapers symmetrically near either end of the camera's Z axis.
    const float alignment = std::fabs(direction.z);
    if (alignment > 0.9f) {
        const float edge = 1.0f - alignment;
        return {distance, edge, -edge};
    }
    if (alignment > 0.8f) {
        const float offset = alignment * 9.0f - 8.2f;
        if (modeOne)
            return {(10.0f - (alignment + 0.1f) * 10.0f) * distance + distance,
                    3.7f - alignment * 4.0f, offset};
        return {(19.0f - alignment * 20.0f) * distance, 8.2f - alignment * 9.0f, offset};
    }
    return {modeOne ? distance + distance : distance * 3.0f, modeOne ? 0.5f : 1.0f, -1.0f};
}

void PrepareLightProjection(MMDApp& app, const D3DXMATRIX& world, ID3DXEffect& effect) {
    const auto target = CameraEye(app);
    const auto& light = app.SceneLight().Direction;
    const D3DXVECTOR3 eye(target.x - light.x * 50.0f, target.y - light.y * 50.0f,
                          target.z - light.z * 50.0f);
    const D3DXVECTOR3 up(0.0f, 0.0f, 1.0f);
    D3DXMATRIX view;
    D3DXMatrixLookAtLH(&view, &eye, &target, &up);

    const float distance = app.ShadowDistance();
    const bool modeOne = app.SelfShadowMode() == 1;
    const auto profile = ShadowProfile(light, distance, modeOne);
    effect.SetBool("parthf", !modeOne);
    D3DXMATRIX projection(D3DMATRIX{});
    projection._11 = projection._22 = profile.scale;
    projection._33 = distance * 0.15f;
    projection._44 = 1.0f;
    D3DXMATRIX shadow = WorldViewProjection(world, view, projection);

    // Apply the perspective warp in [-1, 1] depth and return to D3D depth in [0, 1].
    D3DXMATRIX transform;
    D3DXMatrixScaling(&transform, 1.0f, 1.0f, 2.0f);
    D3DXMatrixMultiply(&shadow, &shadow, &transform);
    D3DXMatrixTranslation(&transform, 0.0f, 0.0f, -1.0f);
    D3DXMatrixMultiply(&shadow, &shadow, &transform);
    D3DXMatrixIdentity(&transform);
    transform._24 = profile.perspective;
    transform._42 = profile.offset;
    D3DXMatrixMultiply(&shadow, &shadow, &transform);
    D3DXMatrixTranslation(&transform, 0.0f, 0.0f, 1.0f);
    D3DXMatrixMultiply(&shadow, &shadow, &transform);
    D3DXMatrixScaling(&transform, 1.0f, 1.0f, 0.5f);
    D3DXMatrixMultiply(&shadow, &shadow, &transform);
    app.LightViewProjection() = shadow;
}

bool PrepareShadowTargets(D3DRenderer& renderer) {
    if (!EnsureShadowTexture(renderer) || !EnsureShadowSurfaces(renderer))
        return false;
    auto* device = renderer.device;
    if (!capture::BackBuffer(renderer))
        return false;
    if (!renderer.depthStencilSurface &&
        FAILED(device->GetDepthStencilSurface(&renderer.depthStencilSurface)))
        return false;
    return true;
}

} // namespace

void RenderShadowMap(MMDApp* app, const FrameTransforms& frame) {
    auto* renderer = app->Renderer();
    auto* device = renderer->device;
    auto* effect = renderer->effect;
    if (!device || !effect || !PrepareShadowTargets(*renderer))
        return;

    D3DVIEWPORT9 oldViewport;
    if (FAILED(device->GetViewport(&oldViewport)))
        return;
    const UINT width = renderer->renderTargetWidth;
    const UINT height = renderer->renderTargetHeight;
    effect->SetTechnique("ZValuePlotTec");
    device->SetTextureStageState(1, D3DTSS_TEXCOORDINDEX, 1);
    device->SetTextureStageState(2, D3DTSS_TEXCOORDINDEX, 2);
    IDirect3DSurface9* targetSurface =
        renderer->multisampleAvailable == 0 && app->RecordingWindow() != nullptr
            ? renderer->captureSurface
            : renderer->backbufferSurface;
    if (FAILED(device->SetRenderTarget(0, renderer->shadowSurface)))
        return;
    if (FAILED(device->SetDepthStencilSurface(renderer->shadowDepthSurface))) {
        device->SetRenderTarget(0, targetSurface);
        device->SetViewport(&oldViewport);
        return;
    }
    device->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFFFFFFFFu, 1.0f, 0);
    device->SetTexture(0, nullptr);
    D3DVIEWPORT9 shadowViewport{0, 0, width, height, 0.0f, 1.0f};
    device->SetViewport(&shadowViewport);

    D3DXMATRIX projection(D3DMATRIX{});
    device->GetTransform(D3DTS_PROJECTION, &projection);
    PrepareLightProjection(*app, frame.world, *effect);

    UINT passes = 0;
    app->ActiveRenderPass() = AccessoryRenderPass::ModelEffect;
    if (SUCCEEDED(effect->Begin(&passes, 0))) {
        RenderAccessoriesShadow(app);
        // Each accessory premultiplies its placement. Models use the scene matrices directly.
        effect->SetMatrix("matLightViewProj", &app->LightViewProjection());
        app->WorldViewProjection() = WorldViewProjection(frame.world, frame.view, projection);
        effect->SetMatrix("matWorldViewProj", &app->WorldViewProjection());
        // Shadow casters follow slot order, including models with duplicate display indices.
        for (int slot = 0; slot < kModelSlotCount; ++slot) {
            auto* model = app->ModelSlot(slot);
            if (model == nullptr || model->shadowEnabled == 0)
                continue;
            app->ActiveRenderObject() = model;
            DrawModelShadowCasters(app, model);
            app->ActiveRenderObject() = nullptr;
        }
        effect->End();
    }
    app->ActiveRenderPass() = AccessoryRenderPass::None;
    device->SetVertexShader(nullptr);
    device->SetPixelShader(nullptr);
    device->SetRenderTarget(0, targetSurface);
    device->SetDepthStencilSurface(renderer->depthStencilSurface);
    device->SetViewport(&oldViewport);
    device->SetTransform(D3DTS_PROJECTION, &projection);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    device->SetRenderState(D3DRS_CULLMODE, D3DCULL_CCW);
}

} // namespace mikudancestudio
