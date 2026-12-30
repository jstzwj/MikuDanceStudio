// material_bind.cpp - see material_bind.h
#include "material_bind.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <memory>

#include "effect_engine.h"
#include "emm_manager.h"
#include "mme_context.h"
#include "mme_globals.h"
#include "mme_log.h"
#include "model_data.h"
#include "sas_exec.h"

namespace mme {

EffectOwnerManager::EffectOwnerManager(MmeContext& context) : context_(context) {}
EffectOwnerManager::~EffectOwnerManager() = default;

MaterialBinding* EffectOwnerManager::find(BindingKey key, bool inherit) const
{
    auto it = bindings_.find(key);
    if (it == bindings_.end() && key.subset >= 0 && inherit)
        it = bindings_.find({key.turnId, key.model, -1});
    return it == bindings_.end() ? nullptr : it->second.get();
}

unsigned EffectOwnerManager::turnId(MaterialBinding& binding, const std::string& name)
{
    auto& id = binding.offscreenTurns[name];
    if (!id)
        id = ++nextTurnId_;
    return id;
}

MaterialBinding* MmeFindMaterialBinding(unsigned int turnId, ModelData* model,
                                        int subsetIndex, bool allowWholeObject)
{
    if (!g_context || !model)
        return nullptr;
    if (!turnId && MmeInOffscreenRenderTurn())
        return MmeResolveOffscreenDefaultBinding(model, subsetIndex);

    return g_context->effects.find({turnId, model, subsetIndex < 0 ? -1 : subsetIndex}, allowWholeObject);
}

static void TransferOffscreenAssignments(MaterialBinding& old, MaterialBinding& next)
{
    next.offscreenTurns = std::move(old.offscreenTurns);
    next.pendingOverrides = std::move(old.pendingOverrides);
    if (old.sas) {
        for (auto& resource : old.sas->resources) {
            if (resource.semanticId == kSasOffScreenRenderTarget && !resource.empty())
                next.pendingOverrides[resource.name] = std::move(resource);
        }
    }
    if (!next.sas)
        return;
    for (auto& resource : next.sas->resources) {
        if (resource.semanticId != kSasOffScreenRenderTarget)
            continue;
        const auto saved = next.pendingOverrides.find(resource.name);
        if (saved != next.pendingOverrides.end())
            static_cast<OffscreenOverrides&>(resource) = std::move(saved->second);
    }
    next.pendingOverrides.clear();
}

SasResource* MaterialBinding::target(unsigned turnId) const
{
    if (!sas || !turnId)
        return nullptr;
    for (auto& resource : sas->resources) {
        if (resource.semanticId != kSasOffScreenRenderTarget)
            continue;
        const auto id = offscreenTurns.find(resource.name);
        if (id != offscreenTurns.end() && id->second == turnId)
            return &resource;
    }
    return nullptr;
}

void EffectOwnerManager::retire(Bindings::iterator entry, MaterialBinding* replacement)
{
    const auto& key = entry->first;
    auto& old = *entry->second;
    if (key.turnId == 0 && key.subset == -1) {
        // Loading may fail. Retain the previous classification until the
        // replacement has passed validation, but never resume its old script.
        if (replacement)
            key.model->cancelSceneRun();
        else
            key.model->clearSasBinding();
    }
    if (context_.activeDraw.binding == &old)
        context_.activeDraw = {};

    auto& passes = context_.renderPassList;
    std::set<unsigned> removed;
    if (replacement && old.effectPath == replacement->effectPath) {
        // A file reload keeps the turn order and overrides. All SAS resources
        // belong to the new instance, even when their names are unchanged.
        TransferOffscreenAssignments(old, *replacement);
        for (auto& pass : passes) {
            if (pass.assignment != &old)
                continue;
            if (context_.currentBindingTurnId == pass.turnId)
                context_.SetCurrentTurn(nullptr);
            pass.assignment = replacement;
            pass.offscreen = replacement->target(pass.turnId);
        }
        // An unavailable file can return. A successfully compiled file tells
        // us which targets have actually disappeared.
        if (!replacement->sas)
            return;
        auto& turns = replacement->offscreenTurns;
        for (auto it = turns.begin(); it != turns.end();) {
            if (replacement->target(it->second)) {
                ++it;
            } else {
                removed.insert(it->second);
                it = turns.erase(it);
            }
        }
    } else {
        for (const auto& turn : old.offscreenTurns)
            removed.insert(turn.second);
    }
    if (removed.empty())
        return;

    // Child assignments can draw a different model. Parent turn IDs precede
    // their descendants, so one ordered traversal covers the entire branch.
    for (auto it = bindings_.begin(); it != bindings_.end();) {
        if (!it->first.turnId || !removed.count(it->first.turnId)) {
            ++it;
            continue;
        }
        for (const auto& turn : it->second->offscreenTurns)
            removed.insert(turn.second);
        if (context_.activeDraw.binding == it->second.get())
            context_.activeDraw = {};
        it = bindings_.erase(it);
    }
    if (removed.count(context_.currentBindingTurnId))
        context_.SetCurrentTurn(nullptr);
    passes.erase(std::remove_if(passes.begin(), passes.end(),
        [&](const auto& pass) { return removed.count(pass.turnId); }), passes.end());
}

MaterialBinding* EffectOwnerManager::replace(BindingKey key,
                                             std::unique_ptr<MaterialBinding> binding)
{
    auto [it, inserted] = bindings_.try_emplace(key);
    if (!inserted)
        retire(it, binding.get());
    it->second = std::move(binding);
    return it->second.get();
}

void EffectOwnerManager::drop(BindingKey key)
{
    const auto it = bindings_.find(key);
    if (it != bindings_.end()) {
        retire(it);
        bindings_.erase(it);
    }
}

void EffectOwnerManager::dropAll(ModelData* model, int firstSubset)
{
    // Dropping a parent also erases dependent assignments later in the map.
    std::vector<BindingKey> keys;
    for (const auto& entry : bindings_)
        if (entry.first.model == model && entry.first.subset >= firstSubset)
            keys.push_back(entry.first);
    for (const auto& key : keys)
        drop(key);
    if (firstSubset < 0)
        model->clearSasBinding();
}

void EffectOwnerManager::forget(ModelData* model)
{
    dropAll(model);
    for (auto it = previousScene_.begin(); it != previousScene_.end();) {
        if (it->first.model == model)
            it = previousScene_.erase(it);
        else
            ++it;
    }
    clearOverrides(model->objectId(), -1);
}

void EffectOwnerManager::retainSceneEffects()
{
    // Import changes the editable rows immediately. Only the last rendered
    // scene participates in device loss and recovery until the next plan.
    if (!previousScene_.empty())
        return;
    for (const auto& [key, binding] : bindings_)
        if (binding->instance)
            previousScene_.emplace(key, binding->instance);
}

bool EffectOwnerManager::releasePreviousMainEffects()
{
    if (previousScene_.empty())
        return false;
    // Main assignments replace the same keys. Newly numbered offscreen turns
    // can still clone the previous sources until the plan prunes unused turns.
    while (!previousScene_.empty() && !previousScene_.begin()->first.turnId)
        previousScene_.erase(previousScene_.begin());
    return true;
}

void EffectOwnerManager::resetMaterials(ModelData* model)
{
    // The editor collapses the object on every target at once.
    dropAll(model, 0);
    model->clearSubsetEffects();
    model->clearSubsetShows();
    clearOverrides(model->objectId(), 0);
}

void EffectOwnerManager::clearOverrides(unsigned long long id, int firstSubset)
{
    for (const auto& entry : bindings_) {
        auto& binding = *entry.second;
        for (auto& saved : binding.pendingOverrides)
            saved.second.eraseObject(id, firstSubset);
        if (binding.sas)
            for (auto& resource : binding.sas->resources)
                resource.eraseObject(id, firstSubset);
    }
}

void EffectOwnerManager::pruneTurns(const std::set<MaterialBinding*>& used)
{
    previousScene_.clear();
    // An unavailable parent can recover with the same targets. Its descendants
    // keep their assignments but do not contribute passes to the current frame.
    std::set<unsigned> suspended;
    for (auto it = bindings_.begin(); it != bindings_.end();) {
        const auto turn = it->first.turnId;
        auto* binding = it->second.get();
        const bool paused = suspended.count(turn) != 0;
        if (turn && !paused && !used.count(binding)) {
            if (context_.activeDraw.binding == binding)
                context_.activeDraw = {};
            it = bindings_.erase(it);
            continue;
        }
        if (paused || !binding->sas)
            for (const auto& target : binding->offscreenTurns)
                suspended.insert(target.second);
        ++it;
    }
}

MaterialBinding* MmeEnsureMaterialBinding(unsigned int turnId, ModelData* model,
                                          int subsetIndex, ID3DXEffect* effect,
                                          const std::string& effectPath,
                                          const std::shared_ptr<LoadedEffect>& owner,
                                          EffectViewport viewport)
{
    if (!g_context || !model)
        return nullptr;
    auto& manager = g_context->effects;
    const EffectOwnerManager::BindingKey key{turnId, model, subsetIndex < 0 ? -1 : subsetIndex};
    auto* existing = manager.find(key);
    if (existing && existing->owner == owner && existing->effectPath == effectPath &&
        (owner || existing->effect == effect))
        return existing;

    auto binding = std::make_unique<MaterialBinding>();
    binding->owner = owner;
    binding->effectPath = effectPath;
    if (!effectPath.empty()) {
        binding->fileStamp = owner ? owner->fileStamp : 0;
        binding->lastFileCheck = GetTickCount();
    }
    if (owner) {
        binding->instance = MmeEngineCreateEffectInstance(g_context->device(), owner, viewport);
        if (!binding->instance) return nullptr;
        binding->effect = binding->instance->effect;
        binding->sas = binding->instance->sas;
        if (binding->sas)
            binding->drawTechniques.build(*binding->sas, model->materialCount());
    } else {
        binding->effect = effect;
    }
    return manager.replace(key, std::move(binding));
}

void MmeDropMainBinding(ModelData* model, int subset)
{
    if (g_context && model)
        g_context->effects.drop({0, model, subset});
}

void MmeDropMaterialBindings(ModelData* model)
{
    if (g_context && model)
        g_context->effects.dropAll(model);
}

MaterialBinding* MmePrepareModelDraw(ModelData* model, const RenderSnapshot& snap)
{
    const bool offscreen = MmeInOffscreenRenderTurn();
    const auto turn = offscreen ? g_context->currentBindingTurnId : 0;
    model->snapshot() = snap;
    auto* binding = MmeFindMaterialBinding(0, model, snap.subset_index, true);
    if (!binding && !offscreen) {
        const auto assigned = model->subsetEffects().find(snap.subset_index);
        if (assigned != model->subsetEffects().end())
            binding = MmeResolveSubsetEffectBinding(model, snap.subset_index, assigned->second);
        if (!binding)
            binding = MmeResolveModelEffectBinding(model);
    }

    if (g_context && model->drawTypeIndex() != snap.draw_type_index) {
        model->setDrawTypeIndex(snap.draw_type_index);
        // The whole-object binding precedes its explicitly assigned subsets.
        const auto& entries = g_context->effects.bindings();
        for (auto it = entries.lower_bound({turn, model, -1}); it != entries.end(); ++it) {
            const auto& key = it->first;
            if (key.turnId != turn || key.model != model)
                break;
            if (key.subset >= 0 && (model->renderClass() != kSasOrderStandard || key.subset >= model->materialCount()))
                break;
            MmeBindModelParameters(model, it->second.get(), snap);
        }
    }
    return binding;
}

static int MmeFirstSceneTechnique(const SasEffect* sas) {
    if (!sas || sas->scriptClass == kSasClassObject)
        return -1;
    for (auto handle : sas->techniqueOrder) {
        const int index = SasFindTechniqueIndex(sas, handle);
        if (index < 0)
            continue;
        const auto& technique = sas->techniques[index];
        // A scene script can initialize render targets without issuing any draws.
        if (technique.hardwareOk && (technique.script || !technique.passes.empty()))
            return index;
    }
    return -1;
}

static void ApplySceneClass(ModelData& model, const MaterialBinding& binding)
{
    if (!binding.effect)
        return;
    if (binding.sas && binding.sas->scriptClass != kSasClassObject)
        model.setSceneEffect(*binding.sas);
    else
        model.clearSasBinding();
}

MaterialBinding* EffectOwnerManager::load(BindingKey key, const std::string& path, EffectViewport viewport)
{
    const auto [turn, model, subset] = key;
    // Release the instance before compiling. An empty binding still blocks
    // inheritance and keeps the target edits until this source is repaired.
    auto* pending = MmeEnsureMaterialBinding(turn, model, subset, nullptr, path, nullptr);
    if (!pending || path.empty())
        return pending;
    auto source = MmeEngineLoadEffectFile(context_.device(), path, model->materialCount(), viewport);
    pending->fileStamp = source ? source->fileStamp : 0;
    pending->lastFileCheck = GetTickCount();
    pending->missingOnce = false;
    if (!source || !source->effect) {
        if (source && !source->errorText.empty()) {
            MmeEngineUnloadEffectFile(path, source);
            MmeLogEffectError(path, source->errorText);
        }
        return find(key);
    }

    auto* binding = MmeEnsureMaterialBinding(turn, model, subset, source->effect, path, source, viewport);
    if (!binding)
        return pending;
    if (turn || subset < 0)
        binding->sceneTechIndex = MmeFirstSceneTechnique(binding->sas);
    if (!turn && subset < 0)
        ApplySceneClass(*model, *binding);
    if (!source->doneLogged) {
        source->doneLogged = true;
        MmeLogWrite("done.\n\n", 0);
    }
    return binding;
}

void EffectOwnerManager::invalidateTurn(unsigned turnId)
{
    // A whole-object binding can supply many subsets. Rebuild it on the first
    // lookup in this turn, leaving hidden assignments for pruneTurns.
    auto it = bindings_.lower_bound({turnId, nullptr, -1});
    for (; it != bindings_.end() && it->first.turnId == turnId; ++it)
        it->second->parentResized = true;
}

MaterialBinding* EffectOwnerManager::resolve(BindingKey key, const std::string& path,
                                             const SasResource* target)
{
    auto* binding = find(key);
    if (!binding || binding->effectPath != path || binding->parentResized) {
        if (binding)
            binding->parentResized = false;
        return load(key, path, target ? target->targetSize() : EffectViewport{});
    }
    if (!key.turnId && key.subset < 0)
        ApplySceneClass(*key.model, *binding);
    return binding;
}

MaterialBinding* EffectOwnerManager::suspend(MaterialBinding& binding)
{
    const auto it = std::find_if(bindings_.begin(), bindings_.end(),
        [&](const auto& entry) { return entry.second.get() == &binding; });
    if (it == bindings_.end())
        return nullptr;

    // Keep the assignment and its edits until the next file change or manual reload.
    if (binding.instance == binding.owner)
        MmeEngineUnloadEffectFile(binding.effectPath, binding.owner);
    auto pending = std::make_unique<MaterialBinding>();
    pending->effectPath = binding.effectPath;
    pending->fileStamp = binding.fileStamp;
    pending->lastFileCheck = binding.lastFileCheck;
    return replace(it->first, std::move(pending));
}

bool EffectOwnerManager::reloadFiles(bool force)
{
    if (!force && !g_autoReload)
        return false;
    const DWORD now = GetTickCount();
    std::map<std::string, std::uint64_t> stamps;
    std::vector<std::pair<BindingKey, std::string>> changes;
    for (const auto& [key, binding] : bindings_) {
        const auto& path = binding->effectPath;
        if (path.empty())
            continue;
        if (!force) {
            if (now < binding->lastFileCheck + 100)
                continue;
            binding->lastFileCheck = now;
            auto [stamp, inserted] = stamps.try_emplace(path);
            if (inserted)
                stamp->second = MmeEngineQueryFileStamp(path);
            if (!stamp->second) {
                if (!binding->effect)
                    continue;
                // A save can briefly remove or lock the old file.
                if (!binding->missingOnce) {
                    binding->missingOnce = true;
                    continue;
                }
            } else if (stamp->second == binding->fileStamp) {
                continue;
            }
        }
        changes.emplace_back(key, path);
    }

    // Replacing a parent can retire its child turns. Recheck each key before use.
    if (force)
        MmeEngineClearCaches();
    for (const auto& [key, path] : changes) {
        const auto* binding = find(key);
        if (binding && binding->effectPath == path)
            load(key, path, binding->sas ? binding->sas->viewport : EffectViewport{});
    }
    return !changes.empty();
}

MaterialBinding* MmeResolveModelEffectBinding(ModelData* model)
{
    if (!g_context || !model || model->effectFile().empty())
        return nullptr;
    return g_context->effects.resolve({0, model, -1}, model->effectFile());
}

MaterialBinding* MmeActiveModelBinding(ModelData* model)
{
    return g_context && model ? g_context->effects.find({0, model, -1}) : nullptr;
}

bool MmeInOffscreenRenderTurn()
{
    return g_context && g_context->currentBindingOffscreen;
}

MaterialBinding* MmeResolveSubsetEffectBinding(ModelData* model, int subsetIndex,
                                                const std::string& effectPath)
{
    if (!g_context || !model || subsetIndex < 0)
        return nullptr;
    return g_context->effects.resolve({0, model, subsetIndex}, effectPath);
}

// Match the basename, with case-insensitive wildcards and backslash escapes.
static bool MmeWildcardMatch(const char* name, size_t nameLen,
                             const char* pat, size_t patLen, bool ignoreCase)
{
    const char* np = name;
    const char* const nend = name + nameLen;
    const char* pp = pat;
    const char* const pend = pat + patLen;
    if (pp == pend) {
        return np == nend;
    }
    char pc = *pp;
    while (true) {
        pc = *pp;
        if (np == nend) {
            break;
        }
        if (pc == '*') {
            goto star;
        }
        if (pc == '?') {
            ++pp;
            ++np;
        } else {
            if (pc == '\\' && ++pp == pend) {
                return false;
            }
            if (ignoreCase) {
                if (tolower(static_cast<unsigned char>(*np)) !=
                    tolower(static_cast<unsigned char>(*pp))) {
                    return false;
                }
            } else if (*np != *pp) {
                return false;
            }
            ++np;
            ++pp;
        }
        if (pp == pend) {
            return np == nend;
        }
    }
    if (pc != '*') {
        return false;
    }
star:
    do {
        ++pp;
    } while (pp != pend && *pp == '*');
    if (pp == pend) {
        return true;
    }
    char first = *pp;
    if (ignoreCase) {
        first = static_cast<char>(
            tolower(static_cast<unsigned char>(first)));
    }
    const size_t tailLen = static_cast<size_t>(pend - pp);
    while (true) {
        if (first != '?' && first != '\\') {
            for (; np < nend; ++np) {
                if (first == *np) {
                    break;
                }
                if (ignoreCase &&
                    first ==
                        static_cast<char>(
                            tolower(static_cast<unsigned char>(*np)))) {
                    break;
                }
            }
        }
        if (MmeWildcardMatch(np, static_cast<size_t>(nend - np), pp, tailLen,
                             ignoreCase)) {
            return true;
        }
        if (np == nend) {
            return false;
        }
        ++np;
    }
}

const std::pair<std::string, std::string>* MmeFindDefaultEffectRow(
    const std::vector<std::pair<std::string, std::string>>& rows,
    ModelData* model, ModelData* owner)
{
    if (!model)
        return nullptr;
    const auto& name = model->name();
    for (const auto& row : rows) {
        const auto& key = row.first;
        if (key.empty())
            continue;
        // "self" is case-sensitive and matches only the declaring object.
        if (key == "self" ? model == owner :
            MmeWildcardMatch(name.c_str(), name.size(), key.c_str(), key.size(), true))
            return &row;
    }
    return nullptr;
}

bool MmeDefaultEffectRowShown(const std::pair<std::string, std::string>* row)
{
    return row == nullptr || row->second != "hide";
}

const std::string* MmeOffscreenEffectValue(const SasResource& resource,
    ModelData* model, ModelData* owner, int subsetIndex)
{
    if (!model) return nullptr;
    auto it = resource.effectOverrides.find({model->objectId(), subsetIndex});
    if (it == resource.effectOverrides.end() && subsetIndex >= 0)
        it = resource.effectOverrides.find({model->objectId(), -1});
    if (it != resource.effectOverrides.end()) return &it->second;
    const auto* row = MmeFindDefaultEffectRow(resource.defaultEffectMap, model, owner);
    return row ? &row->second : nullptr;
}

bool MmeOffscreenObjectShown(const SasResource& resource,
    ModelData* model, ModelData* owner, int subsetIndex)
{
    if (!model) return true;
    auto it = resource.shownOverrides.find({model->objectId(), subsetIndex});
    if (it == resource.shownOverrides.end() && subsetIndex >= 0)
        it = resource.shownOverrides.find({model->objectId(), -1});
    if (it != resource.shownOverrides.end()) return it->second;
    // Scene carriers are hidden by default outside the base scene.
    if (model->renderClass() != kSasOrderStandard) return false;
    const auto* value = MmeOffscreenEffectValue(resource, model, owner, subsetIndex);
    if (value && *value == "main_default")
        return MmeEmmEffectiveSubsetShown(model, subsetIndex);
    return !value || *value != "hide";
}

MaterialBinding* MmeResolveTurnEffectBinding(unsigned int turnId,
    SasResource& resource, ModelData* offscreenOwner, ModelData* model, int subsetIndex)
{
    if (!model || !g_context || !MmeOffscreenObjectShown(
            resource, model, offscreenOwner, subsetIndex)) return nullptr;
    const std::string* value = MmeOffscreenEffectValue(
        resource, model, offscreenOwner, subsetIndex);
    if (!value || *value == "none" || *value == "hide") return nullptr;

    const bool overrideSubset = subsetIndex >= 0 &&
        resource.effectOverrides.count({model->objectId(), subsetIndex}) != 0;
    int assignmentSubset = overrideSubset ? subsetIndex : -1;
    std::string path = *value;
    if (path == "main_default") {
        const auto assigned = model->subsetEffects().find(subsetIndex);
        if (subsetIndex >= 0 && assigned != model->subsetEffects().end()) {
            path = assigned->second;
            assignmentSubset = subsetIndex;
        } else {
            path = model->effectFile();
        }
        if (path.empty()) return nullptr;
    }
    return g_context->effects.resolve({turnId, model, assignmentSubset}, path, &resource);
}

MaterialBinding* MmeResolveOffscreenDefaultBinding(ModelData* model, int subsetIndex)
{
    MmeContext* ctx = g_context;
    if (!ctx || !ctx->currentBindingOffscreen) return nullptr;
    return MmeResolveTurnEffectBinding(ctx->currentBindingTurnId,
        *ctx->currentBindingOffscreen, ctx->currentBindingObject, model, subsetIndex);
}

bool MmeHasOffscreenDefaultEffectRow(ModelData* model, int subsetIndex)
{
    return model && MmeInOffscreenRenderTurn() &&
        MmeOffscreenEffectValue(*g_context->currentBindingOffscreen, model,
                                g_context->currentBindingObject, subsetIndex);
}

bool MmeOffscreenDefaultEffectHides(ModelData* model, int subsetIndex)
{
    return model && MmeInOffscreenRenderTurn() &&
        !MmeOffscreenObjectShown(*g_context->currentBindingOffscreen, model,
                                 g_context->currentBindingObject, subsetIndex);
}

} // namespace mme
