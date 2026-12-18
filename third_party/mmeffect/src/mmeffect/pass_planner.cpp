// pass_planner.cpp - see pass_planner.h
#include "pass_planner.h"

#include <algorithm>
#include <set>
#include <cstdint>
#include <wrl/client.h>
#include <cstdio>
#include <cstring>
#include <map>
#include <deque>

#include "MMDExport.h"   // ExpGetPmd*/ExpGetAcs*/ExpGet/SetRenderRepeatCount
#include "mmhack_api.h"  // GetClearColor / LoadedPMMFile

#include "effect_engine.h"   // MmeDxErrDescription + MmeEngineForEachSas
#include "emm_manager.h"
#include "material_bind.h"
#include "mme_context.h"
#include "mme_globals.h"
#include "mme_log.h"
#include "mme_util.h"
#include "model_data.h"
#include "sas_interpreter.h"   // [PHASE3 wiring] host callbacks
#include "sas_exec.h"          // [PHASE3 wiring] SasEffect full definition

namespace mme {

namespace {

// [R3 forward declaration] the host slots (SasDefaultDrawBufferPass /
// SasHostRunPass, above the definition) bind the scene walk carrier's
// whole-object record through the same current-turn resolver the scene
// drivers use - the definition sits with the other record helpers below.
static MaterialBinding* MmeSceneRecordBinding(ModelData* record);

// [PHASE3 wiring] the fullscreen-quad pass draw for post-effect techniques
// (RunPass kind 1), a 1:1 port of MMEffect.dll v0.37 x64 [0x18005A9C0]
// (verified by full decompile + disasm, IDA session 2109c52a, 2026-09-15).
// The original draws a screen-covering TRIANGLEFAN of four XYZ|NORMAL|TEX1
// vertices (SetFVF(274) = 0x112, stride 32, DrawPrimitiveUP) in NDC with a
// one-pixel outward expansion on the left and top edges, wrapped in the
// effect sandwich Begin / param-bind / SetFVF / BeginPass / draw / EndPass /
// End, between a save-clear-restore of four render states and the geometry
// bindings (vertex declaration, stream-0 source, indices). NOT XYZRHW and
// NOT pixel coordinates: ray.fx's ScreenSpaceQuadVS is `return Position;`
// and reconstructs the view ray from Position, so it consumes exactly these
// NDC inputs.
struct SasQuadVertex {
    float x, y, z;
    float nx, ny, nz;
    float u, v;
};

} // namespace

HRESULT SasDefaultDrawBufferPass(ID3DXEffect* effect, IDirect3DDevice9* device, int passIndex)
{
    if (device == nullptr) {
        return E_POINTER;
    }
    D3DVIEWPORT9 vp;
    memset(&vp, 0, sizeof(vp));
    device->GetViewport(&vp);
    if (effect == nullptr) {
        return S_OK;
    }
    MmeContext* walkCtx = g_context;
    ModelData* walkCarrier =
        (walkCtx != nullptr) ? walkCtx->sceneWalkCarrier : nullptr;
    if (walkCarrier != nullptr && walkCarrier->renderClass() == 2) {
        MmeEraseStagedClearColor(walkCtx);
    }
    Microsoft::WRL::ComPtr<IDirect3DVertexDeclaration9> savedDecl;
    Microsoft::WRL::ComPtr<IDirect3DVertexBuffer9> savedStreamVb;
    UINT savedStreamOffset = 0;
    UINT savedStreamStride = 0;
    Microsoft::WRL::ComPtr<IDirect3DIndexBuffer9> savedIndices;
    device->GetVertexDeclaration(&savedDecl);
    device->GetStreamSource(0, &savedStreamVb, &savedStreamOffset,
                            &savedStreamStride);
    device->GetIndices(&savedIndices);
    DWORD rsZEnable = 0;
    DWORD rsLighting = 0;
    DWORD rsStencil = 0;
    DWORD rsMultisample = 0;
    device->GetRenderState(D3DRS_ZENABLE, &rsZEnable);
    device->GetRenderState(D3DRS_LIGHTING, &rsLighting);
    device->GetRenderState(D3DRS_STENCILENABLE, &rsStencil);
    device->GetRenderState(D3DRS_MULTISAMPLEANTIALIAS, &rsMultisample);
    device->SetRenderState(D3DRS_ZENABLE, FALSE);
    device->SetRenderState(D3DRS_LIGHTING, 0);
    device->SetRenderState(D3DRS_STENCILENABLE, 0);
    device->SetRenderState(D3DRS_MULTISAMPLEANTIALIAS, FALSE);
    UINT passes = 0;
    HRESULT hr = effect->Begin(&passes, 0);
    if (FAILED(hr)) {
        static int logged = 0;
        if (logged++ < 3) {
            char line[0x220];
            sprintf_s(line, sizeof(line), "QuadPass: Begin FAILED hr=0x%08X\n",
                      static_cast<unsigned int>(hr));
            MmeLogWrite(line, 0);
        }
        return hr;
    }
    if (walkCarrier != nullptr) {
        MaterialBinding* passBinding = MmeSceneRecordBinding(walkCarrier);
        if (passBinding != nullptr) {
            MmeBindStandardParameters(walkCarrier, passBinding,
                                      walkCarrier->snapshot());
        }
    }
    const float w = static_cast<float>(vp.Width);
    const float h = static_cast<float>(vp.Height);
    const float xLeft = -1.0f - (1.0f / w) * 2.0f;
    const float yTop = (1.0f / h) * 2.0f + 1.0f;
    const float uLeft = -(1.0f / w);
    const float vTop = -(1.0f / h);
    SasQuadVertex quad[4] = {
        { 1.0f, -1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f },
        { xLeft, -1.0f, 0.0f, 0.0f, 0.0f, 0.0f, uLeft, 1.0f },
        { xLeft, yTop, 0.0f, 0.0f, 0.0f, 0.0f, uLeft, vTop },
        { 1.0f, yTop, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, vTop },
    };
    device->SetFVF(D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_TEX1);
    hr = effect->BeginPass(static_cast<UINT>(passIndex));
    if (FAILED(hr)) {
        static int logged = 0;
        if (logged++ < 3) {
            char line[0x220];
            sprintf_s(line, sizeof(line), "QuadPass: BeginPass(%d) FAILED hr=0x%08X\n",
                      passIndex, static_cast<unsigned int>(hr));
            MmeLogWrite(line, 0);
        }
        return hr;
    }
    hr = device->DrawPrimitiveUP(D3DPT_TRIANGLEFAN, 2, quad,
                                 sizeof(SasQuadVertex));
    if (FAILED(hr)) {
        static int logged = 0;
        if (logged++ < 3) {
            char line[0x220];
            sprintf_s(line, sizeof(line),
                      "QuadPass: DrawPrimitiveUP FAILED hr=0x%08X (vp=%ux%u)\n",
                      static_cast<unsigned int>(hr), vp.Width, vp.Height);
            MmeLogWrite(line, 0);
        }
        return hr;
    }
    hr = effect->EndPass();
    if (FAILED(hr)) {
        return hr;
    }
    hr = effect->End();
    if (FAILED(hr)) {
        return hr;
    }
    device->SetRenderState(D3DRS_ZENABLE, rsZEnable);
    device->SetRenderState(D3DRS_LIGHTING, rsLighting);
    device->SetRenderState(D3DRS_STENCILENABLE, rsStencil);
    device->SetRenderState(D3DRS_MULTISAMPLEANTIALIAS, rsMultisample);
    device->SetVertexDeclaration(savedDecl.Get());
    device->SetStreamSource(0, savedStreamVb.Get(), savedStreamOffset,
                            savedStreamStride);
    device->SetIndices(savedIndices.Get());
    return hr;
}

namespace {

long SasHostRunPass(void* /*ctx*/, SasEffect* sas, int kind, int passIndex)
{
    // The device comes from the live context (registration is one-time, the
    // device can be recreated across resets).
    MmeContext* ctx = g_context;
    IDirect3DDevice9* device = (ctx != nullptr) ? ctx->device : nullptr;
    if (device == nullptr) {
        return E_POINTER;
    }
    if (kind == 1) {
        ID3DXEffect* effect = (sas != nullptr) ? sas->effect : nullptr;
        HRESULT hr = SasDefaultDrawBufferPass(effect, device, passIndex);
        return SUCCEEDED(hr) ? 0 : hr;
    }
    // kind 0 (standard-geometry draw) = the original's host slot 0
    // [FUN_18005a740, the ModelData+0x08 embedded callback]. The walk reached
    // here after SetTechnique (SasRunPassCommands / SasApplyCommandImpl), so
    // the remaining sandwich is Begin / BeginPass(passIndex) / the RECORDED
    // DrawIndexedPrimitive / EndPass / End.
    // [fcn_18005a740 instruction-level, 2026-09-18 audit correction] the original
    // resolves the draw through the slot-0 SELF's record - the WALKED
    // CARRIER's persistent ModelData+0x138 snapshot for scene walks, the
    // staged per-draw record for object walks. The carrier snapshot is live:
    // fcn_180059ba0 updates it on every owning host draw BEFORE the
    // render-class 1/2 "not drawn as an object" early-return (fcn_18005d340
    // L94 precedes L118). The previous "scene carriers never record a draw"
    // note was a misread - without this fallback every Draw=Geometry (and
    // script-less Pass=) inside a scene/sceneorobject technique silently
    // dropped the carrier's geometry layer (lost layers in companion light/fog child fx in the ray family).
    // The "+0x160 < 0" invalid-DrawState guard is the snapshot's unset
    // subset marker (subset_index < 0).
    SasHostDrawRecord stagedRec;
    SasHostDrawRecord* rec = SasHostDrawRecordCurrent();
    ModelData* walkCarrier =
        (ctx != nullptr) ? ctx->sceneWalkCarrier : nullptr;
    if ((rec == nullptr || rec->device == nullptr) && walkCarrier != nullptr &&
        ctx != nullptr && ctx->device != nullptr) {
        const RenderSnapshot& cs = walkCarrier->snapshot();
        if (cs.subset_index >= 0 && cs.enabled != 0 && cs.primitive_count > 0) {
            stagedRec.device = ctx->device;
            stagedRec.primitiveType = cs.primitive_type;
            stagedRec.baseVertexIndex = cs.base_vertex_index;
            stagedRec.minVertexIndex = cs.min_vertex_index;
            stagedRec.vertexCount = cs.vertex_count;
            stagedRec.startIndex = cs.start_index;
            stagedRec.primitiveCount = cs.primitive_count;
            rec = &stagedRec;
        }
    }
    if (rec == nullptr || rec->device == nullptr) {
        return 0;
    }
    // [FUN_18005a740 0x18005a77f-0x18005a781] right after the pass-index
    // guard, the original checks the walk carrier's class
    // (`*(ModelData+0x364) == 2`, scene/postprocess) and erases the staged
    // per-target clear colors (sub_18005E5D0) - BEFORE the effect resolution
    // and Begin. Object-class walks (ctx->sceneWalkCarrier null) skip it.
    if (walkCarrier != nullptr && walkCarrier->renderClass() == 2) {
        MmeEraseStagedClearColor(ctx);                  // [sub_18005E5D0]
    }
    ID3DXEffect* effect = (sas != nullptr) ? sas->effect : nullptr;
    if (effect == nullptr) {
        // [FUN_18005a740 a2 == null branch] the bare recorded draw, no effect
        // sandwich (the FUN_18001b940 fallback `(**a7)(a7, 0, 0)` lands here;
        // its result is discarded by that caller).
        return rec->device->DrawIndexedPrimitive(
            static_cast<D3DPRIMITIVETYPE>(rec->primitiveType),
            rec->baseVertexIndex, rec->minVertexIndex, rec->vertexCount,
            rec->startIndex, rec->primitiveCount);
    }
    UINT passes = 0;
    HRESULT hr = effect->Begin(&passes, 0);
    if (FAILED(hr)) {
        return hr;
    }
    // [FUN_18005a740 0x18005a839-0x18005a840] the current-subset context
    // store (`ModelData+0xE0 = &ModelData+0x138`) + sub_18001B5B0(binding,
    // ModelData) BETWEEN Begin and BeginPass - the same pass parameter bind
    // the quad slot does (see SasDefaultDrawBufferPass). Only scene walks
    // carry a binding context here; object-class effects keep their per-draw
    // binding (MmeApplyModelRenderSnapshot), unchanged.
    if (walkCarrier != nullptr) {
        MaterialBinding* passBinding = MmeSceneRecordBinding(walkCarrier);
        if (passBinding != nullptr) {
            MmeBindStandardParameters(walkCarrier, passBinding,
                                      walkCarrier->snapshot());
        }
    }
    hr = effect->BeginPass(static_cast<UINT>(passIndex));
    if (FAILED(hr)) {
        // [FUN_18005a740 failure chain] the original skips EndPass/End after
        // a failed BeginPass/Begin - the propagated failure latches the
        // sas+0x39 run-failed flag in the walk, which stops every further
        // effect draw for this effect (the bare host draw takes over).
        return hr;
    }
    hr = rec->device->DrawIndexedPrimitive(
        static_cast<D3DPRIMITIVETYPE>(rec->primitiveType),
        rec->baseVertexIndex, rec->minVertexIndex, rec->vertexCount,
        rec->startIndex, rec->primitiveCount);
    if (FAILED(hr)) {
        return hr;   // no EndPass/End after a failed draw, like the original
    }
    hr = effect->EndPass();
    if (FAILED(hr)) {
        return hr;
    }
    return effect->End();
}

unsigned long SasHostGetClearColor(void* /*ctx*/)
{
    return static_cast<unsigned long>(GetClearColor());
}

float SasHostGetClearDepth(void* /*ctx*/)
{
    return 1.0f;
}

// One-time host-callback registration (thread-safe enough for MMD's single
// render thread; guarded by a simple flag).
void SasEnsureHostCallbacksInstalled()
{
    static bool installed = false;
    if (installed) {
        return;
    }
    SasHostCallbacks callbacks;
    callbacks.ctx = nullptr;
    callbacks.RunPass = &SasHostRunPass;
    callbacks.GetClearColor = &SasHostGetClearColor;
    callbacks.GetClearDepth = &SasHostGetClearDepth;
    SasSetHostCallbacks(callbacks);
    installed = true;
}

int MmeAbsInt(int value)
{
    // [big-C 72287] (uVar9 ^ (int)uVar9 >> 0x1f) - ((int)uVar9 >> 0x1f).
    return (value ^ (value >> 31)) - (value >> 31);
}

// ---------------------------------------------------------------------------
// FUN_18005a410 / FUN_18005a5c0 - the per-record scene-effect drivers
// ---------------------------------------------------------------------------

// [0x18005a449-0x18005a4e5] Resolve (current turn id, model, -1), not
// automatically the carrier's root effect merely because it owns a target.
static MaterialBinding* MmeSceneRecordBinding(ModelData* record)
{
    if (record == nullptr) {
        return nullptr;
    }
    MaterialBinding* binding = MmeFindMaterialBinding(0, record, -1, true);
    if (binding == nullptr && !MmeInOffscreenRenderTurn()) {
        binding = MmeResolveModelEffectBinding(record);
    }
    return binding;
}

// Forward newly appended runtime script diagnostics to the shared log
// history and log window.
static void MmeFlushSasLogDelta(SasEffect* sas, size_t logLengthBefore)
{
    if (sas != nullptr && sas->log.size() > logLengthBefore) {
        MmeLogWrite(sas->log.substr(logLengthBefore).c_str(), 0);
    }
}

void ApplyStateBlock(IDirect3DDevice9* device, IDirect3DStateBlock9* block)
{
    if (!block || !device)
        return;
    D3DVIEWPORT9 viewport{};
    device->GetViewport(&viewport);
    block->Apply();
    device->SetViewport(&viewport);
}

class SceneStateScope {
public:
    explicit SceneStateScope(MmeContext* ctx) : ctx_(ctx)
    {
        if (ctx_->postBindingContext)
            return;
        block_ = static_cast<IDirect3DStateBlock9*>(MmeAcquireBindingContext(ctx_));
        if (block_) {
            block_->Capture();
            ctx_->postBindingContext = block_;
        }
    }

