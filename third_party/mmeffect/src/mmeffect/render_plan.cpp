#include "pass_planner.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <set>

#include "MMDExport.h"
#include "mmhack_api.h"
#include "emm_manager.h"
#include "material_bind.h"
#include "mme_context.h"
#include "mme_globals.h"
#include "mme_util.h"
#include "model_data.h"
#include "sas_exec.h"
#include "sas_interpreter.h"

namespace mme {
namespace {

using SceneOrder = std::map<int, ModelData*>;

void RegisterHostObject(MmeContext& ctx, SceneOrder& visible, unsigned long long id, int index)
{
    auto found = ctx.modelRegistry.find(id);
    if (found == ctx.modelRegistry.end() || !found->second)
        return;

    auto& model = *found->second;
    ObjectPlanState plan;
    plan.hostIndex = index;
    if (model.kind() == 1) {
        plan.renderOrder = std::abs(ExpGetPmdOrder(index));
        plan.visible = ExpGetPmdDisp(index) != 0;
    } else {
        plan.renderOrder = std::abs(ExpGetAcsOrder(index));
        plan.world = ExpGetAcsWorldMat(index);
        plan.visible = ExpGetAcsDisp(index) != 0;
    }
    model.setPlan(plan);
    if (model.kind() != 1)
        MmeResolveAccessoryAttach(&model, id);

    ctx.modelsByName.Add(model.name(), plan.renderOrder, &model);
    if (plan.visible)
        visible[plan.renderOrder] = &model;
}

// A target can occur on several independent branches. Only an edge back to
// the same carrier, effect and target on this branch would recurse forever.
struct PendingTurn {
    MmeRenderPassItem item;
    const PendingTurn* parent;
    bool visible;

    bool contains(ModelData* model, const MaterialBinding& binding, const SasResource& target) const
    {
        for (auto* turn = this; turn; turn = turn->parent) {
            const auto& ancestor = turn->item;
            if (ancestor.carrier == model && ancestor.assignment->owner == binding.owner &&
                ancestor.offscreen->name == target.name)
                return true;
        }
        return false;
    }
};

MaterialBinding* ResolveAssignment(ModelData* model, int subset, const PendingTurn* turn)
{
    if (turn) {
        const auto& item = turn->item;
        return MmeResolveTurnEffectBinding(item.turnId, *item.offscreen, item.carrier, model, subset);
    }
    if (subset < 0)
        return MmeResolveModelEffectBinding(model);
    const auto& effects = model->subsetEffects();
    auto assigned = effects.find(subset);
    return assigned == effects.end() ? nullptr
        : MmeResolveSubsetEffectBinding(model, subset, assigned->second);
}

class OffscreenPlanner {
public:
    OffscreenPlanner(EffectOwnerManager& manager, IDirect3DDevice9* device)
        : manager_(manager), device_(device) {}

    std::vector<MmeRenderPassItem> build(const std::vector<ModelData*>& carriers)
    {
        manager_.turnOwners.clear();
        visit(carriers, nullptr);
        // Appending to the deque keeps parent addresses stable. The host
        // consumes the resulting breadth-first list in reverse order.
        for (size_t i = 0; i < pending_.size(); ++i)
            visit(carriers, &pending_[i]);

        for (auto it = manager_.bindings.begin(); it != manager_.bindings.end();) {
            if (it->first.turnId && !assignments_.count(it->second)) {
                delete it->second;
                it = manager_.bindings.erase(it);
            } else {
                ++it;
            }
        }
        return std::move(visible_);
    }

private:
    void visit(const std::vector<ModelData*>& carriers, const PendingTurn* parent)
    {
        for (auto* model : carriers) {
            collect(model, -1, parent);
            if (model->renderClass() == 0) {
                for (int subset = 0; subset < model->materialCount(); ++subset)
                    collect(model, subset, parent);
            }
        }
    }

