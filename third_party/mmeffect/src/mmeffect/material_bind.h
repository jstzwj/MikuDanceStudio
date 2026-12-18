// material_bind.h - the material/effect parameter binding of MMEffect.dll.
//
// Evidence:
//   - MME_ApplyModelRenderSnapshot [0x18005a1e0] (kit decompile):
//       memcpy(ModelData+0x138, snapshot, 0x220);
//       if (ModelData+0xe8 != snapshot+0x30 draw_type_index) {
//           ModelData+0xe8 = draw_type_index;
//           MME_SelectMaterialEffectBinding(model, bindingContext, ModelData+0x138);
//       }
//       count = bindingContext ? *(u32*)(bindingContext+0x38) : 0;
//       binding = FUN_18002d910(manager, count, model, snapshot+0x28 subset, 1);
//       if (binding) FUN_18001b940(binding, draw_type_index, subset,
//                                  snapshot+0x55 effect_file_used,
//                                  0 < snapshot+0x50 sphere_mode,
//                                  snapshot+0x54 toon_used, model+0x08);
//   - MME_SelectMaterialEffectBinding [0x18005a020]: sets ModelData+0xe0 =
//     &ModelData+0x138, looks up the (count, model, subset) node of the
//     manager's std::map (+0xa0) and re-applies it (FUN_18001b340); then for
//     renderClass == 0 with materialCount > 0 walks subsets 0..count-1
//     re-applying each existing (count, model, i) node.
//   - FUN_18002d910: the std::map lower_bound over the key
//     (u32 turnId, ModelData*, int subset); when the exact subset is
//     missing and the flag is set, retries once with subset = -1 (the
//     "whole object" binding).
//   - MME_BindMaterialParameter [0x18005eff0]: semantic ids
//       0x18 Diffuse / 0x19 Ambient / 0x1A Emissive / 0x1B Specular
//       ([0x18005eff0 tail switch] 0x1A selects the material +0x30 block
//       (Emissive), 0x1B the +0x20 block (Specular) - swapped relative to
//       the D3DMATERIAL9 field order; [0x18005f550] 0x1B also slices the
//       light Specular. From device GetMaterial for draw types 1/3, zeroed
//       material for 4, ExpGetAcsMaterial/ExpGetPmdMaterial
//       otherwise), 0x1C ToonColor (snapshot+0x1a8 on the effect path),
//       0x1D EdgeColor (snapshot+0x198 on the effect path, edge pass only),
//       0x1E SpecularPower (Power, 0.0f -> 0.1f), 0x4E GroundShadowColor
//       (shadow pass only, material x light composition).
//   - MME_BindBooleanParameter [0x18005fb40]: semantic ids
//       0x3C parthf (read back from the current effect), 0x3D spadd
//       (sphere_mode == 2), 0x3E transp (snapshot+0x218), 0x3F use_texture
//       (snapshot+0x56), 0x40 use_spheremap (0 < sphere_mode), 0x41
//       use_subtexture (sphere_mode == 3), 0x42 use_toon (snapshot+0x54),
//       0x45 opadd (GetBlendMode() == 1).
//   - The effect-owner manager std::map (+0xa0): key (u32 count, ModelData*,
//     int subset), value = the binding object (globals_structures.md section 4).
//
// Phase 2 boundary: the SAS script/technique machinery (Phase 3) owns the
// render-turn records (one per OFFSCREENRENDERTARGET resource of the
// binding's effect - the original's binding+0x1B8 vector, filled by the SAS
// parser for semanticId 0x2E only; see MmeCollectSceneOffscreens in
// pass_planner.cpp); the binding application here performs the
// standard-parameter set through the name-table handles (the original's
// 0x1800B36A0 table: the 17 matWorld..SphCMul names plus use_*/opadd/
// VertexCount/SubsetCount) resolved by enumeration + _stricmp.
// MATERIALTEXTURE/MATERIALSPHEREMAP/MATERIALTOONTEXTURE bind by semantic.
// CONTROLOBJECT parameters are resolved from the live host by
// MmeUpdateControlObjects during assignment traversal.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <d3d9.h>
#include <d3dx9.h>

