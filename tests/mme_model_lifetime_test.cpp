#include "emm_manager.h"
#include "material_bind.h"
#include "mme_context.h"
#include "mme_globals.h"
#include "model_data.h"

#include <cstdio>
#include <memory>
#include <stdexcept>

namespace {
using namespace mme;

void Check(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

struct Reference final : IUnknown {
    ULONG count = 1;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void**) override { return E_NOINTERFACE; }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++count; }
    ULONG STDMETHODCALLTYPE Release() override { return --count; }
};

struct Scene {
    MmeContext context{nullptr};
    Scene() { g_context = &context; }
    ~Scene() { g_context = nullptr; }
};

void Registration() {
    Reference reserved;
    {
        Scene scene;
        auto& ctx = scene.context;
        constexpr unsigned long long id = 0x100000001ull;
        Check(!ctx.lookupDrawModel(id) && ctx.models().empty(), "an unresolved draw has no model");
        ctx.removeModel(id);
        Check(!ctx.lookupDrawModel(id), "a second miss can be filled by registration");
        MmeRegisterModelData(id, "lamp.x", 0, 2, &reserved);
        auto* lamp = ctx.findModel(id);
        auto* other = ctx.addModel(1, "lamp.x", 0, 1);
        Check(lamp && lamp != other && ctx.lookupDrawModel(id) == lamp && reserved.count == 2,
              "the full object ID selects a stable model and owns the reserved reference");
        Check(ctx.models().front().get() == lamp && ctx.models().back().get() == other,
              "registration order is independent of ID order");
        const auto* transparency = lamp->findNameIndex("Tr");
        Check(lamp->materialNames(true).size() == 2 && lamp->materialNames(false)[0].empty() &&
                  transparency && *transparency == static_cast<int>(AccessoryItem::Transparency) &&
                  !lamp->findNameIndex("tr"), "accessory material and control names");
        ctx.modelsByName.Add("lamp.x", 1, lamp);
        ctx.modelsByName.Add("lamp.x", 2, other);
        ctx.lastDrawnModel = lamp;
        ctx.preprocess.push_back(lamp);
        ctx.postprocess.push_back(other);
        ctx.activeDraw.model = lamp;
        lamp->setShown(false);
        MmeUnregisterModelData(id);
        MmeUnregisterModelData(id);
        Check(!ctx.findModel(id) && ctx.models().size() == 1 && reserved.count == 1 &&
                  ctx.modelsByName.First("lamp.x") == other && !ctx.lastDrawnModel &&
                  !ctx.activeDraw.model && ctx.preprocess.empty() && ctx.postprocess.front() == other,
              "removing one namesake detaches only its references");
        auto* fresh = ctx.addModel(id, "new.x", 0, 1, &reserved);
        Check(fresh->shown() && !fresh->shownRecorded() && fresh->name() == "new.x",
              "a reused ID starts with new metadata");
    }
    Check(reserved.count == 1, "device teardown releases the remaining model reference");
}

SasResource& Target(SasEffect& effect, const char* name) {
    auto& resource = effect.resources.emplace_back();
    resource.name = name;
    resource.semanticId = kSasOffScreenRenderTarget;
    return resource;
}