    ~SceneStateScope()
    {
        if (block_) {
            ApplyStateBlock(ctx_->device, block_);
            ctx_->postBindingContext = nullptr;
        }
    }

    SceneStateScope(const SceneStateScope&) = delete;
    SceneStateScope& operator=(const SceneStateScope&) = delete;

private:
    MmeContext* ctx_;
    IDirect3DStateBlock9* block_ = nullptr;
};

enum class ScenePhase { BeforeScene, AfterScene, Full };

static void MmeRunSceneRecord(ModelData* record, ScenePhase phase)
{
    auto* ctx = g_context;
    if (!ctx || !ctx->device || !record)
        return;
    if (phase == ScenePhase::AfterScene && !record->runState())
        return;

    auto* device = ctx->device;
    auto* binding = MmeSceneRecordBinding(record);
    auto* sas = binding ? binding->sas : nullptr;
    const int techIndex = binding ? binding->sceneTechIndex : -1;
    if (!sas || sas->runFailed || techIndex < 0 || techIndex >= static_cast<int>(sas->techniques.size())) {
        if (phase == ScenePhase::AfterScene) {
            SasRestoreRunState(device, record->runState());
            record->endSceneRun();
        }
        return;
    }

    ApplyStateBlock(device, static_cast<IDirect3DStateBlock9*>(record->snapshot().binding_context));
    if (phase == ScenePhase::BeforeScene) {
        record->beginSceneRun(device);
    }
    if (phase != ScenePhase::AfterScene) {
        record->setDrawTypeIndex(record->snapshot().draw_type_index);
        MmeBindStandardParameters(record, binding, record->snapshot());
    }

    auto& tech = sas->techniques[techIndex];
    const size_t logBefore = sas->log.size();
    auto* previous = ctx->sceneWalkCarrier;
    ctx->sceneWalkCarrier = record;
    switch (phase) {
        case ScenePhase::BeforeScene:
            SasExecuteTechniqueStep(sas, &tech, device, record->runState());
            break;
        case ScenePhase::AfterScene:
            SasResumeTechnique(sas, &tech, device, record->runState());
            break;
        case ScenePhase::Full: {
            SasRunState state(device);
            SasResumeTechnique(sas, &tech, device, &state);
            break;
        }
    }
    ctx->sceneWalkCarrier = previous;
    MmeFlushSasLogDelta(sas, logBefore);
    if (phase == ScenePhase::AfterScene) {
        record->endSceneRun();
    }
}

} // namespace

void MmeResetObjectPlanState(ModelData* model)
{
    // [0x1800599a0] FUN_1800599a0.
    if (model == nullptr) {
        return;
    }
    model->setDrawTypeIndex(-1);                        // +0xe8 [L72221]
    RenderSnapshot& snap = model->snapshot();
    snap.subset_index = -1;                             // +0x160 [L72222]
    snap.draw_type = 1;                                 // +0x164 qword = 1 [L72223]
    snap.draw_type_index = 0;
    // +0xe0 (the original's snapshot-pointer slot) is implicit in the port.
    snap.binding_context = nullptr;                     // +0x158 [L72225]
    snap.base_texture = nullptr;                        // +0x170..0x180 [L72226-72228]
    snap.toon_texture = nullptr;                        // (borrowed references; no
    snap.sphere_texture = nullptr;                      //  releases, like the original)
    snap.sphere_mode = 0;                               // +0x188 dword [L72229]
    snap.toon_used = 0;                                 // +0x18c word [L72230]
    snap.effect_file_used = 0;
    snap.base_texture_present = 0;                      // +0x18e byte [L72231]
    // A viewport reset can interrupt a script before its scene resumes.
    model->endSceneRun();
}

void MmeRefreshObjectPlan(ModelData* model, int hostIndex)
{
    // [0x180059aa0] FUN_180059aa0.
    if (model == nullptr) {
        return;
    }
    model->passPlanScratch().passKey = hostIndex;       // +0xf0 [L72283]
    if (hostIndex < 0) {
        return;                                         // [L72284]
    }
    ModelData::PassPlanScratch& scratch = model->passPlanScratch();
    if (model->kind() == 1) {
        // [L72285-72299] PMD/PMX model: |ExpGetPmdOrder| + identity scratch.
        scratch.renderOrder = MmeAbsInt(ExpGetPmdOrder(hostIndex));   // +0xec [L72286-72287]
        // [L72288-72297] +0xf8/+0x10c/+0x120/+0x134 = 1.0f, rest 0 = identity.
        memset(&model->planMatrix(), 0, sizeof(D3DMATRIX));
        model->planMatrix().m[0][0] = 1.0f;
        model->planMatrix().m[1][1] = 1.0f;
        model->planMatrix().m[2][2] = 1.0f;
        model->planMatrix().m[3][3] = 1.0f;
        scratch.flag = ExpGetPmdDisp(hostIndex) ? 1 : 0;         // +0xf4 [L72298]
    } else {
        // [L72300-72335] accessory: |ExpGetAcsOrder| + ExpGetAcsWorldMat.
        scratch.renderOrder = MmeAbsInt(ExpGetAcsOrder(hostIndex));
        D3DMATRIX world = ExpGetAcsWorldMat(hostIndex);          // [L72303]
        memcpy(&model->planMatrix(), &world, sizeof(D3DMATRIX)); // +0xf8..+0x134
        scratch.flag = ExpGetAcsDisp(hostIndex) ? 1 : 0;         // [L72335]
    }
    // [L72338] memcpy(+0x190, +0xf8, 0x40).
    model->setPlanMatrixCopy(model->planMatrix());
}

// ---------------------------------------------------------------------------
// FUN_18002baa0 + FUN_18005fd30
// ---------------------------------------------------------------------------

void MmeSortPlanObjects(MmeContext* ctx,
                        const std::map<int, ModelData*>& orderMap)
{
    // Scene scripts follow the host's unique order map; target discovery
    // visits every assignment in (absolute order, object) order.
    EffectOwnerManager* manager = g_ownerManager;
    ctx->passPlanA.clear();
    ctx->passPlanB.clear();
    if (manager != nullptr) {
        manager->orderedPlan.clear();
        manager->turnOwners.clear();
    }

    // Hidden objects still participate in assignment discovery. Their display
    // flag gates the rendering queue, not resource registration.
    std::vector<ModelData*> carriers;
    for (size_t i = 0; i < ctx->models.size(); ++i) {
        ModelData* model = ctx->models[i];
        if (model == nullptr) {
            continue;
        }
        carriers.push_back(model);
    }
    std::sort(carriers.begin(), carriers.end(),
              [](const ModelData* a, const ModelData* b) {
                  const int oa = a->passPlanScratch().renderOrder;   // +0xec
                  const int ob = b->passPlanScratch().renderOrder;
                  if (oa != ob) {
                      return oa < ob;
                  }
                  return reinterpret_cast<uintptr_t>(a) <
                         reinterpret_cast<uintptr_t>(b);
              });
    for (ModelData* model : carriers)
        MmeBindDiscoveredEffect(model);

    for (const auto& entry : orderMap) {
        ModelData* model = entry.second;
        if (model->renderClass() == 1) {
            ctx->passPlanA.push_back(model);            // [kit L303-361]
        } else if (model->renderClass() == 2) {
            ctx->passPlanB.push_back(model);            // [kit L363-422]
        }
    }

    if (manager != nullptr) {
        struct PendingTurn {
            MmeRenderPassItem item;
            const PendingTurn* parent;
            bool visible;

            bool contains(ModelData* model, const MaterialBinding& binding,
                          const SasResource& resource) const
            {
                for (auto* turn = this; turn; turn = turn->parent) {
                    const auto& ancestor = turn->item;
                    if (ancestor.carrier == model && ancestor.assignment->owner == binding.owner &&
                        ancestor.offscreen->name == resource.name)
                        return true;
                }
                return false;
            }
        };
        std::deque<PendingTurn> pending;
        std::set<MaterialBinding*> assignments;
        auto collect = [&](ModelData* model, MaterialBinding* binding, bool visible,
                           const PendingTurn* parent) {
            if (!binding || !binding->sas || !assignments.insert(binding).second) return;
            SasRefreshViewport(binding->sas, ctx->device);
            MmeUpdateControlObjects(model, binding, parent ? parent->item.carrier : nullptr);
            for (auto& resource : binding->sas->resources) {
                if (resource.semanticId != 0x2E) continue;
                // A recursive assignment gets a fresh instance and ID on every turn.
                // Only cut the back edge, keeping sibling targets independent.
                if (parent && parent->contains(model, *binding, resource)) continue;
                unsigned int& id = binding->offscreenTurns[resource.name];
                if (!id) id = ++manager->nextTurnId;
                manager->turnOwners[id] = model;
                MmeRenderPassItem item(model, &resource, id);
                item.assignment = binding;
                pending.push_back({item, parent, visible});
                if (visible) manager->orderedPlan.push_back(item);
            }
        };
        auto visitScene = [&](const PendingTurn* turn) {
            for (ModelData* model : carriers) {
                const bool visible = model->passPlanScratch().flag != 0 &&
                                     (!turn || turn->visible);
                auto resolve = [&](int subset) -> MaterialBinding* {
                    if (turn) return MmeResolveTurnEffectBinding(turn->item.turnId,
                        *turn->item.offscreen, turn->item.carrier, model, subset);
                    if (subset < 0) return MmeResolveModelEffectBinding(model);
                    const auto assigned = model->subsetEffects().find(subset);
                    if (assigned == model->subsetEffects().end()) return nullptr;
                    return MmeResolveSubsetEffectBinding(model, subset, assigned->second);
                };
                collect(model, resolve(-1), visible, turn);
                if (model->renderClass() == 0) {
                    for (int subset = 0; subset < model->materialCount(); ++subset)
                        collect(model, resolve(subset), visible, turn);
                }
            }
        };
        visitScene(nullptr);
        for (size_t index = 0; index < pending.size(); ++index)
            visitScene(&pending[index]);

        for (auto it = manager->bindings.begin(); it != manager->bindings.end();) {
            if (it->first.turnId && !assignments.count(it->second)) {
                delete it->second;
                it = manager->bindings.erase(it);
            } else ++it;
        }
    }

    // [0x18005fd30] FUN_18005fd30(dst = ctx+0x148, src = manager+0x158).
    if (manager != nullptr) {
        ctx->renderPassList.assign(manager->orderedPlan.begin(),
                                   manager->orderedPlan.end());
    } else {
        ctx->renderPassList.clear();
    }
}

// ---------------------------------------------------------------------------
// MME_RebuildRenderPassPlan [0x18005b9e0]
// ---------------------------------------------------------------------------

void MmeRebuildRenderPassPlan()
{
    MmeContext* ctx = g_context;
    if (ctx == nullptr) {
        return;
    }

    // [L82-98] per-model scratch reset loop (FUN_1800599a0 + the inline
    // +0xec..+0x137 reset).
    for (size_t i = 0; i < ctx->models.size(); ++i) {
        MmeResetObjectPlanState(ctx->models[i]);
        ctx->models[i]->ResetPassPlanScratch();
    }

    // [L99-111] clear the pending plan containers; reset the binding-context
    // round-robin (ctx[0xe] = ctx+0x70 = 0).
    ctx->passPlanA.clear();
    ctx->passPlanB.clear();
    ctx->bindingContextIndex = 0;
    ctx->modelsByName.Clear();

    // [L123-138, 0x18005bb7d-0x18005bbbd] drop the ctx+0x18 cached target
    // set: the mask dword goes 0 first, then the 4 color refs (ctx+0x20..
    // +0x38) and the depth ref (ctx+0x40) are released, and ctx+0x168 (the
    // current binding object) is nulled. The cached set stays empty until
    // FUN_18005c510's repeat == N branch re-captures it.
    ctx->cachedTargetSet.reset();
    ctx->SetCurrentTurn(nullptr);

    int pmdNum = ExpGetPmdNum();                // [L153]
    int acsNum = ExpGetAcsNum();                // [L154]
    // [fcn_18005b9e0] the scratch |order| map is a UNIQUE-key tree: the
    // original's insert is a lower_bound walk (0x18005bce0) + insert only
    // when the key is absent (0x18005bcff: "jnb loc_18005BD34" skips the
    // insert on an equal key) + an UNCONDITIONAL value store (0x18005bd34:
    // mov [node+0x20], model) = std::map::operator[]. A duplicate |order|
    // therefore OVERWRITES the earlier entry: within a scan the later host
    // index wins, and the accessory scan overwrites same-|order| PMD entries.
    // (std::map::insert would keep the first; std::multimap would keep both
    // - neither matches the binary.)
    std::map<int, ModelData*> orderMap;        // [L140-152] scratch order map
    for (int i = 0; i < pmdNum; ++i) {
        unsigned long long id =
            reinterpret_cast<unsigned long long>(ExpGetPmdID(i));      // [L160]
        if (ctx->modelRegistry.find(id) != ctx->modelRegistry.end()) { // [L162 FUN_180061470]
            ModelData* model = MmeFindOrCreateModelEntry(id);          // [L164]
            if (model != nullptr) {
                MmeRefreshObjectPlan(model, i);                        // [L166 FUN_180059aa0]
                // Name registry includes hidden objects; duplicate order keeps first.
                ctx->modelsByName.Add(model->name(), model->passPlanScratch().renderOrder, model);
                if (ExpGetPmdDisp(i)) {                                // [L172]
                    int order = MmeAbsInt(ExpGetPmdOrder(i));          // [L174-175]
                    orderMap[order] = model;  // insert-or-OVERWRITE [L190-197, 0x18005bd34]
                }
            }
        }
    }

    // [L206-253] the accessory scan and GetAcsAttachedPmd attach resolution.
    for (int i = 0; i < acsNum; ++i) {
        unsigned long long id =
            reinterpret_cast<unsigned long long>(ExpGetAcsID(i));      // [L210]
        if (ctx->modelRegistry.find(id) != ctx->modelRegistry.end()) { // [L212]
            ModelData* model = MmeFindOrCreateModelEntry(id);          // [L214]
            if (model != nullptr) {
                MmeRefreshObjectPlan(model, i);                        // [L216]
                MmeResolveAccessoryAttach(model, id);    // GetAcsAttachedPmd
                ctx->modelsByName.Add(model->name(), model->passPlanScratch().renderOrder, model);
                if (ExpGetAcsDisp(i)) {                                // [L222]
                    int order = MmeAbsInt(ExpGetAcsOrder(i));          // [L224-225]
                    orderMap[order] = model;  // insert-or-OVERWRITE [L240-247, 0x18005be6e]
                }
            }
        }
    }

    // [L254-291] LoadedPMMFile -> EMM autoload (FUN_1800570D0 when the path
    // is not the "(invalid)" marker).
    const wchar_t* pmm = LoadedPMMFile();                              // [L254]
    if (pmm != nullptr) {
        std::string pmmAnsi = MmeWideToAnsi(pmm);                      // [L256 FUN_180063340]
        if (pmmAnsi != "(invalid)") {                                  // [L258-275 memcmp]
            MmeAutoLoadEmmForPmm(pmmAnsi.c_str());                     // [L281 FUN_1800570D0]
        }
    }

    // [L292-297] clear ctx+0x148 (the pass list).
    ctx->renderPassList.clear();

    SasEnsureHostCallbacksInstalled();

    // [L298-300] FUN_18002baa0 + FUN_18005fd30: build the sorted plan.
    MmeSortPlanObjects(ctx, orderMap);

    // [L449-484; 0x18005c38a] the viewport-change detection: GetViewport
    // (vtable+0x180) vs the cached ctx+0x170 viewport (the ctor zeroes it, so
    // the first rebuild always takes the changed branch); on change: destroy
    // the ctx+0x190 background-fixup map (per-node subtree destroy
    // sub_180003310 + COM Release + node free, then the ctx+0x198 sentinel /
    // ctx+0x1A0 size reset), store the viewport and set ctx+0x18A = 1. The
    // effect resource resizing is separate: FUN_18000B880 -> FUN_180014270,
    // handled while resolving assignments above, before building target turns.
    IDirect3DDevice9* device = ctx->device;
    if (device != nullptr) {
        D3DVIEWPORT9 viewport;
        memset(&viewport, 0, sizeof(viewport));
        device->GetViewport(&viewport);                                // slot 0x180 [L449]
        if (memcmp(&ctx->lastPlanViewport, &viewport, sizeof(viewport)) != 0) {
            // Every cached RHW quad was scaled against the old viewport -
            // release the complete map (one entry per source stream vertex
            // buffer).
            for (std::map<IDirect3DVertexBuffer9*, IDirect3DVertexBuffer9*>::iterator it =
                     ctx->backgroundFixedVbs.begin();
                 it != ctx->backgroundFixedVbs.end(); ++it) {
                if (it->second != nullptr) {
                    it->second->Release();
                }
            }
            ctx->backgroundFixedVbs.clear();
            ctx->lastPlanViewport = viewport;                          // [L478-483]
            ctx->backgroundQuadViewportDirty = 1;                      // [L484] ctx+0x18A = 1
        }
    }

    // [L486-492] the repeat tail [fcn_18005b9e0 L628-636]: empty pass list
    // (or effects disabled) -> ctx+0x14 = 1, no host call; otherwise
    // ctx+0x14 = N+1 and ExpSetRenderRepeatCount(N+1) where N =
    // |renderPassList| - ONE entry per queued 0x2E RESOURCE, names deduped
    // across carriers (the materialized wrappers; x86 sub_10053A20
    // 0x100541c6-0x100541d5: (end-begin)/4 + 1 over the id vector). The
    // porter's earlier "+postEffectCount" extra was a guess - the original
    // counts the ordered plan only.
    if (ctx->renderPassList.empty() || ctx->effectEnabled == 0) {
        ctx->lastRepeatCount = 1;
    } else {
        ctx->lastRepeatCount = static_cast<int>(ctx->renderPassList.size()) + 1;
        ExpSetRenderRepeatCount(ctx->lastRepeatCount);                 // [L491]
    }
    // (No plan-composition log here: FUN_18005b9e0 writes none - the binary
    // carries no "Plan:"/"passPlan" strings at all.)



    // [L493] FUN_18005c510 - final pass bookkeeping.
    MmeUpdatePassBookkeeping(ctx);

    // [L494-507] the scratch order map is destroyed with the scope.
}

// ---------------------------------------------------------------------------
// FUN_18005c510
// ---------------------------------------------------------------------------

void MmeUpdatePassBookkeeping(MmeContext* ctx)
{
    if (!ctx)
        return;
    for (auto* model : ctx->models)
        MmeResetObjectPlanState(model);
    ctx->pendingSnapshots.clear();
    ctx->clearColorMap.clear();
    ctx->clearDepthMap.clear();
    ctx->bindingReadyFlag = 0;
    ctx->lastDrawnModel = nullptr;
    ctx->postBindingContext = nullptr;
    ctx->errorReportedFlag = 0;
    ctx->backgroundDrawnFlag = 0;

    if (ctx->lastRepeatCount == static_cast<int>(ctx->renderPassList.size())) {
        ctx->cachedTargetSet.capture(ctx->device);
        ctx->persistentTargetSet.capture(ctx->device);
        ctx->mainTargetSet.reset();
        ctx->persistentClearUsed = 0;
        ctx->persistentLayerEligible = 1;
        ctx->snapshotCache.active.clear();
        ctx->allObjectsSpecialFlag = std::none_of(ctx->passPlanB.begin(), ctx->passPlanB.end(),
            [](const ModelData* model) {
                return model && model->scriptClass() != 1 && model->drawsGeometry();
            });
    }
    if (ctx->lastRepeatCount == 0) {
        ctx->postClearColor = GetClearColor();
        MmeStageClearColor(ctx, ctx->postClearColor);
        MmeStageClearDepth(ctx, 1.0f);
    }
}

static void MmeValidateStagedClear(MmeContext* ctx,
                                   IDirect3DSurface9* const* targets,
                                   IDirect3DSurface9* depth, bool* colorsValid,
                                   D3DCOLOR* color, bool* depthStaged,
                                   float* clearDepth)
{
    *colorsValid = true;
    *color = GetClearColor();                                   // [L75192]
    *depthStaged = true;
    *clearDepth = 1.0f;                                         // [L75193]
    for (int i = 0; i < 4; ++i) {
        IDirect3DSurface9* target = targets[i];
        if (target == nullptr) {
            if (i == 0) {
                *colorsValid = false;   // RT0 missing -> no staged clear
            }
            continue;                   // absent slots 1..3 are skipped
        }
        std::map<IDirect3DSurface9*, D3DCOLOR>::const_iterator it =
            ctx->clearColorMap.find(target);                    // [L75198 find]
        if (it == ctx->clearColorMap.end()) {
            *colorsValid = false;
            break;
        }
        if (i == 0) {
            *color = it->second;                                // [L75209]
        } else if (*color != it->second) {
            *colorsValid = false;                               // [L75213]
            break;
        }
    }
    if (depth != nullptr) {
        std::map<IDirect3DSurface9*, float>::const_iterator it =
            ctx->clearDepthMap.find(depth);                     // [L75224 find]
        if (it != ctx->clearDepthMap.end()) {
            *clearDepth = it->second;
        } else {
            *depthStaged = false;
        }
    } else {
        *depthStaged = false;                                   // [L75226]
    }
}

// ---------------------------------------------------------------------------
// [0x18005e4f0 / 0x18005e570 / 0x18005e5d0] MmeStageClearColor /
// MmeStageClearDepth / MmeEraseStagedClearColor now live in mme_context.cpp
// (declared in mme_context.h): the SAS Clear command's runtime registration
// (MmeStageSceneClearRuntime, sas_exec.cpp) and the pass-slot erase below
// share the exact original implementations with this file's record apply.
// FUN_18005c970's tail calls the two register helpers after the record
// rebind so the FUN_18005da50 / FUN_18005cac0 validation finds the record's
// staged annotation values at the next first draw.
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// [FUN_18005da50 L75237-75346 == FUN_18005cac0 failure block] the shared
// "DirectX Error: <desc> [%08X]\n" log line, the localized
// "Failed to process post effect:\n" prefix and the MessageBoxA(hWndParent,
// ..., "MikuMikuEffect", MB_ICONERROR). Repeated dialogs share the log's
// per-phase message set; every failure still reaches the log history.
// ---------------------------------------------------------------------------

static void MmeReportPostEffectFailure(unsigned long hr)
{
    const char* desc = MmeDxErrDescription(hr);
    char hex[16];
    sprintf_s(hex, sizeof(hex), "%08X", static_cast<unsigned int>(hr));
    std::string errorLine = "DirectX Error: ";
    errorLine += (desc != nullptr ? desc : "");
    errorLine += " [";
    errorLine += hex;
    errorLine += "]\n";
    MmeLogWrite(errorLine.c_str(), 0);                          // [L75294]
    std::string message;
    if (MmeIsEnglishUiMode()) {
        message = "Failed to process post effect:\n";           // 0x1800b5988
    } else {
        // Original Japanese prefix in Shift-JIS, including its trailing LF.
        // Explicit bytes preserve the MessageBoxA payload on every build host.
        message = "\x83\x7C\x83\x58\x83\x67\x83\x47\x83\x74\x83\x46"
                  "\x83\x4E\x83\x67\x8F\x88\x97\x9D\x92\x86\x82\xC9"
                  "\x83\x47\x83\x89\x81\x5B\x82\xAA\x94\xAD\x90\xB6"
                  "\x82\xB5\x82\xDC\x82\xB5\x82\xBD:\n";
    }
    message += errorLine;
    if (MmeLogShouldShowMessageBox(message.c_str())) {
        MessageBoxA(g_mainWindow, message.c_str(), "MikuMikuEffect",
                    MB_ICONERROR);                              // [L75346]
    }
}

// ---------------------------------------------------------------------------
// [0x180002100 / 0x180002440] sub_180002100 / sub_180002440: the cached
// per-slot offscreen snapshot surfaces. Created with CreateRenderTarget /
// CreateDepthStencilSurface (device slots 0x1c0 / 0x1c8 - NOT offscreen
// plain surfaces, they are re-bound as targets by the snapshot below;
// multisample sampled via GetDesc from the PERSISTENT set's surfaces
// [0x18000230c GetDesc(mgr+0x10) / 0x18000265c GetDesc(mgr+0x30)], not the
// saved mains - the persistent pool holds the surfaces the frame tail
// captured, so a freshly created snapshot inherits the main chain's
// multisample even while an offscreen target is bound). Requested size = the saved main-set viewport W/H at mgr+0x80+8/+0xC (the
// "mgr+0x88/0x8C" pair sub_180001880 refetches at its step 1 - written only
// by that GetViewport, no separate writer); format from each saved target's
// GetDesc. Cache key, selected by mgr+0x1FA (== ctx+0x43A): the A family
// (mgr+0x138 per-slot map, flag 0) is keyed by the EXACT (w, h, fmt) triple
// - a resized request misses and creates a fresh node; the B family
// (mgr+0x98 per-slot map, flag 1) is keyed by fmt and reuses the cached
// surface while GetDesc says it is big enough, releasing it when too small.
// Failure stores the HRESULT
// at mgr+0x1FC (ctx->snapshotError) and returns null.
//
// [0x180002237-0x180002253 / 0x180002590-0x1800025a8, B-branch only] the
// PERSISTENT fast path: after the family-B cache misses, the mgr+0x1F9 gate
// (persistentLayerEligible - set by FUN_18005c510's ==N WORD write, cleared
// by FUN_18005da50's staged-miss check) opens the manager's persistent
// target set (mgr+0x08..0x38, filled by the same c510 ==N branch with the
// CURRENT device targets of the frame's last turn boundary). sub_180002780
// validates the slot's persistent surface (mgr+0x10+8*slot / mgr+0x30)
// against the request: w <= desc.Width && h <= desc.Height &&
// (!fmt || fmt == desc.Format). On a hit the persistent surface is returned
// as the snapshot (it IS the current device target - the snapshot main
// renders directly on it, no StretchRect copy happens) and mgr+0x1F8 goes
// up (persistentClearUsed), arming FUN_18005e210's Clear(0,0,7). The
// family-A branch (flag 0) has no persistent lookup; the persistent hit is
// NOT entered into the mgr+0x1D8 active set (the cache reuse paths are).
// ---------------------------------------------------------------------------

static bool MmePersistentSurfaceValid(IDirect3DSurface9* surface,
                                      unsigned int width, unsigned int height,
                                      D3DFORMAT format)
{
    // [0x180002780] sub_180002780: null -> false; GetDesc then
    // w <= desc.Width && h <= desc.Height && (!fmt || fmt == desc.Format).
    if (surface == nullptr) {
        return false;
    }
    D3DSURFACE_DESC desc;
    memset(&desc, 0, sizeof(desc));
    if (FAILED(surface->GetDesc(&desc))) {
        // Defined failure handling; the original reads an uninitialized
        // description on failure. Do not reproduce that undefined input.
        return false;
    }
    return width <= desc.Width && height <= desc.Height &&
           (format == 0 || format == desc.Format);
}

static IDirect3DSurface9* MmeAcquireSnapshotSurface(
    MmeContext* ctx, IDirect3DDevice9* device, MmeSnapshotCache::Slot& slot,
    IDirect3DSurface9* persistent, IDirect3DSurface9* multisampleSource,
    D3DFORMAT format, bool familySpecial, bool depth)
{
    const D3DVIEWPORT9& vp = ctx->mainTargetSet.viewport;
    const MmeSnapshotCache::Key key = {vp.Width, vp.Height, format};
    if (IDirect3DSurface9* cached = slot.Find(key, familySpecial)) {
        ctx->snapshotCache.active.insert(cached);
        return cached;
    }
    // Only family B can borrow the persistent set. This is not a cache
    // acquisition: neither map ownership nor active membership changes.
    if (familySpecial && ctx->persistentLayerEligible != 0 &&
        MmePersistentSurfaceValid(persistent, vp.Width, vp.Height, format)) {
        ctx->persistentClearUsed = 1;
        return persistent;
    }

    D3DSURFACE_DESC sampleDesc = {};
    // Valid original host calls have a persistent multisample source.
    // Retain the existing null-source safety fallback for standalone calls.
    if (multisampleSource == nullptr) {
        multisampleSource = ctx->mainTargetSet.targets[0];
    }
    if (multisampleSource != nullptr) multisampleSource->GetDesc(&sampleDesc);

    IDirect3DSurface9* created = nullptr;
    const HRESULT hr = depth
        ? device->CreateDepthStencilSurface(
              vp.Width, vp.Height, format, sampleDesc.MultiSampleType,
              sampleDesc.MultiSampleQuality, FALSE, &created, nullptr)
        : device->CreateRenderTarget(
              vp.Width, vp.Height, format, sampleDesc.MultiSampleType,
              sampleDesc.MultiSampleQuality, FALSE, &created, nullptr);
    MmeSnapshotCache::Surface owner(created);
    // Both original creators test hr != 0, not merely FAILED(hr).
    if (hr != S_OK || created == nullptr) {
        ctx->snapshotError = static_cast<unsigned long>(
            hr != S_OK ? hr : E_FAIL);
        return nullptr;
    }
    slot.Store(key, familySpecial, std::move(owner));
    ctx->snapshotCache.active.insert(created);
    return created; // borrowed; the slot owns the creation reference
}

static IDirect3DSurface9* MmeGetSnapshotSurface(MmeContext* ctx,
                                              IDirect3DDevice9* device,
                                              int slot, D3DFORMAT format,
                                              bool familySpecial)
{
    return MmeAcquireSnapshotSurface(
        ctx, device, ctx->snapshotCache.colors[slot],
        ctx->persistentTargetSet.targets[slot],
        ctx->persistentTargetSet.targets[0], format, familySpecial, false);
}

static IDirect3DSurface9* MmeGetSnapshotDepth(MmeContext* ctx,
                                            IDirect3DDevice9* device,
                                            D3DFORMAT format, bool familySpecial)
{
    return MmeAcquireSnapshotSurface(
        ctx, device, ctx->snapshotCache.depth, ctx->persistentTargetSet.depth,
        ctx->persistentTargetSet.depth, format, familySpecial, true);
}

// ---------------------------------------------------------------------------
// [0x180001880] sub_180001880(mgr = ctx+0x240, clearColorsValid,
// depthStaged, clearColor, clearDepth) -> HRESULT: the turn-boundary
// main-RT snapshot. Choreography (verified against the binary):
//   1. drop the INACTIVE per-slot snapshot cache family (mgr+0x1FA ==
//      ctx+0x43A, c510's all-planB-special flag, selects the family);
//   2. refetch the manager's saved set (release + GetRenderTarget(0..3) +
//      GetDepthStencilSurface + GetViewport, mask 31) into mgr+0x50;
//   3. fetch a working set (v49/v50/v51, mask 31) and replace every slot
//      tracked by the manager with an offscreen snapshot surface
//      (sub_180002100 / sub_180002440 caches - which may answer from the
//      PERSISTENT set instead: a hit hands back the current device target
//      itself, and the `work.targets[i] != snapshot` guard below leaves the
//      working set untouched, so no copy or rebind happens for that slot);
//   4. on any create failure: rebind the saved set (sub_1800675E0), drop
//      the manager refs + both cache families (sub_180001660), return the
//      stored HRESULT;
//   5. color-clear decision: staged-valid -> clear; otherwise PRESERVE the
//      content by StretchRect(main RT -> snapshot, whole surface,
//      D3DTEXF_NONE) per slot, and only the FIRST FAILED copy turns the
//      color Clear on (0x180001cd4 probe loop - the copy IS the snapshot);
//   6. depth-clear decision: staged -> clear; mgr+0x1FA -> clear without a
//      probe; otherwise probe StretchRect(mainDepth -> snapshotDepth)
//      (D3D9 cannot stretch depth-stencil, so the probe fails - and the
//      depth Clear runs - exactly like the original);
//   7. rebind the snapshots as the device targets (SetRenderTarget per
//      mask bit, SetDepthStencilSurface, SetViewport) - the new turn
//      renders onto the snapshot copies while the saved mains keep the
//      previous content;
//   8. Clear(0, 0, (color?1:0)|(depth?6:0), staged color/z, 0) lands on
//      the just-bound snapshots; return S_OK.
// ---------------------------------------------------------------------------

HRESULT MmeSnapshotMainTargets(MmeContext* ctx, bool clearColorsValid,
                               bool depthStaged, D3DCOLOR clearColor,
                               float clearDepth)
{
    auto* device = ctx ? ctx->device : nullptr;
    if (!device)
        return E_POINTER;

    auto& mgr = ctx->mainTargetSet;
    const bool familySpecial = ctx->allObjectsSpecialFlag != 0;
    ctx->snapshotCache.DiscardInactiveFamily(familySpecial);
    mgr.capture(device);
    MmeTargetSet work(device);

    // Try every attachment. The caller gets the first failure, while the
    // cache keeps the last allocation error for the diagnostic dialog.
    HRESULT firstError = S_OK;
    auto acquire = [&](IDirect3DSurface9*& slot, IDirect3DSurface9* replacement) {
        if (replacement)
            MmeTargetSet::replace(slot, replacement);
        else if (firstError == S_OK)
            firstError = static_cast<HRESULT>(ctx->snapshotError);
    };
    for (int i = 0; i < 4; ++i) {
        if (!mgr.targets[i])
            continue;
        D3DSURFACE_DESC desc{};
        mgr.targets[i]->GetDesc(&desc);
        acquire(work.targets[i], MmeGetSnapshotSurface(ctx, device, i, desc.Format, familySpecial));
    }
    if (mgr.depth) {
        D3DSURFACE_DESC desc{};
        mgr.depth->GetDesc(&desc);
        acquire(work.depth, MmeGetSnapshotDepth(ctx, device, desc.Format, familySpecial));
    }
    if (firstError != S_OK) {
        mgr.restore(device);
        ctx->ReleaseMainSnapshotCache();
        return firstError;
    }

    RECT copyRect;
    memset(&copyRect, 0, sizeof(copyRect));
    copyRect.right = static_cast<LONG>(mgr.viewport.Width);
    copyRect.bottom = static_cast<LONG>(mgr.viewport.Height);
    const RECT* copyDstRect = familySpecial ? &copyRect : nullptr;
    bool clearColorNow = clearColorsValid;                      // a2
    if (!clearColorNow) {
        for (int i = 0; i < 4; ++i) {
            if (work.targets[i] == nullptr) {
                continue;
            }
            if (FAILED(device->StretchRect(mgr.targets[i], nullptr,
                                           work.targets[i], copyDstRect,
                                           D3DTEXF_NONE))) {
                clearColorNow = true;
                break;
            }
        }
    }

    // [step 6, 0x180001d17-d64] the depth-Clear decision.
    bool clearDepthNow = false;
    if (work.depth != nullptr) {
        clearDepthNow = depthStaged;                            // a3
        if (!clearDepthNow) {
            if (familySpecial) {
                clearDepthNow = true;                           // [0x180001d31]
            } else if (mgr.depth != nullptr &&
                       FAILED(device->StretchRect(mgr.depth, nullptr,
                                                  work.depth, nullptr,
                                                  D3DTEXF_NONE))) {
                clearDepthNow = true;
            }
        }
    }

    // [step 7, 0x180001d64-dc6] rebind the snapshots as the device targets.
    work.restore(device);
    DWORD clearFlags = (clearColorNow ? D3DCLEAR_TARGET : 0u) |
                       (clearDepthNow ? (D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL)
                                      : 0u);
    if (clearFlags != 0) {
        device->Clear(0, nullptr, clearFlags, clearColor, clearDepth, 0);
    }

    return S_OK;
}

// ---------------------------------------------------------------------------
// [0x18005cac0] sub_18005cac0(record, device): the bound record's
// turn-boundary post-effect executor (FUN_18005da50's record branch, i.e.
// the first draw of a repeat whose currentBindingObject is set - turn > 0).
// Gate `!*record || !record+0x3c` (the c970-computed snapshot gate);
// EndScene -> save the current target set (mask 31) -> staged validation
// (clearColorMap / clearDepthMap) -> sub_180001880 snapshot -> on failure
// record+0x3c WORD = 0x100 (gate 0 + failure latch) + the error box ->
// BeginScene.
// ---------------------------------------------------------------------------

void MmeRunPostEffectRecord(MmeContext* ctx, ModelData* record,
                            int /*techIndex*/, IDirect3DDevice9* device)
{
    // The wrapper's inner record comes from the CURRENT turn's queue item
    // (ctx->currentBindingOffscreen); the legacy techIndex parameter stays
    // in the declaration (pass_planner.h is outside this change's file set)
    // and carries nothing.
    SasResource* offscreen =
        (ctx != nullptr) ? ctx->currentBindingOffscreen : nullptr;
    if (record == nullptr || device == nullptr) {
        return;                       // `if (!*a1) return`
    }
    // [gate, 0x18005cad1] `if (!*a1 || !record+0x3c) return;` - the wrapper's
    // inner offscreen record (the queue item's 0x2E resource - carried since
    // the 2026-09 re-audit, wrapper+0) AND the gate byte that apply
    // recomputes (wrapper+0x3C, kept on the resource). No run-state
    // condition: the original never consults +0x358 here (inside the DA50
    // walk the record's state was just re-created by the planB step walk
    // anyway, but a completed-not-suspended walk still runs this executor
    // while its gate holds).
    if (offscreen == nullptr || offscreen->passSnapshotGate == 0) {
        return;
    }
    device->EndScene();                                        // slot 0x150
    MmeTargetSet current;
    current.capture(device);                     // [FUN_180067500]
    bool colorsValid = false;
    bool depthStaged = false;
    D3DCOLOR color = 0;
    float clearDepth = 1.0f;
    MmeValidateStagedClear(ctx, current.targets, current.depth, &colorsValid,
                           &color, &depthStaged, &clearDepth);
    HRESULT hr = MmeSnapshotMainTargets(ctx, colorsValid, depthStaged, color,
                                        clearDepth);
    ctx->lastPostEffectHr = static_cast<unsigned long>(hr);    // the HR flow
    if (FAILED(hr)) {
        // [gate kill] record+0x3c WORD = 0x100: gate byte 0 (disable),
        // failure byte 1 (latched for the wrapper's lifetime - the port
        // keeps it on the 0x2E resource, so a sibling target's gate of the
        // same carrier survives).
        offscreen->passSnapshotGate = 0;
        offscreen->passSnapshotFailed = 1;
        MmeReportPostEffectFailure(hr);
    }
    device->BeginScene();                                      // slot 0x148
    current.reset();
}

static void BeginOffscreenTurn(MmeContext* ctx)
{
    auto* device = ctx->device;
    auto* offscreen = ctx->currentBindingOffscreen;
    if (!device || !ctx->currentBindingObject || !offscreen)
        return;

    DWORD multisample = FALSE;
    device->GetRenderState(D3DRS_MULTISAMPLEANTIALIAS, &multisample);
    offscreen->passSnapshotGate = multisample && offscreen->antiAlias && !offscreen->passSnapshotFailed;

    device->SetRenderTarget(0, offscreen->surface);
    device->SetDepthStencilSurface(offscreen->offscreenDepth);
    D3DVIEWPORT9 viewport{};
    device->GetViewport(&viewport);
    viewport.X = 0;
    viewport.Y = 0;
    D3DSURFACE_DESC desc{};
    if (offscreen->surface && SUCCEEDED(offscreen->surface->GetDesc(&desc))) {
        viewport.Width = desc.Width;
        viewport.Height = desc.Height;
    }
    device->SetViewport(&viewport);

    DWORD flags = D3DCLEAR_STENCIL;
    if (offscreen->hasClearColor)
        flags |= D3DCLEAR_TARGET;
    if (offscreen->hasClearDepth)
        flags |= D3DCLEAR_ZBUFFER;
    device->Clear(0, nullptr, flags, offscreen->clearColorArgb, offscreen->clearDepth, 0);

    if (offscreen->hasClearColor)
        MmeStageClearColor(ctx, offscreen->clearColorArgb);
    if (offscreen->hasClearDepth)
        MmeStageClearDepth(ctx, offscreen->clearDepth);
}

// ---------------------------------------------------------------------------
// FUN_18005d5c0 - the queued background-record replay. Port of the decompiled
// body: for every 0x220 record, Apply() its captured state block, re-assert
// the current viewport, and re-issue the recorded draw. Records with
// enabled == 0 replay DrawPrimitive; the rest DrawIndexedPrimitive. A
// fullscreen XYZRHW triangle-pair record (primitive_count == 2, type ==
// TRIANGLELIST) additionally goes through the background-quad fixup when the
// viewport changed since the record was queued: the source vertex buffer is
// re-scaled into a cached copy (map keyed by the stream vertex buffer, the
// original ctx+0x190 map) and bound via SetStreamSource before the draw.
// ---------------------------------------------------------------------------

// The FUN_18005d5c0 background-quad fixup (the GetFVF(RHW) -> GetStreamSource
// -> copy/rescale -> SetStreamSource block, big-C 74955-75040).
static void MmeFixupBackgroundQuad(MmeContext* ctx, IDirect3DDevice9* device,
                                   const RenderSnapshot& rec, const D3DVIEWPORT9& vp)
{
    DWORD fvf = 0;
    if (FAILED(device->GetFVF(&fvf)) || (fvf & 0x4) == 0) {   // D3DFVF_XYZRHW only
        return;
    }
    IDirect3DVertexBuffer9* stream = nullptr;
    UINT offset = 0;
    UINT stride = 0;
    if (FAILED(device->GetStreamSource(0, &stream, &offset, &stride))) {
        return;
    }
    if (stream == nullptr) {
        return;
    }
    D3DVERTEXBUFFER_DESC desc;
    memset(&desc, 0, sizeof(desc));
    if (FAILED(stream->GetDesc(&desc)) || desc.Size == 0) {
        stream->Release();                                    // borrowed
        return;
    }

    IDirect3DVertexBuffer9* fixed = nullptr;
    std::map<IDirect3DVertexBuffer9*, IDirect3DVertexBuffer9*>::iterator it =
        ctx->backgroundFixedVbs.find(stream);
    if (it != ctx->backgroundFixedVbs.end() && it->second != nullptr) {
        fixed = it->second;
        fixed->AddRef();                     // [0x18005d753] the bind borrow; the
                                             // map keeps the owning reference
    }

    // [0x18005d762] ctx+0x18A gates the cached copy: a cached buffer is
    // rebuilt instead of bound while the planner's viewport-change flag is
    // set, and the flag drops after the first fixup attempt (0x18005d9a7),
    // whether the rebuild succeeded or not.
    if (fixed == nullptr || ctx->backgroundQuadViewportDirty != 0) {
        ctx->backgroundQuadViewportDirty = 0;
        void* src = nullptr;
        if (SUCCEEDED(stream->Lock(0, 0, &src, D3DLOCK_READONLY)) && src != nullptr) {
            IDirect3DVertexBuffer9* rebuilt = nullptr;
            if (SUCCEEDED(device->CreateVertexBuffer(desc.Size, 0, desc.FVF,
                                                     D3DPOOL_DEFAULT, &rebuilt,
                                                     nullptr)) &&
                rebuilt != nullptr) {
                void* dst = nullptr;
                if (SUCCEEDED(rebuilt->Lock(0, 0, &dst, 0)) && dst != nullptr) {
                    const float cachedX = static_cast<float>(ctx->lastPlanViewport.X);
                    const float cachedY = static_cast<float>(ctx->lastPlanViewport.Y);
                    const float cachedW = static_cast<float>(ctx->lastPlanViewport.Width);
                    const float cachedH = static_cast<float>(ctx->lastPlanViewport.Height);
                    const unsigned int vertexCount = rec.primitive_count * 3;
                    const unsigned int vertexBytes = 16;    // x, y, z, rhw
                    const unsigned int copyBytes = vertexCount * vertexBytes;
                    if (copyBytes <= desc.Size) {
                        memcpy(dst, src, copyBytes);
                        unsigned char* d = static_cast<unsigned char*>(dst);
                        for (unsigned int v = 0; v < vertexCount; ++v) {
                            float* xy = reinterpret_cast<float*>(d + v * stride);
                            float x = xy[0] - cachedX;
                            float y = xy[1] - cachedY;
                            if (x >= 0.0f) {
                                x = (static_cast<float>(vp.Width) * x) / cachedW;
                            }
                            if (y >= 0.0f) {
                                y = (static_cast<float>(vp.Height) * y) / cachedH;
                            }
                            xy[0] = x;
                            xy[1] = y;
                        }
                    }
                    rebuilt->Unlock();
                }
                if (fixed != nullptr) {
                    // The displaced entry: one Release drops the lookup
                    // borrow above, the other the map's owning reference.
                    fixed->Release();
                    fixed->Release();
                    ctx->backgroundFixedVbs.erase(it);
                }
                ctx->backgroundFixedVbs[stream] = rebuilt;    // owning reference
                fixed = rebuilt;
                fixed->AddRef();                              // borrow for the bind below
            } else if (fixed != nullptr) {
                // [0x18005d7aa-0x18005d7b9] the create path drops the cached
                // borrow before creating; when the create fails there is no
                // bind (the record draws with the source stream) and the map
                // keeps the old entry.
                fixed->Release();
                fixed = nullptr;
            }
            stream->Unlock();
        }
    }

    if (fixed != nullptr) {
        device->SetStreamSource(0, fixed, offset, stride);
        fixed->Release();                                     // the borrowed reference
    }
    stream->Release();                                        // the GetStreamSource reference
}

static void MmeReplayBackgroundRecords(MmeContext* ctx)
{
    if (ctx == nullptr || ctx->device == nullptr) {
        return;
    }
    IDirect3DDevice9* device = ctx->device;
    D3DVIEWPORT9 vp;
    memset(&vp, 0, sizeof(vp));
    device->GetViewport(&vp);

    for (size_t i = 0; i < ctx->pendingSnapshots.size(); ++i) {
        const RenderSnapshot& rec = ctx->pendingSnapshots[i];
        IDirect3DStateBlock9* block =
            static_cast<IDirect3DStateBlock9*>(rec.binding_context);
        if (block != nullptr) {
            block->Apply();                                   // slot 0x28
        }
        device->SetViewport(&vp);                             // slot 0x178
        if (rec.enabled == 0) {
            if (rec.draw_type == 2 && rec.primitive_type == 4 &&
                vp.X == 0 && vp.Y == 0 &&
                (ctx->lastPlanViewport.X != 0 || ctx->lastPlanViewport.Y != 0 ||
                 vp.Width != ctx->lastPlanViewport.Width ||
                 vp.Height != ctx->lastPlanViewport.Height)) {
                MmeFixupBackgroundQuad(ctx, device, rec, vp);
            }
            device->DrawPrimitive(static_cast<D3DPRIMITIVETYPE>(rec.primitive_type),
                                  rec.start_index, rec.primitive_count);
        } else {
            device->DrawIndexedPrimitive(
                static_cast<D3DPRIMITIVETYPE>(rec.primitive_type),
                rec.base_vertex_index, rec.min_vertex_index, rec.vertex_count,
                rec.start_index, rec.primitive_count);
        }
    }
}

void MmePassBookkeeping(MmeContext* ctx)
{
    if (!ctx)
        return;

    auto* device = ctx->device;
    const int repeat = ctx->lastRepeatCount;
    const int count = static_cast<int>(ctx->renderPassList.size());
    const bool hasPasses = ctx->effectEnabled && count > 0;

    // The host counts down. Finish the previous target before selecting the next one.
    if (hasPasses && repeat >= 0 && repeat < count) {
        MmeRunPostEffect(ctx);
        auto* completed = ctx->renderPassList[repeat].offscreen;
        if (completed && completed->texture)
            completed->texture->GenerateMipSubLevels();
        if (repeat == 0)
            ctx->cachedTargetSet.restore(device);
    }

    ctx->SetCurrentTurn(nullptr);
    MmeUpdatePassBookkeeping(ctx);
    if (!hasPasses)
        return;

    if (device)
        device->EndScene();
    if (repeat > 0 && repeat <= count) {
        ctx->SetCurrentTurn(&ctx->renderPassList[repeat - 1]);
        BeginOffscreenTurn(ctx);
    }
    if (device)
        device->BeginScene();
}

static void MmeRefreshMainSaveFromLive(MmeContext* ctx)
{
    auto* device = ctx->device;
    auto& saved = ctx->mainTargetSet;
    if (!device || !saved.mask)
        return;

    MmeTargetSet live(device);
    const RECT area{0, 0, static_cast<LONG>(saved.viewport.Width),
                    static_cast<LONG>(saved.viewport.Height)};
    const RECT* source = ctx->allObjectsSpecialFlag ? &area : nullptr;
    for (int slot = 0; slot < 4; ++slot) {
        if (live.targets[slot] && saved.targets[slot])
            device->StretchRect(live.targets[slot], source, saved.targets[slot], nullptr, D3DTEXF_NONE);
    }
    if (!ctx->allObjectsSpecialFlag && live.depth && saved.depth)
        device->StretchRect(live.depth, nullptr, saved.depth, nullptr, D3DTEXF_NONE);

    saved.restore(device);
    saved.reset();
}

static void ClearMainTargets(MmeContext* ctx)
{
    ctx->postClearColor = GetClearColor();
    const auto color = ctx->clearColorMap.find(ctx->cachedTargetSet.targets[0]);
    const auto depth = ctx->clearDepthMap.find(ctx->cachedTargetSet.depth);
    MmeTargetSet current(ctx->device);
    ctx->cachedTargetSet.restore(ctx->device);
    ctx->device->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL,
                       color == ctx->clearColorMap.end() ? ctx->postClearColor : color->second,
                       depth == ctx->clearDepthMap.end() ? 1.0f : depth->second, 0);
    current.restore(ctx->device);
}

