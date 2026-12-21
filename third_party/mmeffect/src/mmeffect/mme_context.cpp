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
    : device_(device), stateBlocks(device), snapshotCache(device), effects(*this)
{
}

MmeContext::~MmeContext() = default;

void MmeContext::SetCurrentTurn(const MmeRenderPassItem* item)
{
    if (item && !item->offscreen)
        item = nullptr;
    currentBindingObject = item ? item->carrier : nullptr;
    currentBindingOffscreen = item ? item->offscreen : nullptr;
    currentBindingTurnId = item ? item->turnId : 0;
}

void MmeContext::ReleaseDeviceResources()
{
    SetCurrentTurn(nullptr);
    cachedTargetSet.reset();
    ReleaseMainSnapshotCache();
    pendingSnapshots.clear();
    sceneState = nullptr;
    for (auto& model : models_) {
        model->snapshot().binding_context = nullptr;
        model->endSceneRun();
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

ModelData* MmeContext::findModel(unsigned long long id) const
{
    const auto it = modelRegistry_.find(id);
    return it == modelRegistry_.end() ? nullptr : it->second;
}

ModelData* MmeContext::lookupDrawModel(unsigned long long id)
{
    // The draw callback reserves a null slot on a miss. Enumeration does not.
    return modelRegistry_[id];
}

ModelData* MmeContext::addModel(unsigned long long id, const char* filename, int kind,
                                unsigned materialCount, IUnknown* reserved)
{
    auto& slot = modelRegistry_[id];
    if (!slot) {
        auto model = std::make_unique<ModelData>(device(), id, filename, kind,
                                                 materialCount, reserved);
        slot = models_.emplace_back(std::move(model)).get();
    }
    return slot;
}

void MmeContext::removeModel(unsigned long long id)
{
    const auto slot = modelRegistry_.find(id);
    if (slot == modelRegistry_.end())
        return;
    auto* model = slot->second;
    if (!model) {
        modelRegistry_.erase(slot);
        return;
    }

    effects.forget(model);
    const auto remove = [model](auto& list) {
        list.erase(std::remove(list.begin(), list.end(), model), list.end());
    };
    remove(preprocess);
    remove(postprocess);
    renderPassList.erase(std::remove_if(renderPassList.begin(), renderPassList.end(),
        [model](const auto& turn) { return turn.carrier == model; }), renderPassList.end());
    if (currentBindingObject == model)
        SetCurrentTurn(nullptr);
    if (lastDrawnModel == model)
        lastDrawnModel = nullptr;
    if (activeDraw.model == model)
        activeDraw = {};
    modelsByName.Remove(model);
    modelRegistry_.erase(slot);

    // The dialog rebuilds its rows from the remaining models during notification.
    const auto it = std::find_if(models_.begin(), models_.end(),
        [model](const auto& item) { return item.get() == model; });
    auto retired = std::move(*it);
    models_.erase(it);
    MmeDlgForgetModel(retired.get());
    MmeEngineRetireUnusedEffects();
}

void MmeRegisterModelData(unsigned long long objectId, const char* filename, int kind,
                          unsigned int materialCount, IUnknown* reservedObject)
{
    if (!g_context || g_context->findModel(objectId))
        return;
    auto* model = g_context->addModel(objectId, filename, kind, materialCount, reservedObject);
    model->setEffectFile(MmeFindEffectFileForModel(model));
}

void MmeUnregisterModelData(unsigned long long objectId)
{
    if (g_context)
        g_context->removeModel(objectId);
}

template<class Visitor>
static void VisitColorTargets(MmeContext* ctx, Visitor visit)
{
    if (!ctx || !ctx->device())
        return;
    for (UINT i = 0; i < 4; ++i) {
        Microsoft::WRL::ComPtr<IDirect3DSurface9> target;
        if (SUCCEEDED(ctx->device()->GetRenderTarget(i, &target)) && target)
            visit(target.Get());
    }
}

void MmeStageClearColor(MmeContext* ctx, D3DCOLOR color)
{
    VisitColorTargets(ctx, [ctx, color](auto* target) { ctx->clearColorMap[target] = color; });
}

void MmeStageClearDepth(MmeContext* ctx, float clearDepth)
{
    if (!ctx || !ctx->device())
        return;
    Microsoft::WRL::ComPtr<IDirect3DSurface9> depth;
    if (SUCCEEDED(ctx->device()->GetDepthStencilSurface(&depth)) && depth)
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
    if (carrier == nullptr || carrier->renderClass() != kSasOrderPostprocess) {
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