    void collect(ModelData* model, int subset, const PendingTurn* parent)
    {
        auto* binding = ResolveAssignment(model, subset, parent);
        if (!binding || !binding->sas || !assignments_.insert(binding).second)
            return;

        SasRefreshViewport(binding->sas, device_);
        MmeUpdateControlObjects(model, binding, parent ? parent->item.carrier : nullptr);
        const bool visible = model->plan().visible && (!parent || parent->visible);
        for (auto& target : binding->sas->resources) {
            if (target.semanticId != kSasOffScreenRenderTarget ||
                (parent && parent->contains(model, *binding, target)))
                continue;

            auto& id = binding->offscreenTurns[target.name];
            if (!id)
                id = ++manager_.nextTurnId;
            manager_.turnOwners[id] = model;
            MmeRenderPassItem item(model, &target, id);
            item.assignment = binding;
            pending_.push_back({item, parent, visible});
            if (visible)
                visible_.push_back(item);
        }
    }

    EffectOwnerManager& manager_;
    IDirect3DDevice9* device_;
    std::deque<PendingTurn> pending_;
    std::set<MaterialBinding*> assignments_;
    std::vector<MmeRenderPassItem> visible_;
};

void UpdateViewport(MmeContext& ctx)
{
    D3DVIEWPORT9 viewport{};
    if (!ctx.device || FAILED(ctx.device->GetViewport(&viewport)))
        return;
    if (std::memcmp(&ctx.lastPlanViewport, &viewport, sizeof(viewport)) != 0) {
        ctx.backgroundFixedVbs.clear();
        ctx.lastPlanViewport = viewport;
        ctx.refreshBackground = true;
    }
}

} // namespace

void MmeBuildRenderPlan(MmeContext* ctx, const SceneOrder& visible)
{
    ctx->preprocess.clear();
    ctx->postprocess.clear();
    ctx->renderPassList.clear();

    // Hidden carriers still participate in assignment and dependency discovery.
    std::vector<ModelData*> carriers;
    carriers.reserve(ctx->models.size());
    for (auto* model : ctx->models)
        if (model) carriers.push_back(model);
    std::sort(carriers.begin(), carriers.end(), [](const ModelData* a, const ModelData* b) {
        int lhs = a->plan().renderOrder;
        int rhs = b->plan().renderOrder;
        return lhs != rhs ? lhs < rhs : std::less<const ModelData*>{}(a, b);
    });
    for (auto* model : carriers)
        MmeBindDiscoveredEffect(model);
    if (g_ownerManager) {
        ctx->renderPassList = OffscreenPlanner(*g_ownerManager, ctx->device).build(carriers);
    }

    // Resolving an effect can change its script order on the first frame.
    for (const auto& entry : visible) {
        auto* model = entry.second;
        if (model->renderClass() == 1)
            ctx->preprocess.push_back(model);
        else if (model->renderClass() == 2)
            ctx->postprocess.push_back(model);
    }
}

void MmeRebuildRenderPassPlan()
{
    if (!g_context)
        return;
    auto& ctx = *g_context;
    for (auto* model : ctx.models)
        model->resetFrame();
    ctx.stateBlocks.beginFrame();
    ctx.modelsByName.Clear();
    ctx.cachedTargetSet.reset();
    ctx.SetCurrentTurn(nullptr);

    SceneOrder visible;
    const int models = ExpGetPmdNum();
    const int accessories = ExpGetAcsNum();
    for (int i = 0; i < models; ++i)
        RegisterHostObject(ctx, visible, reinterpret_cast<unsigned long long>(ExpGetPmdID(i)), i);
    for (int i = 0; i < accessories; ++i)
        RegisterHostObject(ctx, visible, reinterpret_cast<unsigned long long>(ExpGetAcsID(i)), i);

    if (const wchar_t* file = LoadedPMMFile()) {
        auto path = MmeWideToAnsi(file);
        if (path != "(invalid)")
            MmeAutoLoadEmmForPmm(path.c_str());
    }
    SasEnsureHostCallbacksInstalled();
    MmeBuildRenderPlan(&ctx, visible);
    UpdateViewport(ctx);

    ctx.lastRepeatCount = 1;
    if (ctx.effectEnabled && !ctx.renderPassList.empty()) {
        ctx.lastRepeatCount += static_cast<int>(ctx.renderPassList.size());
        ExpSetRenderRepeatCount(ctx.lastRepeatCount);
    }
    MmeResetRenderPass(&ctx);
}

} // namespace mme
