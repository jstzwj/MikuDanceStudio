#include "pass_planner.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <set>

#include "MMDExport.h"
#include "mmhack_api.h"
#include "effect_engine.h"
#include "emm_manager.h"
#include "material_bind.h"
#include "mme_context.h"
#include "mme_globals.h"
#include "mme_log.h"
#include "mme_dlg.h"
#include "model_data.h"
#include "sas_exec.h"
#include "sas_interpreter.h"

namespace mme {
namespace {

using SceneOrder = std::map<int, ModelData*>;

void RegisterHostObject(MmeContext& ctx, SceneOrder& visible, unsigned long long id, int index)
{
    auto* model = ctx.findModel(id);
    if (!model)
        return;
    model->updatePlan(index);
    const auto& plan = model->plan();
    ctx.modelsByName.Add(model->name(), plan.renderOrder, model);
    if (plan.visible)
        visible[plan.renderOrder] = model;
}

// A target can occur on several independent branches. Only an edge back to
// the same carrier, effect and target on this branch would recurse forever.
struct PendingTurn {
    MmeRenderPassItem item;
    const PendingTurn* parent;
    bool visible;
    bool parentResized;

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

    bool assignmentsChanged() const { return assignmentsChanged_; }

    std::vector<MmeRenderPassItem> build(const std::vector<ModelData*>& carriers,
                                         EmmSceneMapping* mapping)
    {
        visit(carriers, nullptr);
        // Resolve the main effects in draw order before looking up their targets.
        if (mapping)
            mapping->applyOwnerSections();
        // Appending to the deque keeps parent addresses stable. The host
        // consumes the resulting breadth-first list in reverse order.
        for (size_t i = 0; i < pending_.size(); ++i)
            visit(carriers, &pending_[i]);

        manager_.pruneTurns(assignments_);
        return std::move(visible_);
    }

private:
    void visit(const std::vector<ModelData*>& carriers, const PendingTurn* parent)
    {
        if (parent && parent->parentResized)
            manager_.invalidateTurn(parent->item.turnId);
        const auto viewport = parent ? parent->item.offscreen->targetSize() : EffectViewport::current(device_);
        for (auto* model : carriers) {
            collect(model, -1, parent, viewport);
            if (model->renderClass() == kSasOrderStandard) {
                for (int subset = 0; subset < model->materialCount(); ++subset)
                    collect(model, subset, parent, viewport);
            }
        }
    }

    void collect(ModelData* model, int subset, const PendingTurn* parent, EffectViewport viewport)
    {
        auto* binding = ResolveAssignment(model, subset, parent);
        if (!binding || !assignments_.insert(binding).second || !binding->sas)
            return;

        const auto refresh = SasRefreshViewport(binding->sas, device_, viewport);
        if (FAILED(refresh)) {
            const std::string path = binding->effectPath;
            const std::string error = SasGetLog(binding->sas);
            assignments_.erase(binding);
            if (auto* pending = manager_.suspend(*binding))
                assignments_.insert(pending);
            assignmentsChanged_ = true;
            MmeLogEffectError(path, error);
            return;
        }
        MmeBindFrameParameters(model, binding, parent ? parent->item.carrier : nullptr);
        const bool visible = model->plan().visible && (!parent || parent->visible);
        const bool resized = refresh == S_OK || (parent && parent->parentResized);
        if (resized)
            assignmentsChanged_ = true;
        for (auto& target : binding->sas->resources) {
            if (target.semanticId != kSasOffScreenRenderTarget ||
                (parent && parent->contains(model, *binding, target)))
                continue;

            const unsigned id = manager_.turnId(*binding, target.name);
            MmeRenderPassItem item(model, &target, id);
            item.assignment = binding;
            pending_.push_back({item, parent, visible, resized});
            if (visible)
                visible_.push_back(item);
        }
    }

    EffectOwnerManager& manager_;
    IDirect3DDevice9* device_;
    std::deque<PendingTurn> pending_;
    std::set<MaterialBinding*> assignments_;
    bool assignmentsChanged_ = false;
    std::vector<MmeRenderPassItem> visible_;
};

void UpdateViewport(MmeContext& ctx)
{
    D3DVIEWPORT9 viewport{};
    if (!ctx.device() || FAILED(ctx.device()->GetViewport(&viewport)))
        return;
    if (std::memcmp(&ctx.lastPlanViewport, &viewport, sizeof(viewport)) != 0) {
        ctx.backgroundFixedVbs.clear();
        ctx.lastPlanViewport = viewport;
        ctx.refreshBackground = true;
    }
}

} // namespace

void MmeBuildRenderPlan(MmeContext* ctx, const SceneOrder& visible, EmmSceneMapping* mapping)
{
    ctx->preprocess.clear();
    ctx->postprocess.clear();
    ctx->SetCurrentTurn(nullptr);
    ctx->renderPassList.clear();
    const bool remapped = ctx->effects.releasePreviousMainEffects();

    const bool reloaded = ctx->effects.reloadFiles(false);

    // Hidden carriers still participate in assignment and dependency discovery.
    std::vector<ModelData*> carriers;
    carriers.reserve(ctx->models().size());
    for (const auto& model : ctx->models())
        carriers.push_back(model.get());
    std::sort(carriers.begin(), carriers.end(), [](const ModelData* a, const ModelData* b) {
        int lhs = a->plan().renderOrder;
        int rhs = b->plan().renderOrder;
        return lhs != rhs ? lhs < rhs : std::less<const ModelData*>{}(a, b);
    });
    OffscreenPlanner planner(ctx->effects, ctx->device());
    ctx->renderPassList = planner.build(carriers, mapping);

    if (remapped || reloaded || planner.assignmentsChanged())
        MmeEngineRetireUnusedEffects();
    if (reloaded || planner.assignmentsChanged())
        MmeDlgRefreshAssignments(true);

    // Resolving an effect can change its script order on the first frame.
    for (const auto& entry : visible) {
        auto* model = entry.second;
        if (model->renderClass() == kSasOrderPreprocess)
            ctx->preprocess.push_back(model);
        else if (model->renderClass() == kSasOrderPostprocess)
            ctx->postprocess.push_back(model);
    }
}

void MmeRebuildRenderPassPlan()
{
    if (!g_context)
        return;
    auto& ctx = *g_context;
    for (const auto& model : ctx.models())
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

    const wchar_t* file = LoadedPMMFile();
    auto mapping = file ? MmeAutoLoadEmmForPmm(file) : nullptr;
    SasEnsureHostCallbacksInstalled();
    MmeBuildRenderPlan(&ctx, visible, mapping.get());
    if (mapping)
        MmeDlgSceneMappingLoaded();
    UpdateViewport(ctx);

    ctx.lastRepeatCount = 1;
    if (ctx.effectEnabled && !ctx.renderPassList.empty()) {
        ctx.lastRepeatCount += static_cast<int>(ctx.renderPassList.size());
        ExpSetRenderRepeatCount(ctx.lastRepeatCount);
    }
    MmeResetRenderPass(&ctx);
}

} // namespace mme
