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
#include "model_data.h"
#include "sas_exec.h"

namespace mme {

MaterialBinding* MmeFindMaterialBinding(unsigned int turnId, ModelData* model,
                                        int subsetIndex, bool allowWholeObject)
{
    if (!g_ownerManager || !model)
        return nullptr;
    if (!turnId && MmeInOffscreenRenderTurn())
        return MmeResolveOffscreenDefaultBinding(model, subsetIndex);

    const auto& bindings = g_ownerManager->bindings;
    const int subset = subsetIndex < 0 ? -1 : subsetIndex;
    auto it = bindings.find({turnId, model, subset});
    if (it == bindings.end() && subset >= 0 && allowWholeObject)
        it = bindings.find({turnId, model, -1});
    return it == bindings.end() ? nullptr : it->second;
}

static void TransferOffscreenAssignments(MaterialBinding& old, MaterialBinding& next)
{
    if (old.effectPath != next.effectPath)
        return;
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

MaterialBinding* MmeEnsureMaterialBinding(unsigned int turnId, ModelData* model,
                                          int subsetIndex, ID3DXEffect* effect,
                                          const std::string& effectPath,
                                          const std::shared_ptr<LoadedEffect>& owner)
{
    EffectOwnerManager* manager = g_ownerManager;
    if (manager == nullptr || model == nullptr) {
        return nullptr;
    }
    int subset = subsetIndex < 0 ? -1 : subsetIndex;
    EffectOwnerManager::BindingKey key(turnId, model, subset);
    auto it = manager->bindings.find(key);
    if (it != manager->bindings.end() && it->second &&
        it->second->owner == owner && it->second->effectPath == effectPath &&
        (owner || it->second->effect == effect)) {
        return it->second;
    }
    auto binding = std::make_unique<MaterialBinding>();
    binding->owner = owner;
    binding->effectPath = effectPath;
    if (!effectPath.empty()) {
        binding->fileStamp = owner ? owner->fileStamp : MmeEngineQueryFileStamp(effectPath);
        binding->lastFileCheck = GetTickCount();
    }
    if (owner) {
        binding->instance = MmeEngineCreateEffectInstance(
            g_context ? g_context->device : nullptr, owner);
        if (!binding->instance) return nullptr;
        binding->effect = binding->instance->effect;
        binding->sas = binding->instance->sas;
        if (binding->sas)
            binding->drawTechniques.build(*binding->sas, model->materialCount());
    } else {
        binding->effect = effect;
    }
    MaterialBinding*& slot = manager->bindings[key];
    if (slot)
        TransferOffscreenAssignments(*slot, *binding);
    delete slot;
    slot = binding.release();
    return slot;
}

void MmeDropMainBinding(ModelData* model, int subset)
{
    if (subset < 0)
        model->ClearSasBinding();
    if (!g_ownerManager)
        return;
    auto& bindings = g_ownerManager->bindings;
    auto it = bindings.find({0, model, subset});
    if (it != bindings.end()) {
        delete it->second;
        bindings.erase(it);
    }
}

void MmeDropMaterialBindings(ModelData* model)
{
    // Removing an assignment also retires any suspended scene script.
    EffectOwnerManager* manager = g_ownerManager;
    if (manager == nullptr || model == nullptr) {
        return;
    }
    if (g_context && g_context->currentBindingObject == model)
        g_context->SetCurrentTurn(nullptr);
    std::map<EffectOwnerManager::BindingKey, MaterialBinding*>::iterator it =
        manager->bindings.begin();
    while (it != manager->bindings.end()) {
        if (it->first.model == model) {
            delete it->second;
            it = manager->bindings.erase(it);
        } else {
            ++it;
        }
    }
    model->ClearSasBinding();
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

    if (g_ownerManager && model->drawTypeIndex() != snap.draw_type_index) {
        model->setDrawTypeIndex(snap.draw_type_index);
        // The whole-object binding precedes its explicitly assigned subsets.
        const auto& entries = g_ownerManager->bindings;
        for (auto it = entries.lower_bound({turn, model, -1}); it != entries.end(); ++it) {
            const auto& key = it->first;
            if (key.turnId != turn || key.model != model)
                break;
            if (key.subset >= 0 && (model->renderClass() != 0 || key.subset >= model->materialCount()))
                break;
            MmeBindModelParameters(model, it->second, snap);
        }
    }
    return binding;
}

static int MmeFirstSceneTechnique(SasEffect* sas) {
    if (sas == nullptr || sas->scriptClass == kSasClassObject) return -1;
    for (D3DXHANDLE handle : sas->techniqueOrder) {
        for (size_t index = 0; index < sas->techniques.size(); ++index) {
            const SasTechnique& technique = sas->techniques[index];
            if (technique.handle == handle && !technique.empty && technique.hardwareOk)
                return static_cast<int>(index);
        }
    }
    return -1;
}

MaterialBinding* MmeResolveModelEffectBinding(ModelData* model)
{
    if (model == nullptr) {
        return nullptr;
    }
    const std::string& path = model->effectFile();
    if (path.empty()) {
        return nullptr;
    }
    MmeContext* ctx = g_context;
    IDirect3DDevice9* device = (ctx != nullptr) ? ctx->device : nullptr;
    std::shared_ptr<LoadedEffect> loaded = MmeEngineLoadEffectFile(device, path, model->materialCount());
    if (loaded == nullptr || loaded->effect == nullptr) {
        return nullptr;
    }
    // The draw path looks the binding up with count = 0 (null binding
    // context) and the whole-object subset (-1).
    MaterialBinding* binding = MmeEnsureMaterialBinding(0, model, -1,
                                                        loaded->effect, path,
                                                        loaded);
    if (binding == nullptr || binding->effect == nullptr) {
        return binding;
    }

    // Scene-class wiring: the planner picks the object up as a pass record.
    if (binding->sas != nullptr &&
        binding->sas->scriptClass != kSasClassObject) {
        model->setScriptClass(
            binding->sas->scriptClass);
        model->setRenderClass(binding->sas->scriptOrder == kSasOrderPreprocess ? 1
                          : binding->sas->scriptOrder == kSasOrderPostprocess ? 2
                          : 0);
        model->setDrawsGeometry(binding->sas->drawsGeometry);
        // The stepped/resumed scene technique: the first hardware-valid
        // technique in the MME order.
        binding->sceneTechIndex = MmeFirstSceneTechnique(binding->sas);
    } else {
        model->ClearSasBinding();
    }
    return binding;
}

MaterialBinding* MmeActiveModelBinding(ModelData* model)
{
    if (model == nullptr) {
        return nullptr;
    }
    // Explicit root-binding lookup, independent of the active offscreen turn.
    EffectOwnerManager* manager = g_ownerManager;
    if (manager == nullptr) {
        return nullptr;
    }
    std::map<EffectOwnerManager::BindingKey, MaterialBinding*>::const_iterator it =
        manager->bindings.find(EffectOwnerManager::BindingKey(0, model, -1));
    if (it != manager->bindings.end()) {
        return it->second;
    }
    return nullptr;
}

bool MmeInOffscreenRenderTurn()
{
    // [sub_18005A1E0 0x18005a24c-0x18005a268 / FUN_18005d130 L74740-74745]
    // Original offscreen-turn detection checks whether ctx+0x168's 0x48-byte turn wrapper is non-null:
    // wrapper+0x38 is the owner turn ID for draw lookups (base-turn wrapper == null ->
    // key 0). The port's ctx->currentBindingOffscreen represents the wrapper's resource identity:
    // pass_planner sets it when applying a turn from
    // renderPassList[lastRepeatCount-1]; base turns (lastRepeatCount < 1)
    // and turn-switch clearing points set null. Non-null means inside the window. Row staging
    // (ctx->offscreenDefaultEffect) covers only the subset where a row exists, so it no longer determines the window:
    // offscreen targets without DefaultEffect rows are inside the window too.
    MmeContext* ctx = g_context;
    return ctx != nullptr && ctx->currentBindingOffscreen != nullptr;
}

MaterialBinding* MmeResolveSubsetEffectBinding(ModelData* model, int subsetIndex,
                                                const std::string& effectPath)
{
    if (model == nullptr || subsetIndex < 0) {
        return nullptr;
    }
    // FUN_18002CA80 retains an explicit subset record for "none". A null
    // effect draws with the standard shader and blocks whole-object fallback.
    if (effectPath.empty()) {
        return MmeEnsureMaterialBinding(0, model, subsetIndex, nullptr,
                                        std::string(), nullptr);
    }
    MmeContext* ctx = g_context;
    IDirect3DDevice9* device = ctx != nullptr ? ctx->device : nullptr;
    std::shared_ptr<LoadedEffect> loaded =
        MmeEngineLoadEffectFile(device, effectPath, model->materialCount());
    if (loaded == nullptr || loaded->effect == nullptr) {
        return nullptr;
    }
    return MmeEnsureMaterialBinding(0, model, subsetIndex, loaded->effect, effectPath, loaded);
}

// ---------------------------------------------------------------------------
// Offscreen DefaultEffect (sub_180011960 offscreen record +0x78 rows). While
// a suspended scene technique renders into the offscreen target, EVERY model
// draw consults the staged rows: the FIRST row whose key matches the model
// wins (annotation order - the original's vector append order).
//
// Key matching [VERIFIED, sub_18002ACE0 0x18002b7c5-0x18002b981] per row:
//   - key == "self" (std::string::compare vs the 4-char literal = memcmp,
//     CASE-SENSITIVE): the row matches iff the drawn ModelData POINTER equals
//     the offscreen owner (the model the scene-class effect declaring this
//     OFFSCREENRENDERTARGET is assigned to; the original reads it from the
//     scene-effect assignment context, map entry +32 -> +48). "self" never
//     goes through the wildcard matcher, and the wildcard branch never
//     matches the owner by name - only this pointer compare.
//   - every other key: sub_1800676F0(name, nameLen, key, keyLen, 1) - the
//     self-written recursive wildcard matcher (the DLL imports no
//     PathMatchSpec), applied to the model's BASENAME+EXTENSION ONLY
//     (ModelData+0x48). The full path is never compared by the original.
// The port keeps its earlier exact full-path stricmp as an additional branch
// so pre-wildcard scenes with absolute-path keys do not regress.
// ---------------------------------------------------------------------------

// [sub_1800676F0] the original's wildcard matcher, ported 1:1. (name,nameLen)
// and (pat,patLen) are length-delimited (the caller feeds std::string data,
// which is NUL-terminated at [len] - the original's star-skip relies on that
// terminator; the port bounds-checks instead, which is equivalent because
// '\0' can never equal '*'). Semantics:
//   - pattern empty: match iff name is empty;
//   - '?': eats exactly one character (any);
//   - '*': collapses consecutive stars; an all-star remainder matches
//     anything, otherwise the first following pattern char is scanned
//     forward in the name (raw or tolower equality) and the tail is matched
//     recursively - the scan is skipped for a '?'/'\\' first char, the
//     recursion then tries every position;
//   - '\\' ESCAPES the next pattern character ('\*' matches a literal
//     asterisk); a trailing lone backslash fails the match;
//   - literal characters compare through tolower() on both sides when
//     ignoreCase is set (the DefaultEffect caller passes 1).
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

// [sub_18002ACE0 0x18002b890] the "self" target: the owner of the effect
// that declares this OFFSCREENRENDERTARGET (the scene carrier whose
// technique is suspended and rendering into the target). The original reads
// the pointer from its scene-effect assignment context; the port recovers
// it from the staged rows pointer instead: the whole-object binding whose
// SAS model contains the 0x2E resource owning the staged vector. A
// scene-class carrier is required (sceneTechIndex >= 0 - the planner's
// stepped/resumed records); an OBJECT-class assignment of the same .fx
// shares the engine-cached SasEffect and must not win. Returns null when
// no carrier is bound (a "self" row then matches nothing - the original's
// missing-map-entry path behaves the same).
static ModelData* MmeOffscreenDefaultEffectOwner(MmeContext* ctx)
{
    if (ctx != nullptr && ctx->currentBindingOffscreen != nullptr)
        return ctx->currentBindingObject;
    EffectOwnerManager* manager = g_ownerManager;
    if (manager == nullptr) {
        return nullptr;
    }
    ModelData* fallback = nullptr;
    for (std::map<EffectOwnerManager::BindingKey,
                  MaterialBinding*>::const_iterator it =
             manager->bindings.begin();
         it != manager->bindings.end(); ++it) {
        MaterialBinding* binding = it->second;
        if (binding == nullptr || binding->sas == nullptr) {
            continue;
        }
        SasEffect* sas = binding->sas;
        for (size_t r = 0; r < sas->resources.size(); ++r) {
            if (sas->resources[r].semanticId == kSasOffScreenRenderTarget &&
                &sas->resources[r].defaultEffectMap ==
                    ctx->offscreenDefaultEffect) {
                if (binding->sceneTechIndex >= 0) {
                    return it->first.model;
                }
                if (fallback == nullptr) {
                    fallback = it->first.model;
                }
            }
        }
    }
    return fallback;
}

const std::pair<std::string, std::string>* MmeFindDefaultEffectRow(
    const std::vector<std::pair<std::string, std::string>>& rows,
    ModelData* model, ModelData* owner)
{
    if (model == nullptr) return nullptr;
    const std::string& name = model->name();
    for (size_t i = 0; i < rows.size(); ++i) {
        const std::string& key = rows[i].first;
        if (key.empty()) {
            continue;
        }
        // [sub_18002ACE0 0x18002b880] "self": exact case-sensitive keyword,
        // then a POINTER comparison against the offscreen owner.
        if (key == "self") {
            if (model == owner) {
                return &rows[i];
            }
            continue;
        }
        // [sub_18002ACE0 0x18002b899-0x18002b8c5] wildcard row: glob against
        // the basename+extension, case-insensitive ("sky*box*.*",
        // "GroundFog*.*", "*.pmx" ...). An exact key is the degenerate
        // pattern, so precise rows (e.g. "DirectionalLight.pmx") keep
        // matching exactly like the previous stricmp port.
        if (MmeWildcardMatch(name.c_str(), name.size(), key.c_str(),
                             key.size(), true)) {
            return &rows[i];
        }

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
    if (model->renderClass() != 0) return false;
    const auto* value = MmeOffscreenEffectValue(resource, model, owner, subsetIndex);
    if (value && *value == "main_default")
        return MmeEmmEffectiveSubsetShown(model, subsetIndex);
    return !value || *value != "hide";
}

// The value of the first staged row whose key matches the model (null when
// no rows are staged or none match). Keep turn/owner discovery separate from
// the shared query so the mapping UI can inspect any target without changing
// the active render turn or loading an effect.
static const std::string* MmeOffscreenDefaultEffectRow(ModelData* model, int subsetIndex = -1)
{
    MmeContext* ctx = g_context;
    if (model == nullptr || ctx == nullptr) return nullptr;
    if (ctx->currentBindingOffscreen)
        return MmeOffscreenEffectValue(*ctx->currentBindingOffscreen, model,
                                      ctx->currentBindingObject, subsetIndex);
    const auto* rowSource = ctx->currentBindingOffscreen != nullptr
        ? &ctx->currentBindingOffscreen->defaultEffectMap : ctx->offscreenDefaultEffect;
    if (rowSource == nullptr) return nullptr;
    ModelData* owner = nullptr;
    for (const auto& row : *rowSource) {
        if (row.first == "self") {
            owner = MmeOffscreenDefaultEffectOwner(ctx);
            break;
        }
    }
    const auto* row = MmeFindDefaultEffectRow(*rowSource, model, owner);
    return row != nullptr ? &row->second : nullptr;
}

MaterialBinding* MmeResolveTurnEffectBinding(unsigned int turnId,
    SasResource& resource, ModelData* offscreenOwner, ModelData* model, int subsetIndex)
{
    if (!model || !g_ownerManager || !MmeOffscreenObjectShown(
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
    auto loaded = MmeEngineLoadEffectFile(g_context ? g_context->device : nullptr, path,
                                         model->materialCount());
    if (!loaded || !loaded->effect) return nullptr;
    auto* binding = MmeEnsureMaterialBinding(turnId, model, assignmentSubset,
        loaded->effect, path, loaded);
    if (!binding) return nullptr;
    binding->sceneTechIndex = MmeFirstSceneTechnique(binding->sas);
    return binding;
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
    return MmeOffscreenDefaultEffectRow(model, subsetIndex) != nullptr;
}

bool MmeOffscreenDefaultEffectHides(ModelData* model, int subsetIndex)
{
    if (g_context && g_context->currentBindingOffscreen)
        return !MmeOffscreenObjectShown(*g_context->currentBindingOffscreen,
            model, g_context->currentBindingObject, subsetIndex);
    const std::string* value = MmeOffscreenDefaultEffectRow(model, subsetIndex);
    return value != nullptr && *value == "hide";
}

} // namespace mme