#include "render_snapshot.h"
#include "sas_exec.h"

namespace mme {

struct SasEffect;
struct SasResource;
struct LoadedEffect;
class ModelData;

struct MaterialBinding {
    ID3DXEffect* effect = nullptr;
    std::string  effectPath;                          // assigned file ("" = pool effect)
    // Compiled-file cache and the assignment's independent runtime instance.
    std::shared_ptr<LoadedEffect> owner;
    std::shared_ptr<LoadedEffect> instance;
    std::uint64_t fileStamp = 0;
    DWORD lastFileCheck = 0;
    bool missingOnce = false;
    // Resource names are scoped to an assignment, never to the engine cache.
    std::map<std::string, unsigned int> offscreenTurns;
    // Retain edits while a source file is missing or being recompiled.
    std::map<std::string, OffscreenOverrides> pendingOverrides;
    std::map<std::string, D3DXHANDLE, std::less<>> namedHandles;
    SasEffect* sas = nullptr;
    int sceneTechIndex = -1;
    SasTechniqueTable drawTechniques;

    struct Parameter {
        D3DXHANDLE handle;
        SasSemanticId semantic;
        UINT columns;
        bool light;
    };
    std::vector<Parameter> modelParameters;
    std::vector<Parameter> passParameters;
    bool parametersResolved = false;

