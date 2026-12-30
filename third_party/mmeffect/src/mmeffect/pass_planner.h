#pragma once

#include <map>
#include <d3d9.h>
#include <d3dx9.h>

namespace mme {

class MmeContext;
class EmmSceneMapping;
class ModelData;
struct RenderSnapshot;

void SasEnsureHostCallbacksInstalled();
HRESULT SasDefaultDrawBufferPass(ID3DXEffect* effect, IDirect3DDevice9* device, int passIndex);
void MmeDrawModel(ModelData* model, const RenderSnapshot& snap);

void MmeBuildRenderPlan(MmeContext* ctx, const std::map<int, ModelData*>& visible,
                        EmmSceneMapping* mapping = nullptr);
void MmeResetRenderPass(MmeContext* ctx);
void MmeAdvanceRenderPass(MmeContext& ctx, int remaining);

void MmeBeginSceneEffects(MmeContext* ctx);
void MmeRunPostEffect(MmeContext* ctx);
HRESULT MmeSnapshotMainTargets(MmeContext* ctx, bool clearColorsValid, bool depthStaged,
                               D3DCOLOR clearColor, float clearDepth);

} // namespace mme