void MmeRunPostEffect(MmeContext* ctx)
{
    if (!ctx || ctx->backgroundDrawnFlag)
        return;

    SceneStateScope scene(ctx);
    if (!ctx->errorReportedFlag)
        MmeReportDrawError(ctx);
    ctx->backgroundDrawnFlag = 1;

    auto* device = ctx->device;
    const bool main = !ctx->currentBindingObject;
    const bool resolve = main ? ctx->snapshotSuccessFlag != 0
                              : ctx->currentBindingOffscreen && ctx->currentBindingOffscreen->passSnapshotGate;
    if (device && resolve) {
        device->EndScene();
        MmeRefreshMainSaveFromLive(ctx);
        if (main && ctx->persistentClearUsed)
            ClearMainTargets(ctx);
        device->BeginScene();
    }

    for (auto* record : ctx->passPlanB)
        MmeRunSceneRecord(record, ScenePhase::AfterScene);
}

static void SnapshotSceneTargets(MmeContext* ctx, unsigned redirected)
{
    auto* device = ctx->device;
    device->EndScene();
    MmeTargetSet current(device, redirected);
    bool colorsValid = false;
    bool depthStaged = false;
    D3DCOLOR stagedColor = 0;
    float stagedDepth = 1.0f;
    MmeValidateStagedClear(ctx, current.targets, current.depth,
                           &colorsValid, &stagedColor, &depthStaged, &stagedDepth);
    if (!ctx->clearColorMap.count(ctx->cachedTargetSet.targets[0]) ||
        !ctx->clearDepthMap.count(ctx->cachedTargetSet.depth))
        ctx->persistentLayerEligible = 0;

    const HRESULT hr = MmeSnapshotMainTargets(ctx, colorsValid, depthStaged, stagedColor, stagedDepth);
    ctx->lastPostEffectHr = static_cast<unsigned long>(hr);
    if (SUCCEEDED(hr)) {
        ctx->snapshotSuccessFlag = 1;
    } else {
        ctx->postEffectRanFlag = 1;
        MmeReportPostEffectFailure(ctx->lastPostEffectHr);
    }
    device->BeginScene();
}

