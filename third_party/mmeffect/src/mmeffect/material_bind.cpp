// material_bind.cpp - see material_bind.h
#include "material_bind.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <memory>
#include <wrl/client.h>

#include "MMDExport.h"   // ExpGetPmdMaterial / ExpGetAcsMaterial
#include "mmhack_api.h"  // GetBlendMode / GetCurrentEffect

#include "effect_engine.h"
#include "emm_manager.h"
#include "mme_context.h"
#include "mme_globals.h"
#include "mme_log.h"       // MmeLogWrite (the name-table shape-error report)
#include "model_data.h"
#include "sas_exec.h"     // SasEffect/SasTechnique + the control list

namespace mme {

namespace {

using Microsoft::WRL::ComPtr;

DWORD MmeReadVertexDiffuseColor(IDirect3DDevice9* device, int baseVertexIndex, int startIndex)
{
    DWORD fvf = 0;
    if (!device || FAILED(device->GetFVF(&fvf)) || fvf != (D3DFVF_XYZ | D3DFVF_DIFFUSE))
        return 0;

    ComPtr<IDirect3DIndexBuffer9> indices;
    D3DINDEXBUFFER_DESC desc{};
    if (FAILED(device->GetIndices(&indices)) || !indices || FAILED(indices->GetDesc(&desc)))
        return 0;
    const UINT size = desc.Format == D3DFMT_INDEX32 ? sizeof(DWORD) : sizeof(WORD);
    constexpr DWORD flags = D3DLOCK_READONLY | D3DLOCK_NOOVERWRITE;
    void* data = nullptr;
    if (FAILED(indices->Lock(startIndex * size, size, &data, flags)))
        return 0;
    const UINT index = size == sizeof(DWORD) ? *static_cast<DWORD*>(data) : *static_cast<WORD*>(data);
    indices->Unlock();

    ComPtr<IDirect3DVertexBuffer9> vertices;
    UINT offset = 0, stride = 0;
    if (FAILED(device->GetStreamSource(0, &vertices, &offset, &stride)) || !vertices ||
        stride < 3 * sizeof(float) + sizeof(DWORD))
        return 0;
    // MME adds the base vertex directly to the byte offset for this FVF.
    if (FAILED(vertices->Lock(offset + baseVertexIndex + index * stride, stride, &data, flags)))
        return 0;
    const DWORD color = static_cast<DWORD*>(data)[3];
    vertices->Unlock();
    return color;
}

void MmeD3DColorToFloat4(float out[4], unsigned int color)
{
    const float scale = 0.003921569f;
    out[0] = static_cast<float>(color & 0xff) * scale;
    out[1] = static_cast<float>((color >> 8) & 0xff) * scale;
    out[2] = static_cast<float>((color >> 16) & 0xff) * scale;
    out[3] = static_cast<float>((color >> 24) & 0xff) * scale;
}

void MmeComposeMaterialColor(ModelData* model, const RenderSnapshot& snap, int semantic,
                             float out[4], float* power)
{
    D3DMATERIAL9 material;
    memset(&material, 0, sizeof(material));

    int drawType = snap.draw_type;
    if (drawType == 1 || drawType == 3) {
        IDirect3DDevice9* device = model != nullptr ? model->device() : nullptr;
        if (device != nullptr) {
            device->GetMaterial(&material);
        }
        if (semantic == kSasDiffuse && model != nullptr && model->kind() == 0 &&
            drawType == 1) {
            material.Diffuse.r *= 10.0f;
            material.Diffuse.g *= 10.0f;
            material.Diffuse.b *= 10.0f;
        }
    } else if (drawType == 4) {
        memset(&material, 0, sizeof(material));
        material.Diffuse.a = 1.0f;
        material.Ambient.a = 1.0f;
    } else {
        int hostIndex = model != nullptr ? model->passPlanScratch().passKey : -1;
        int subset = snap.subset_index;
        if (model != nullptr && model->kind() == 0) {
            material = ExpGetAcsMaterial(hostIndex, subset);
            if (semantic == kSasDiffuse) {
                material.Diffuse.r *= 10.0f;
                material.Diffuse.g *= 10.0f;
                material.Diffuse.b *= 10.0f;
            }
        } else {
            material = ExpGetPmdMaterial(hostIndex, subset);
        }
    }

    switch (semantic) {
    case kSasDiffuse:
        out[0] = material.Diffuse.r; out[1] = material.Diffuse.g;
        out[2] = material.Diffuse.b; out[3] = material.Diffuse.a;
        break;
    case kSasAmbient:
        out[0] = material.Ambient.r; out[1] = material.Ambient.g;
        out[2] = material.Ambient.b; out[3] = material.Ambient.a;
        break;
    case kSasEmissive:
        out[0] = material.Emissive.r; out[1] = material.Emissive.g;
        out[2] = material.Emissive.b; out[3] = material.Emissive.a;
        break;
    case kSasSpecular:
        out[0] = material.Specular.r; out[1] = material.Specular.g;
        out[2] = material.Specular.b; out[3] = material.Specular.a;
        break;
    default:
        out[0] = out[1] = out[2] = out[3] = 0.0f;
        break;
    }
    *power = material.Power;
}

D3DXVECTOR4 ReadToonColor(IDirect3DBaseTexture9* texture)
{
    const D3DXVECTOR4 white(1, 1, 1, 1);
    ComPtr<IDirect3DTexture9> image;
    ComPtr<IDirect3DSurface9> surface;
    D3DSURFACE_DESC desc{};
    if (!texture || FAILED(texture->QueryInterface(IID_PPV_ARGS(image.GetAddressOf()))) ||
        FAILED(image->GetSurfaceLevel(0, &surface)) || FAILED(surface->GetDesc(&desc)))
        return white;
    if (desc.Format != D3DFMT_R8G8B8 && desc.Format != D3DFMT_X8R8G8B8 && desc.Format != D3DFMT_A8R8G8B8)
        return white;

    const auto height = static_cast<LONG>(desc.Height);
    const RECT bottomLeft{0, height - 1, 1, height};
    D3DLOCKED_RECT locked{};
    if (FAILED(surface->LockRect(&locked, &bottomLeft, D3DLOCK_READONLY)))
        return white;
    const auto* rgb = static_cast<const BYTE*>(locked.pBits);
    const D3DXVECTOR4 color(rgb[2] / 255.0f, rgb[1] / 255.0f, rgb[0] / 255.0f,
                            desc.Format == D3DFMT_A8R8G8B8 ? rgb[3] / 255.0f : 1.0f);
    surface->UnlockRect();
    return color;
}

D3DXVECTOR4 FixedFunctionToonColor(IDirect3DDevice9* device)
{
    ComPtr<IDirect3DBaseTexture9> texture;
    if (device)
        device->GetTexture(0, &texture);
    static std::unordered_map<IDirect3DBaseTexture9*, D3DXVECTOR4> colors;
    auto [it, inserted] = colors.try_emplace(texture.Get());
    if (inserted)
        it->second = ReadToonColor(texture.Get());
    return it->second;
}

} // namespace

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
            if (resource.semanticId == 0x2E && !resource.empty())
                next.pendingOverrides[resource.name] = std::move(resource);
        }
    }
    if (!next.sas)
        return;
    for (auto& resource : next.sas->resources) {
        if (resource.semanticId != 0x2E)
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
    // [0x18002a430 / FUN_180058740] erase every binding of the model; a
    // scene-effect carrier also loses its SAS class flags (the planner must
    // drop it from passPlanA/B/renderPassList).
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
            if (sas->resources[r].semanticId == 0x2E &&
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

static void BindMaterialParameter(ModelData* model, ID3DXEffect* effect, const RenderSnapshot& snap,
                                  SasSemanticId semantic, D3DXHANDLE handle, int count)
{
    if (!model || !effect || !handle)
        return;
    float value[4]{};
    switch (semantic) {
    case kSasToonColor: {
        if (snap.effect_file_used != 0) {
            if (model->kind() == 1 && snap.draw_type == 2) {
                value[0] = snap.toon_color.r;
                value[1] = snap.toon_color.g;
                value[2] = snap.toon_color.b;
                value[3] = snap.toon_color.a;
            } else {
                value[0] = value[1] = value[2] = value[3] = 1.0f;
            }
        } else if (model->kind() == 1 && snap.draw_type == 1) {
            IDirect3DDevice9* device = model->device();
            const auto color = FixedFunctionToonColor(device);
            std::memcpy(value, &color, sizeof(value));
        } else {
            value[0] = value[1] = value[2] = value[3] = 1.0f;
        }
        break;
    }
    case kSasEdgeColor: {
        if (snap.draw_type != 4) {
            return;
        }
        if (snap.effect_file_used != 0) {
            value[0] = snap.edge_color.r;
            value[1] = snap.edge_color.g;
            value[2] = snap.edge_color.b;
            value[3] = snap.edge_color.a;
        } else {
            IDirect3DDevice9* device = model->device();
            unsigned int color = MmeReadVertexDiffuseColor(
                device, snap.base_vertex_index, static_cast<int>(snap.start_index));
            MmeD3DColorToFloat4(value, color);
        }
        break;
    }
    case kSasGroundShadowColor: {
        if (snap.draw_type != 3) {
            return;
        }
        float ambientValue[4];
        float diffuseValue[4];
        float power = 0.0f;
        MmeComposeMaterialColor(model, snap, kSasAmbient, ambientValue, &power);
        MmeComposeMaterialColor(model, snap, kSasDiffuse, diffuseValue, &power);
        if (model->kind() == 1) {
            IDirect3DDevice9* device = model->device();
            unsigned int color = MmeReadVertexDiffuseColor(
                device, snap.base_vertex_index, static_cast<int>(snap.start_index));
            value[3] = static_cast<float>((color >> 24) & 0xff) * 0.0039215689f;
            value[3] *= 0.65f;
        } else {
            value[3] = diffuseValue[3];
        }
        D3DLIGHT9 light;
        memset(&light, 0, sizeof(light));
        IDirect3DDevice9* device = model->device();
        if (device == nullptr || FAILED(device->GetLight(0, &light))) {
            light = g_cachedLight;
        }
        value[0] = ambientValue[0] * light.Ambient.r;
        value[1] = ambientValue[1] * light.Ambient.g;
        value[2] = ambientValue[2] * light.Ambient.b;
        break;
    }
    case kSasDiffuse:
    case kSasAmbient:
    case kSasEmissive:
    case kSasSpecular: {
        float power = 0.0f;
        MmeComposeMaterialColor(model, snap, semantic, value, &power);
        break;
    }
    case kSasSpecularPower: {
        float power = 0.0f;
        float unused[4];
        MmeComposeMaterialColor(model, snap, kSasDiffuse, unused, &power);
        (void)unused;
        if (power == 0.0f) {
            power = 0.1f;
        }
        value[0] = value[1] = value[2] = value[3] = power;
        break;
    }
    default:
        return;
    }

    effect->SetFloatArray(handle, value, (std::min)(count, 4));
}

namespace {

void ResolveParameters(MaterialBinding& binding)
{
    ID3DXEffect* effect = binding.effect;
    D3DXEFFECT_DESC desc{};
    if (FAILED(effect->GetDesc(&desc)))
        return;

    for (UINT i = 0; i < desc.Parameters; ++i) {
        auto handle = effect->GetParameter(nullptr, i);
        D3DXPARAMETER_DESC pd{};
        if (!handle || FAILED(effect->GetParameterDesc(handle, &pd)))
            continue;
        const auto semantic = SasParameterSemantic(pd);
        if (semantic == kSasUnknownSemantic) {
            if (const char* name = SasNamedParameter(pd))
                binding.namedHandles[name] = handle;
            continue;
        }

        LPCSTR object = nullptr;
        auto annotation = effect->GetAnnotationByName(handle, "Object");
        if (annotation)
            effect->GetString(annotation, &object);
        const bool light = object && (!_stricmp(object, "Light") || !_stricmp(object, "Light0"));
        const bool lightColor = light && (semantic == kSasDiffuse || semantic == kSasAmbient ||
                                          semantic == kSasSpecular);
        const bool material = !lightColor && semantic >= kSasDiffuse && semantic <= kSasSpecularPower;
        const bool texture = semantic >= kSasMaterialTexture && semantic <= kSasMaterialToonTexture;
        const bool modulation = semantic >= kSasAddingTexture && semantic <= kSasMultiplyingSphereTexture;
        auto& parameters = material || texture || modulation || semantic == kSasGroundShadowColor
            ? binding.passParameters : binding.modelParameters;
        parameters.push_back({handle, semantic, pd.Columns, light});
    }
    binding.parametersResolved = true;
}

}  // namespace

static void BindSemanticParameters(ModelData* model, ID3DXEffect* effect, const RenderSnapshot& snap,
                                   const std::vector<MaterialBinding::Parameter>& parameters);

void MmeBindModelParameters(ModelData* model, MaterialBinding* binding, const RenderSnapshot& snap)
{
    if (model == nullptr || binding == nullptr || binding->effect == nullptr) {
        return;
    }
    ID3DXEffect* effect = binding->effect;
    if (!binding->parametersResolved)
        ResolveParameters(*binding);

    auto matrix = [&](const char* name, const D3DMATRIX& value) {
        if (auto h = binding->named(name)) {
            const D3DXMATRIX data(value);
            effect->SetMatrix(h, &data);
        }
    };
    matrix("matWorld", snap.effect_world);
    matrix("matWorldViewProj", snap.world_view_projection);
    matrix("matLightViewProj", snap.light_view_projection);
    matrix("matRotate", snap.rotation);
    if (auto h = binding->named("LightDir")) {
        const auto& direction = g_cachedLight.Direction;
        const D3DXVECTOR4 light(direction.x, direction.y, direction.z, 0.0f);
        effect->SetVector(h, &light);
    }
    if (auto h = binding->named("parthf")) {
        BOOL value = FALSE;
        if (auto* current = static_cast<ID3DXEffect*>(GetCurrentEffect()))
            current->GetBool(g_paramHandles[kParamParthf], &value);
        effect->SetBool(h, value);
    }
    if (auto h = binding->named("transp"))
        effect->SetBool(h, snap.transparent);
    if (auto h = binding->named("opadd"))
        effect->SetBool(h, GetBlendMode() == 1);
    D3DXHANDLE handle = binding->named("VertexCount");
    if (handle != nullptr) {
        effect->SetInt(handle, model->cachedPerVertexValue() >= 0
                                   ? model->cachedPerVertexValue() : 0);
    }
    handle = binding->named("SubsetCount");
    if (handle != nullptr) {
        effect->SetInt(handle, model->materialCount());
    }

    BindSemanticParameters(model, effect, snap, binding->modelParameters);
}

void MmeBindPassParameters(ModelData* model, MaterialBinding* binding, const RenderSnapshot& snap)
{
    if (model == nullptr || binding == nullptr || binding->effect == nullptr) {
        return;
    }
    ID3DXEffect* effect = binding->effect;
    if (!binding->parametersResolved)
        ResolveParameters(*binding);

    auto color = [&](const char* name, const D3DCOLORVALUE& value) {
        if (auto h = binding->named(name)) {
            const D3DXVECTOR4 data(value.r, value.g, value.b, value.a);
            effect->SetVector(h, &data);
        }
    };
    if (snap.effect_file_used) {
        color("EgColor", snap.edge_color);
        color("SpcColor", snap.specular_color);
        color("DifColor", snap.diffuse_color);
    } else if (binding->named("EgColor") || binding->named("SpcColor") || binding->named("DifColor")) {
        ComPtr<IDirect3DDevice9> device;
        if (SUCCEEDED(effect->GetDevice(&device)) && device) {
            D3DMATERIAL9 mat{};
            D3DLIGHT9 light{};
            device->GetMaterial(&mat);
            device->GetLight(0, &light);
            const auto& ambient = model->kind() == 1 ? mat.Diffuse : mat.Ambient;
            color("EgColor", {ambient.r * light.Ambient.r + mat.Emissive.r,
                              ambient.g * light.Ambient.g + mat.Emissive.g,
                              ambient.b * light.Ambient.b + mat.Emissive.b, mat.Diffuse.a});
            color("SpcColor", {light.Specular.r * mat.Specular.r, light.Specular.g * mat.Specular.g,
                               light.Specular.b * mat.Specular.b, mat.Power == 0.0f ? 0.1f : mat.Power});
            color("DifColor", {light.Diffuse.r * mat.Diffuse.r, light.Diffuse.g * mat.Diffuse.g,
                               light.Diffuse.b * mat.Diffuse.b, 1.0f});
        }
    }
    BindMaterialParameter(model, effect, snap, kSasToonColor, binding->named("ToonColor"), 4);
    color("TexCAdd", snap.texture_add);
    color("TexCMul", snap.texture_multiply);
    color("SphCAdd", snap.sphere_add);
    color("SphCMul", snap.sphere_multiply);
    if (auto h = binding->named("spadd"))
        effect->SetBool(h, snap.sphere_mode == 2);
    if (auto h = binding->named("use_texture"))
        effect->SetBool(h, snap.base_texture_present);
    if (auto h = binding->named("use_spheremap"))
        effect->SetBool(h, static_cast<int>(snap.sphere_mode) > 0);
    if (auto h = binding->named("use_subtexture"))
        effect->SetBool(h, snap.sphere_mode == 3);
    if (auto h = binding->named("use_toon"))
        effect->SetBool(h, snap.toon_used);
    BindSemanticParameters(model, effect, snap, binding->passParameters);
    if (binding->sas) {
        for (const auto& animation : binding->sas->animations)
            animation.bind(effect, g_effectTime.timeline);
    }
}

namespace {

D3DXMATRIX ParameterMatrix(const MaterialBinding::Parameter& param, const RenderSnapshot& snap)
{
    // Each matrix occupies four consecutive semantics: plain, inverse,
    // transpose and inverse transpose.
    const int transform = param.semantic & 3;
    const int base = param.semantic - transform;
    const auto& view = param.light ? g_lightViewMatrix : g_worldViewMatrix;
    const auto& projection = param.light ? g_lightProjMatrix : g_projMatrix;
    const auto& viewProjection = param.light ? g_lightViewProjMatrix : g_viewProjMatrix;
    D3DXMATRIX value(snap.model_world);
    switch (base) {
    case kSasView:
        value = view;
        break;
    case kSasProjection:
        value = projection;
        break;
    case kSasWorldView: {
        const D3DXMATRIX matrix(view);
        D3DXMatrixMultiply(&value, &value, &matrix);
        break;
    }
    case kSasViewProjection:
        value = viewProjection;
        break;
    case kSasWorldViewProjection:
        if (param.light)
            value = snap.light_view_projection;
        else {
            const D3DXMATRIX matrix(viewProjection);
            D3DXMatrixMultiply(&value, &value, &matrix);
        }
        break;
    }
    if (transform & 1)
        D3DXMatrixInverse(&value, nullptr, &value);
    if (transform & 2)
        D3DXMatrixTranspose(&value, &value);
    return value;
}

D3DXVECTOR4 SceneVector(bool light, bool position)
{
    if (light) {
        D3DXVECTOR3 direction(g_cachedLight.Direction.x, g_cachedLight.Direction.y,
                              g_cachedLight.Direction.z);
        const D3DXMATRIX inverseWorld(g_invWorldAtBegin);
        D3DXVec3TransformNormal(&direction, &direction, &inverseWorld);
        if (position)
            return D3DXVECTOR4(-direction.x, -direction.y, -direction.z, 0.0f);
        D3DXVec3Normalize(&direction, &direction);
        return D3DXVECTOR4(direction.x, direction.y, direction.z, 0.0f);
    }
    D3DXMATRIX camera(g_worldViewMatrix);
    D3DXMatrixInverse(&camera, nullptr, &camera);
    if (position)
        return D3DXVECTOR4(camera._41, camera._42, camera._43, 1.0f);
    D3DXVECTOR3 direction(camera._31, camera._32, camera._33);
    D3DXVec3Normalize(&direction, &direction);
    return D3DXVECTOR4(direction.x, direction.y, direction.z, 0.0f);
}

D3DCOLORVALUE LightColor(ModelData* model, int drawType, SasSemanticId semantic)
{
    D3DLIGHT9 light = g_cachedLight;
    const bool accessory = model && model->kind() == 0;
    if (drawType == 1 || drawType == 3) {
        auto* device = model ? model->device() : nullptr;
        if (device && FAILED(device->GetLight(0, &light)))
            light = g_cachedLight;
        if (accessory && drawType == 1) {
            light.Diffuse.r /= 10.0f;
            light.Diffuse.g /= 10.0f;
            light.Diffuse.b /= 10.0f;
        }
    } else if (accessory && drawType != 4) {
        light.Diffuse.r = light.Diffuse.g = light.Diffuse.b = 1.0f;
        light.Ambient.r -= 0.3f;
        light.Ambient.g -= 0.3f;
        light.Ambient.b -= 0.3f;
    }
    if (semantic == kSasDiffuse)
        return light.Diffuse;
    if (semantic == kSasAmbient)
        return light.Ambient;
    return light.Specular;
}

}  // namespace

static void BindSemanticParameters(ModelData* model, ID3DXEffect* effect, const RenderSnapshot& snap,
                                   const std::vector<MaterialBinding::Parameter>& parameters)
{
    for (const auto& param : parameters) {
        const auto h = param.handle;
        const auto semantic = param.semantic;
        if (semantic >= kSasWorld && semantic <= kSasWorldViewProjectionInverseTranspose) {
            const auto matrix = ParameterMatrix(param, snap);
            effect->SetMatrix(h, &matrix);
            continue;
        }

        auto setVector = [&](float x, float y, float z, float w) {
            const float values[] = {x, y, z, w};
            effect->SetFloatArray(h, values, (std::min)(param.columns, 4u));
        };
        switch (semantic) {
        case kSasPosition:
        case kSasDirection: {
            const auto v = SceneVector(param.light, semantic == kSasPosition);
            setVector(v.x, v.y, v.z, v.w);
            break;
        }
        case kSasDiffuse:
        case kSasAmbient:
        case kSasSpecular:
            if (param.light) {
                const auto color = LightColor(model, snap.draw_type, semantic);
                setVector(color.r, color.g, color.b, 1.0f);
                break;
            }
            [[fallthrough]];
        case kSasEmissive:
        case kSasToonColor:
        case kSasEdgeColor:
        case kSasSpecularPower:
        case kSasGroundShadowColor:
            BindMaterialParameter(model, effect, snap, semantic, h, param.columns);
            break;
        case kSasTime:         effect->SetFloat(h, g_effectTime.time); break;
        case kSasElapsedTime:  effect->SetFloat(h, g_effectTime.elapsed); break;
        case kSasTime2:        effect->SetFloat(h, g_effectTime.timeline); break;
        case kSasElapsedTime2: effect->SetFloat(h, g_effectTime.timelineDelta); break;
        case kSasMaterialTexture:     effect->SetTexture(h, snap.base_texture); break;
        case kSasMaterialSphereMap:   effect->SetTexture(h, snap.sphere_texture); break;
        case kSasMaterialToonTexture: effect->SetTexture(h, snap.toon_texture); break;
        case kSasLeftMouseDown:
        case kSasRightMouseDown:
        case kSasMiddleMouseDown: {
            const int button = semantic == kSasLeftMouseDown ? 0 :
                               semantic == kSasRightMouseDown ? 1 : 2;
            setVector(g_mouseClickPos[button][0], g_mouseClickPos[button][1],
                      g_mouseClickZ[button], g_mouseClickTime[button]);
            break;
        }
        case kSasAddingTexture:
        case kSasMultiplyingTexture:
        case kSasAddingSphereTexture:
        case kSasMultiplyingSphereTexture: {
            const bool multiply = semantic == kSasMultiplyingTexture ||
                                  semantic == kSasMultiplyingSphereTexture;
            const bool sphere = semantic == kSasAddingSphereTexture ||
                                semantic == kSasMultiplyingSphereTexture;
            if (snap.effect_file_used && model && model->kind() == 1) {
                const auto& color = sphere
                    ? (multiply ? snap.sphere_multiply : snap.sphere_add)
                    : (multiply ? snap.texture_multiply : snap.texture_add);
                setVector(color.r, color.g, color.b, color.a);
            } else {
                const float value = multiply ? 1.0f : 0.0f;
                setVector(value, value, value, value);
            }
            break;
        }
        case kSasViewportPixelSize: {
            // [sub_18005EDD0 0x18005edf8-0x18005ee35] this semantic is
            // the BeginScene size, or the CURRENT OFFSCREEN TURN's size
            // (wrapper+0x40/+0x44), never the live device viewport. A script
            // may redirect to smaller intermediate targets; Ray explicitly
            // scales offsets from this stable size for those targets.
            UINT width = g_beginViewport.Width;
            UINT height = g_beginViewport.Height;
            const SasResource* offscreen = g_context != nullptr
                ? g_context->currentBindingOffscreen : nullptr;
            if (offscreen != nullptr) {
                // [0x18002d41c-0x18002d43b] the wrapper starts with zero
                // dimensions and receives the offscreen surface descriptor.
                // Re-query the same source, as MmeApplyPassRecord does, so
                // a replacement surface after reset supplies its new size.
                D3DSURFACE_DESC desc{};
                if (offscreen->surface != nullptr) {
                    offscreen->surface->GetDesc(&desc);
                }
                width = desc.Width;
                height = desc.Height;
            }
            setVector(static_cast<float>(width), static_cast<float>(height), 0, 0);
            continue;
        }
        case kSasMousePosition: {
            // [0x180055b10 mouse tail] the live cursor in NDC.
            D3DVIEWPORT9 vp{}; POINT pt{};
            if (model && model->device()) model->device()->GetViewport(&vp);
            GetCursorPos(&pt); if (g_mainWindow) ScreenToClient(g_mainWindow, &pt);
            const float x = vp.Width ? 2.0f * (pt.x - static_cast<float>(vp.X)) / vp.Width - 1.0f : 0.0f;
            const float y = vp.Height ? 1.0f - 2.0f * (pt.y - static_cast<float>(vp.Y)) / vp.Height : 0.0f;
            setVector(x, y, 0, 0);
            continue;
        }
        default:
            break;
        }
    }
}

void MmeResolveAccessoryAttach(ModelData* model, unsigned long long accessoryId)
{
    // [mmhack GetAcsAttachedPmd] which PMD (and bone) the accessory is
    // attached to; "(self)" / "(AttachedModel)" / "(AttachedBone)" CONTROLOBJECT
    // naming in Phase 3 keys off this state (strings 0x1800b580c/18/28).
    if (model == nullptr || model->kind() == 1) {
        return;   // PMD/PMX models are never attached accessories
    }
    unsigned long long attachedModelId = 0;
    int attachedBoneIndex = -1;
    BOOL attached = GetAcsAttachedPmd(accessoryId, &attachedModelId, &attachedBoneIndex);
    model->setAttachInfo(attached != FALSE, attachedModelId, attachedBoneIndex);
}

namespace {

// Resolve duplicate names relative to the owner's current draw order.
ModelData* FindModelByName(const std::string& objectName, ModelData* owner)
{
    if (g_context == nullptr || owner == nullptr)
        return nullptr;
    return g_context->modelsByName.Find(objectName, owner->passPlanScratch().renderOrder);
}

int KindGuessForName(const std::string& objectName)
{
    if (g_context != nullptr) {
        ModelData* first = g_context->modelsByName.First(objectName);
        if (first != nullptr)
            return first->kind();
    }
    const size_t len = objectName.size();
    if (len >= 2 && (objectName[len - 1] == 'x' || objectName[len - 1] == 'X') &&
        objectName[len - 2] == '.') {
        return 0;   // accessory file extension
    }
    return 1;
}

ModelData* FindModelById(unsigned long long objectId)
{
    MmeContext* ctx = g_context;
    if (ctx == nullptr || objectId == 0) {
        return nullptr;
    }
    const auto it = ctx->modelRegistry.find(objectId);
    return (it != ctx->modelRegistry.end()) ? it->second : nullptr;
}

struct ControlTarget {
    ModelData* model = nullptr;
    int attachedBone = -1;
};

ControlTarget ResolveControlTarget(const SasControlObject& control,
                                   ModelData* owner, ModelData* offscreenOwner)
{
    auto* model = FindModelByName(control.objectName, owner);
    if (!model && control.objectName == "(self)")
        model = owner;
    if (!model && control.objectName == "(OffscreenOwner)")
        model = offscreenOwner;

    const bool needsParent = !model && control.objectName == "(AttachedModel)";
    const bool needsBone = control.itemName == "(AttachedBone)";
    if (!owner || owner->kind() != 0 || (!needsParent && !needsBone))
        return {model};

    unsigned long long id = 0;
    int bone = -1;
    if (!GetAcsAttachedPmd(owner->objectId(), &id, &bone))
        return {model};
    auto* attached = FindModelById(id);
    if (needsParent)
        model = attached;
    return {model, model == attached ? bone : -1};
}

void ReadAccessoryItem(D3DXMATRIX& value, int index, int item)
{
    switch (item) {
    case 0: value._41 = ExpGetAcsX(index); break;
    case 1: value._41 = ExpGetAcsY(index); break;
    case 2: value._41 = ExpGetAcsZ(index); break;
    case 3:
        value._41 = ExpGetAcsX(index);
        value._42 = ExpGetAcsY(index);
        value._43 = ExpGetAcsZ(index);
        break;
    case 4: value._41 = ExpGetAcsRx(index); break;
    case 5: value._41 = ExpGetAcsRy(index); break;
    case 6: value._41 = ExpGetAcsRz(index); break;
    case 7:
        value._41 = ExpGetAcsRx(index);
        value._42 = ExpGetAcsRy(index);
        value._43 = ExpGetAcsRz(index);
        break;
    case 8: value._41 = ExpGetAcsSi(index); break;
    case 9: value._41 = ExpGetAcsTr(index); break;
    }
}

void ResolveOneControl(ID3DXEffect* effect, const SasControlObject& control,
                       ModelData* owner, ModelData* offscreenOwner)
{
    const auto target = ResolveControlTarget(control, owner, offscreenOwner);
    auto* model = target.model;
    if (control.output == ControlOutput::Visibility) {
        effect->SetBool(control.param, model && model->passPlanScratch().flag);
        return;
    }

    D3DXMATRIX value;
    D3DXMatrixIdentity(&value);
    bool useScale = false;
    if (!model) {
        if (KindGuessForName(control.objectName) == 0)
            D3DXMatrixScaling(&value, 10.0f, 10.0f, 10.0f);
        useScale = control.itemName.empty();
    } else if (control.itemName.empty()) {
        value = model->planMatrix();
        useScale = true;
    } else if (const int host = model->passPlanScratch().passKey; host >= 0) {
        if (owner && owner->kind() == 0 && control.itemName == "(AttachedBone)") {
            if (target.attachedBone >= 0) {
                value = ExpGetPmdBoneWorldMat(host, target.attachedBone);
                useScale = true;
            }
        } else if (const int* item = model->findNameIndex(control.itemName)) {
            if (model->kind() == 0) {
                ReadAccessoryItem(value, host, *item);
            } else if (*item < 0) {
                value._41 = ExpGetPmdMorphValue(host, -1 - *item);
            } else {
                value = ExpGetPmdBoneWorldMat(host, *item);
                useScale = true;
            }
        }
    }

    switch (control.output) {
    case ControlOutput::Scalar: {
        const float scalar = useScale
            ? sqrtf(value._11 * value._11 + value._12 * value._12 + value._13 * value._13)
            : value._41;
        effect->SetFloat(control.param, scalar);
        break;
    }
    case ControlOutput::Vector3:
    case ControlOutput::Vector4:
        effect->SetFloatArray(control.param, value.m[3],
                              control.output == ControlOutput::Vector3 ? 3 : 4);
        break;
    case ControlOutput::Matrix:
        effect->SetMatrix(control.param, &value);
        break;
    case ControlOutput::Visibility:
        break;
    }
}

}  // namespace

// Evaluated once per assignment in the planner's traversal order. CloneEffect
// preserves private state; explicitly shared parameters still follow pool order.
void MmeUpdateControlObjects(ModelData* model, MaterialBinding* binding,
                             ModelData* offscreenOwner)
{
    if (!binding || !binding->sas || !binding->sas->effect)
        return;
    for (const auto& control : binding->sas->controls)
        ResolveOneControl(binding->sas->effect, control, model, offscreenOwner);
    for (auto& value : binding->sas->textureValues)
        value.update(binding->sas->device, binding->sas->effect);
}

} // namespace mme
