#include "mme_context.h"

#include <algorithm>

#include "material_bind.h"
#include "emm_manager.h"
#include "mme_dlg.h"
#include "effect_engine.h"
#include "model_data.h"
#include "mme_globals.h"

namespace mme {

IDirect3DSurface9* MmeSnapshotCache::Slot::Find(const Key& key, bool allowLarger)
{
    if (!allowLarger) {
        auto found = exactSize.find(key);
        return found != exactSize.end() ? found->second.get() : nullptr;
    }
    auto found = atLeastSize.find(key.format);
    if (found == atLeastSize.end() || !found->second) return nullptr;
    D3DSURFACE_DESC desc = {};
    if (SUCCEEDED(found->second->GetDesc(&desc)) &&
        key.width <= desc.Width && key.height <= desc.Height) {
        return found->second.get();
    }
    // The original retains the format node with a null COM pointer before
    // trying the persistent surface or allocating its larger replacement.
    found->second.reset();
    return nullptr;
}

void MmeSnapshotCache::Slot::Store(const Key& key, bool allowLarger, Surface surface)
{
    if (allowLarger) atLeastSize[key.format] = std::move(surface);
    else exactSize[key] = std::move(surface);
}

void MmeSnapshotCache::Slot::Prune(const std::set<IDirect3DSurface9*>& active,
                                 bool allowLarger)
{
    auto prune = [&active](auto& entries) {
        for (auto it = entries.begin(); it != entries.end();) {
            if (active.count(it->second.get()) == 0) it = entries.erase(it);
            else ++it;
        }
    };
    if (allowLarger) prune(atLeastSize);
    else prune(exactSize);
}

void MmeSnapshotCache::DiscardInactiveFamily(bool allowLarger)
{
    for (auto& slot : colors) {
        if (allowLarger) slot.exactSize.clear();
        else slot.atLeastSize.clear();
    }
    if (allowLarger) depth.exactSize.clear();
    else depth.atLeastSize.clear();
}

void MmeSnapshotCache::ReleaseSurfaces()
{
    for (auto& slot : colors) {
        slot.atLeastSize.clear();
        slot.exactSize.clear();
    }
    depth.atLeastSize.clear();
    depth.exactSize.clear();
    // sub_180001660 does not clear the non-owning active identities. Their
    // lifetime is controlled by the repeat==plan-size boundary instead.
}

void MmeSnapshotCache::Prune()
{
    for (bool allowLarger : {true, false}) {
        for (auto& slot : colors) slot.Prune(active, allowLarger);
        depth.Prune(active, allowLarger);
    }
}

EffectOwnerManager::~EffectOwnerManager()
{
    for (auto& entry : bindings)
        delete entry.second;
}

void EffectOwnerManager::UnregisterObject(ModelData* model)
{
    for (auto it = turnOwners.begin(); it != turnOwners.end();) {
        if (it->second == model)
            it = turnOwners.erase(it);
        else
            ++it;
    }
}

IDirect3DStateBlock9* StateBlockPool::capture()
{
    if (!device_)
        return nullptr;
    if (next_ == blocks_.size()) {
        Microsoft::WRL::ComPtr<IDirect3DStateBlock9> block;
        if (FAILED(device_->CreateStateBlock(D3DSBT_ALL, &block)) || !block)
            return nullptr;
        blocks_.push_back(std::move(block));
    }
    auto* block = blocks_[next_++].Get();
    block->Capture();
    return block;
}

void StateBlockPool::clear()
{
    next_ = 0;
    blocks_.clear();
}

MmeContext::MmeContext(IDirect3DDevice9* device)
    : device(device), stateBlocks(device), snapshotCache(device)
{
    if (device)
        device->AddRef();
}

void MmeContext::SetCurrentTurn(const MmeRenderPassItem* item)
{
    currentBindingObject = item ? item->carrier : nullptr;
    currentBindingOffscreen = item ? item->offscreen : nullptr;
    currentBindingTurnId = item ? item->turnId : 0;
    offscreenDefaultEffect = currentBindingOffscreen && !currentBindingOffscreen->defaultEffectMap.empty()
        ? &currentBindingOffscreen->defaultEffectMap : nullptr;
}

MmeContext::~MmeContext()
{
    for (auto* model : models)
        delete model;
    if (device)
        device->Release();
}

void MmeContext::ReleaseDeviceResources()
{
    SetCurrentTurn(nullptr);
    cachedTargetSet.reset();
    ReleaseMainSnapshotCache();
    pendingSnapshots.clear();
    sceneState = nullptr;
    for (auto* model : models) {
        if (model) {
            model->snapshot().binding_context = nullptr;
            model->endSceneRun();
        }
    }
    stateBlocks.clear();
    backgroundFixedVbs.clear();
    refreshBackground = true;
    clearColorMap.clear();
    clearDepthMap.clear();
}

void MmeContext::FinishSnapshotFrame(bool editMode)
{
    persistentTargetSet.reset();
    mainTargetSet.reset();
    if (editMode)
        snapshotCache.Prune();
}

void MmeContext::ReleaseMainSnapshotCache()
{
    persistentTargetSet.reset();
    mainTargetSet.reset();
    snapshotCache.ReleaseSurfaces();
}

MmeContext* MmeGetContext()
{
    return g_context;
}

ModelData* MmeFindOrCreateModelEntry(unsigned long long id)
{
    return g_context ? g_context->modelRegistry[id] : nullptr;
}

void MmeRegisterModelData(unsigned long long objectId, const char* filename, int kind,
                          unsigned int materialCount, IUnknown* reservedObject)
{
    auto* ctx = g_context;
    if (!ctx)
        return;
    auto model = std::make_unique<ModelData>(ctx->device, objectId, filename, kind,
                                             materialCount, reservedObject);
    auto& entry = ctx->modelRegistry[objectId];
    ctx->models.push_back(model.get());
    entry = model.release();
    entry->setEffectFile(MmeFindEffectFileForModel(entry));
}

void MmeUnregisterModelData(unsigned long long objectId)
{
    auto* ctx = g_context;
    if (!ctx)
        return;
    auto it = ctx->modelRegistry.find(objectId);
    if (it == ctx->modelRegistry.end())
        return;

    auto* model = it->second;
    if (!model) {
        ctx->modelRegistry.erase(it);
        return;
    }
    if (g_ownerManager) {
        for (const auto& entry : g_ownerManager->bindings) {
            MaterialBinding* binding = entry.second;
            if (!binding)
                continue;
            for (auto& saved : binding->pendingOverrides)
                saved.second.eraseObject(objectId);
            if (binding->sas)
                for (auto& resource : binding->sas->resources)
                    resource.eraseObject(objectId);
        }
    }

    // A scene reload can remove a carrier between BeginScene and EndScene.
    if (model->runState())
        model->runState()->restore(ctx->device);

    auto removeModel = [model](std::vector<ModelData*>& list) {
        list.erase(std::remove(list.begin(), list.end(), model), list.end());
    };
    removeModel(ctx->preprocess);
    removeModel(ctx->postprocess);
    auto& turns = ctx->renderPassList;
    turns.erase(std::remove_if(turns.begin(), turns.end(),
        [model](const MmeRenderPassItem& turn) { return turn.carrier == model; }), turns.end());
    if (ctx->currentBindingObject == model)
        ctx->SetCurrentTurn(nullptr);
    if (ctx->lastDrawnModel == model)
        ctx->lastDrawnModel = nullptr;
    if (g_ownerManager)
        g_ownerManager->UnregisterObject(model);
    ctx->modelsByName.Remove(model);
    ctx->modelRegistry.erase(it);
    removeModel(ctx->models);

    MmeDropMaterialBindings(model);
    MmeDlgForgetModel(model);
    MmeEngineRetireUnusedEffects();
    delete model;
}

template<class Visitor>
static void VisitColorTargets(MmeContext* ctx, Visitor visit)
{
    if (!ctx || !ctx->device)
        return;
    for (UINT i = 0; i < 4; ++i) {
        Microsoft::WRL::ComPtr<IDirect3DSurface9> target;
        if (SUCCEEDED(ctx->device->GetRenderTarget(i, &target)) && target)
            visit(target.Get());
    }
}

void MmeStageClearColor(MmeContext* ctx, D3DCOLOR color)
{
    VisitColorTargets(ctx, [ctx, color](auto* target) { ctx->clearColorMap[target] = color; });
}

void MmeStageClearDepth(MmeContext* ctx, float clearDepth)
{
    if (!ctx || !ctx->device)
        return;
    Microsoft::WRL::ComPtr<IDirect3DSurface9> depth;
    if (SUCCEEDED(ctx->device->GetDepthStencilSurface(&depth)) && depth)
        ctx->clearDepthMap[depth.Get()] = clearDepth;
}

void MmeEraseStagedClearColor(MmeContext* ctx)
{
    VisitColorTargets(ctx, [ctx](auto* target) { ctx->clearColorMap.erase(target); });
}

void MmeStageSceneClearRuntime(unsigned long flags, unsigned long color,
                               float depth)
{
    MmeContext* ctx = g_context;
    ModelData* carrier = ctx ? ctx->activeDraw.model : nullptr;
    if (carrier == nullptr || carrier->renderClass() != 2) {
        return;
    }
    if ((flags & D3DCLEAR_TARGET) != 0) {
        MmeStageClearColor(ctx, static_cast<D3DCOLOR>(color));
    }
    if ((flags & D3DCLEAR_ZBUFFER) != 0) {
        MmeStageClearDepth(ctx, depth);
    }
}

} // namespace mme
