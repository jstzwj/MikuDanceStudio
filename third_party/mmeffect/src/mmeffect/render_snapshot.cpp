#include "render_snapshot.h"

#include <d3dx9.h>

#include "mmhack_api.h"
#include "mme_context.h"
#include "mme_globals.h"
#include "model_data.h"

namespace mme {
namespace {

D3DMATRIX EffectMatrix(ID3DXEffect& effect, MmeParamIndex index)
{
    D3DXMATRIX value;
    if (effect.GetMatrix(g_standardEffect.handles[index], &value) != S_OK)
        return {};
    return value;
}

D3DCOLORVALUE EffectColor(ID3DXEffect& effect, MmeParamIndex index)
{
    float rgba[4]{};
    effect.GetFloatArray(g_standardEffect.handles[index], rgba, 4);
    return {rgba[0], rgba[1], rgba[2], rgba[3]};
}

void CaptureEffect(const ModelData& model, ID3DXEffect& effect, RenderSnapshot& snap)
{
    snap.world_view_projection = EffectMatrix(effect, kParamMatWorldViewProj);
    snap.light_view_projection = EffectMatrix(effect, kParamMatLightViewProj);
    if (model.isAccessory()) {
        snap.model_world = model.plan().world;
        snap.effect_world = EffectMatrix(effect, kParamMatWorld);
    } else {
        snap.model_world = ObjectPlanState::Identity();
        snap.effect_world = snap.model_world;
    }
    snap.edge_color = EffectColor(effect, kParamEgColor);
    snap.toon_color = EffectColor(effect, kParamToonColor);
    snap.specular_color = EffectColor(effect, kParamSpcColor);
    snap.diffuse_color = EffectColor(effect, kParamDifColor);
    BOOL transparent = FALSE;
    effect.GetBool(g_standardEffect.handles[kParamTransp], &transparent);
    snap.transparent = transparent;
    snap.texture_add = EffectColor(effect, kParamTexCAdd);
    snap.texture_multiply = EffectColor(effect, kParamTexCMul);
    snap.sphere_add = EffectColor(effect, kParamSphCAdd);
    snap.sphere_multiply = EffectColor(effect, kParamSphCMul);
}

void CaptureFixedFunction(const ModelData& model, RenderSnapshot& snap)
{
    D3DXMATRIX world(D3DMATRIX{});
    if (auto* device = model.device())
        device->GetTransform(D3DTS_WORLD, &world);

    D3DXMATRIX local, lightViewProjection;
    D3DXMatrixMultiply(&local, &world, &g_sceneTransforms.world.inverse);
    D3DXMatrixMultiply(&lightViewProjection, &local, &g_sceneTransforms.light.viewProjection);
    snap.light_view_projection = lightViewProjection;
    snap.model_world = local;
    snap.effect_world = local;
    snap.effect_world._41 = snap.effect_world._42 = snap.effect_world._43 = 0.0f;
}

} // namespace

void MmeUpdateModelRenderSnapshot(ModelData& model, RenderSnapshot& snap)
{
    model.vertexCount();
    auto* effect = static_cast<ID3DXEffect*>(GetCurrentEffect());
    snap.effect_file_used = IsEffectFileUsed() != FALSE;
    snap.base_texture = GetTexture();
    snap.base_texture_present = snap.base_texture != nullptr;
    snap.toon_texture = GetToonTexture();
    snap.sphere_texture = GetSphereMapTexture();
    snap.sphere_mode = GetSphereMapMode();
    snap.toon_used = IsToonUsed() != FALSE;
    snap.subset_index = GetCurrentSubsetIndex();

    if (!snap.effect_file_used)
        CaptureFixedFunction(model, snap);
    else if (effect)
        CaptureEffect(model, *effect, snap);
    if (effect)
        snap.rotation = EffectMatrix(*effect, kParamMatRotate);

    if (snap.draw_type < MMH_DRAW_NORMAL_NOSELFSHADOW || snap.draw_type > MMH_DRAW_ZPLOT)
        return;
    snap.draw_type_index = snap.draw_type - MMH_DRAW_NORMAL_NOSELFSHADOW;

    // Scene scripts replay the first subset's device state for this turn.
    if (model.renderClass() != kSasOrderStandard && model.snapshot().subset_index < 0) {
        model.snapshot() = snap;
        if (auto* ctx = MmeGetContext())
            model.snapshot().binding_context = ctx->stateBlocks.capture();
    }
}

} // namespace mme