void MmeReportDrawError(MmeContext* ctx)
{
    if (!ctx || ctx->errorReportedFlag)
        return;
    ctx->errorReportedFlag = 1;
    SceneStateScope scene(ctx);
    auto* device = ctx->device;
    DWORD multisample = FALSE;
    if (device)
        device->GetRenderState(D3DRS_MULTISAMPLEANTIALIAS, &multisample);

    // ScriptExternal opens the scene effects in reverse order and resumes them in order.
    unsigned redirected = 0;
    for (auto it = ctx->passPlanB.rbegin(); it != ctx->passPlanB.rend(); ++it) {
        auto* record = *it;
        MmeRunSceneRecord(record, ScenePhase::BeforeScene);
        if (record && record->runState())
            redirected |= record->runState()->redirectedMask;
    }

    if (ctx->currentBindingObject) {
        MmeRunPostEffectRecord(ctx, ctx->currentBindingObject, 0, device);
    } else {
        ctx->snapshotSuccessFlag = 0;
        if (device && multisample && redirected && !ctx->postEffectRanFlag)
            SnapshotSceneTargets(ctx, redirected);
        if (device && !ctx->snapshotSuccessFlag)
            device->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL,
                          GetClearColor(), 1.0f, 0);
    }

    for (auto* record : ctx->passPlanA)
        MmeRunSceneRecord(record, ScenePhase::Full);
    if (!ctx->currentBindingObject)
        MmeReplayBackgroundRecords(ctx);
}

// ---------------------------------------------------------------------------
// FUN_180055690 / FUN_180055780
// ---------------------------------------------------------------------------

void* MmeAcquireBindingContext(MmeContext* ctx)
{
    // [0x180055690] FUN_180055690: round-robin over the pooled state blocks;
    // past the end, CreateStateBlock(D3DSBT_ALL) via device slot 0x1d8
    // [L69596] and push_back into the ctx+0x78 vector.
    if (ctx == nullptr || ctx->bindingContextDevice == nullptr) {
        return nullptr;
    }
    size_t index = static_cast<size_t>(ctx->bindingContextIndex);
    if (index >= ctx->bindingContextPool.size()) {
        IDirect3DStateBlock9* block = nullptr;
        // D3DSBT_ALL = 1 [L69596 CreateStateBlock(device, 1, &out)].
        if (FAILED(ctx->bindingContextDevice->CreateStateBlock(D3DSBT_ALL, &block)) ||
            block == nullptr) {
            return nullptr;
        }
        ctx->bindingContextPool.push_back(block);
    }
    void* result = ctx->bindingContextPool[index];
    ctx->bindingContextIndex += 1;                                     // [L69619]
    return result;
}

} // namespace mme