void AssignmentLifetime() {
    SasEffect initial, repaired, nested, independent, renamed;
    auto& original = Target(initial, "LightMap");
    auto& restored = Target(repaired, "LightMap");
    auto& child = Target(nested, "Color");
    auto& sibling = Target(independent, "LightMap");
    Scene scene;
    auto& ctx = scene.context;
    auto& effects = ctx.effects;
    auto* owner = ctx.addModel(1, "stage.x", 0, 1);
    auto* leaf = ctx.addModel(2, "lamp.x", 0, 2);
    auto bind = [&](unsigned turn, ModelData* model, SasEffect* sas, const char* file) {
        auto binding = std::make_unique<MaterialBinding>();
        binding->effectPath = file;
        binding->sas = sas;
        return effects.replace({turn, model, -1}, std::move(binding));
    };
    auto schedule = [&](ModelData* model, MaterialBinding* binding, SasResource& target) {
        const unsigned id = effects.turnId(*binding, target.name);
        ctx.renderPassList.emplace_back(model, &target, id);
        ctx.renderPassList.back().assignment = binding;
        return id;
    };

    auto* first = bind(0, owner, &initial, "stage.fx");
    auto* separate = bind(0, leaf, &independent, "other.fx");
    const auto parent = schedule(owner, first, original);
    const auto unrelated = schedule(leaf, separate, sibling);
    auto* inner = bind(parent, leaf, &nested, "nested.fx");
    const auto branch = schedule(leaf, inner, child);
    bind(branch, leaf, nullptr, "grandchild.fx");
    original.effectOverrides[{2, 1}] = "lamp.fx";
    sibling.shownOverrides[{1, -1}] = false;
    sibling.shownOverrides[{2, 0}] = false;
    separate->pendingOverrides["Missing"].effectOverrides[{1, 0}] = "hidden.fx";
    ctx.SetCurrentTurn(&ctx.renderPassList.front());
    ctx.activeDraw = {owner, first, nullptr};
    owner->setRenderClass(kSasOrderPostprocess);
    owner->beginSceneRun(nullptr);
    owner->runState()->suspended = true;
    auto* pending = bind(0, owner, nullptr, "stage.fx");
    Check(!ctx.currentBindingOffscreen && !ctx.currentBindingObject && !ctx.activeDraw.binding &&
              !owner->runState() && owner->renderClass() == kSasOrderPostprocess &&
              ctx.renderPassList.front().assignment == pending && !ctx.renderPassList.front().offscreen,
          "a missing effect detaches the previous script and resource before reloading");
    ctx.SetCurrentTurn(&ctx.renderPassList.front());
    Check(!ctx.currentBindingObject && !ctx.currentBindingTurnId,
          "a turn without its target cannot activate a stale carrier");
    auto* current = bind(0, owner, &repaired, "stage.fx");
    Check(ctx.renderPassList.front().assignment == current &&
              ctx.renderPassList.front().offscreen == &restored &&
              effects.turnId(*current, restored.name) == parent &&
              restored.effectOverrides.at({2, 1}) == "lamp.fx",
          "a repaired effect reuses its turn, rows and position with new resources");

    owner->setShown(false);
    auto applied = MmeCaptureAssignments();
    MmeForgetAssignments(*applied, owner->objectId());
    ctx.SetCurrentTurn(&ctx.renderPassList.back());
    ctx.activeDraw = {leaf, inner, nullptr};
    ctx.removeModel(1);
    Check(!ctx.currentBindingTurnId && !ctx.activeDraw.binding && !effects.find({parent, leaf, -1}) &&
              !effects.find({branch, leaf, -1}) && effects.find({0, leaf, -1}) == separate &&
              ctx.renderPassList.size() == 1 && ctx.renderPassList.front().turnId == unrelated,
          "owner removal retires descendant turns on other models and preserves independent roots");
    Check(sibling.shownOverrides.size() == 1 && sibling.shownOverrides.count({2, 0}) &&
              separate->pendingOverrides.at("Missing").empty(),
          "live and pending overrides forget an unloaded object");
    auto* replacement = ctx.addModel(1, "replacement.x", 0, 1);
    sibling.shownOverrides.clear();
    MmeRestoreAssignments(*applied);
    Check(!effects.find({parent, leaf, -1}) && !MmeActiveModelBinding(replacement) &&
              !replacement->shownRecorded() && sibling.shownOverrides.size() == 1 &&
              sibling.shownOverrides.count({2, 0}),
          "Cancel restores surviving edits without reviving an unloaded ID");

    bind(unrelated, leaf, nullptr, "child.fx");
    Target(renamed, "NewName");
    auto* changed = bind(0, leaf, &renamed, "other.fx");
    Check(!effects.find({unrelated, leaf, -1}) && ctx.renderPassList.empty() &&
              !changed->offscreenTurns.count("LightMap"),
          "successful reload retires removed targets before the next plan");

    const auto turn = effects.turnId(*changed, "NewName");
    auto* unseen = bind(turn, leaf, nullptr, "unused.fx");
    ctx.activeDraw = {leaf, unseen, nullptr};
    effects.pruneTurns({changed});
    Check(!ctx.activeDraw.binding && !effects.find({turn, leaf, -1}) &&
              effects.find({0, leaf, -1}) == changed,
          "pruning an unreachable assignment also clears its draw state");
}
} // namespace

int main() {
    try {
        Registration();
        AssignmentLifetime();
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "MMEffect model lifetime: %s\n", e.what());
        return 1;
    }
}