    D3DXHANDLE named(const char* name) const {
        const auto it = namedHandles.find(name);
        return it == namedHandles.end() ? nullptr : it->second;
    }
};

MaterialBinding* MmePrepareModelDraw(ModelData* model, const RenderSnapshot& snap);

void MmeBindModelParameters(ModelData* model, MaterialBinding* binding, const RenderSnapshot& snap);
void MmeBindPassParameters(ModelData* model, MaterialBinding* binding, const RenderSnapshot& snap);

// Accessory attach resolution (MMHack GetAcsAttachedPmd). Called by the pass
// planner for kind != 1 objects with the accessory ID; records the attached
// model id + bone index on the ModelData (the CONTROLOBJECT
// "(AttachedModel)"/"(AttachedBone)" naming consumes it in Phase 3).
void MmeResolveAccessoryAttach(ModelData* model, unsigned long long accessoryId);

// Assignment lookup: (turn ID, object, subset), with optional whole-object
// inheritance. owner retains the compiled-file cache; each assignment owns
// a cloned runtime effect and its SAS model.
MaterialBinding* MmeFindMaterialBinding(unsigned int turnId, ModelData* model,
                                        int subsetIndex, bool allowWholeObject);
MaterialBinding* MmeEnsureMaterialBinding(unsigned int turnId, ModelData* model,
                                          int subsetIndex, ID3DXEffect* effect,
                                          const std::string& effectPath,
                                          const std::shared_ptr<LoadedEffect>& owner);
void MmeDropMaterialBindings(ModelData* model);
void MmeDropMainBinding(ModelData* model, int subset);

// Resolve (and cache) the whole-object binding for the model's assigned
// effect: load the file through the engine cache, create the (0, model, -1)
// binding, build the per-MmdPass selection table (sub_18001DD20: MmdPass +
// Subset + UseTexture/UseSpheremap/UseToon against the material state,
// indexed per draw by FUN_18001b940) and, when the effect is a
// scene/sceneorobject class, write the SAS class/order into the ModelData
// (+0x360/+0x364/+0x368) so the pass planner picks the object up as a pass
// record. Returns null when the model has no assigned effect or the effect
// is unavailable.
MaterialBinding* MmeResolveModelEffectBinding(ModelData* model);

// Resolve one explicit per-material assignment. Unlike the whole-object
// binding this never changes the carrier's scene/pass classification.
// An empty path creates a null-effect binding, overriding whole-object fallback.
MaterialBinding* MmeResolveSubsetEffectBinding(ModelData* model, int subsetIndex,
                                                const std::string& effectPath);

// The whole-object binding lookup used by the draw path (the same (0, model,
// -1) key MmeResolveModelEffectBinding creates). Returns null when the model
// has no binding.
MaterialBinding* MmeActiveModelBinding(ModelData* model);

// --- offscreen DefaultEffect (sub_180011960 offscreen record +0x78) ---
// Pure first-match query shared by rendering and the effect mapping UI.
// The returned row is borrowed from rows. Values (hide/none/effect paths)
// are not interpreted here. "self" compares model/owner pointer identity;
// other keys retain the renderer's case-insensitive basename glob matching
// against the basename and extension.
const std::pair<std::string, std::string>* MmeFindDefaultEffectRow(
    const std::vector<std::pair<std::string, std::string>>& rows,
    ModelData* model, ModelData* owner);

// Mapping-dialog checkbox state: an absent row retains the original -1
// (shown) state; only an explicit "hide" clears it. This is not a render
// eligibility test: the renderer may skip a turn with no assigned row.
bool MmeDefaultEffectRowShown(const std::pair<std::string, std::string>* row);

// Resolve the active turn's DefaultEffect assignment by first matching row.
// Resource declaration does not grant the object its root binding in a turn.
// Missing, none and hide return null; the caller distinguishes missing/hide
// (no draw) from none (host geometry) with the predicates below.
MaterialBinding* MmeResolveOffscreenDefaultBinding(ModelData* model, int subsetIndex = -1);
MaterialBinding* MmeResolveTurnEffectBinding(unsigned int turnId,
    SasResource& resource, ModelData* offscreenOwner, ModelData* model,
    int subsetIndex = -1);

// [sub_18005A1E0 0x18005a24c-0x18005a268] Offscreen render-turn
// detection: the original considers the window active when ctx+0x168's 0x48-byte turn wrapper is non-null;
// wrapper+0x38 is the current turn ID (MME_ApplyModelRenderSnapshot uses it as the first owner-key
// field for binding lookup). A null wrapper means base turn (turn ID 0, scene-key-0 lookup).
// The port uses ctx->currentBindingOffscreen (set by pass_planner when applying the turn from
// renderPassList[lastRepeatCount-1], cleared for the base turn; the port counterpart of FUN_18005d130
// [L74740]/[L74743-74745]) as the resource-identity equivalent of the wrapper:
// non-null means an offscreen turn. Binding lookup within the window must never fall back to scene key 0 (the model's
// own (0, model, -1) binding is invisible to turn-ID keys).
bool MmeInOffscreenRenderTurn();

// Distinguish an absent turn mapping (no draw) from an explicit "none"
// mapping (draw host geometry without an effect).
const std::string* MmeOffscreenEffectValue(const SasResource& resource,
    ModelData* model, ModelData* owner, int subsetIndex = -1);
bool MmeOffscreenObjectShown(const SasResource& resource,
    ModelData* model, ModelData* owner, int subsetIndex = -1);
bool MmeHasOffscreenDefaultEffectRow(ModelData* model, int subsetIndex = -1);

// True when the model's matched offscreen DefaultEffect row is "hide" - the
// model must not be drawn into the offscreen target at all.
bool MmeOffscreenDefaultEffectHides(ModelData* model, int subsetIndex = -1);

// Per-frame CONTROLOBJECT resolution for every assignment (the original's
// EffectFrameParamSetter walk, sub_180057BC0): resolve each control
// parameter's object/item against the live ModelData name tables and push
// the value into the effect. Called once per frame from the pass planner.
void MmeUpdateControlObjects(ModelData* model, MaterialBinding* binding,
                             ModelData* offscreenOwner);

} // namespace mme
