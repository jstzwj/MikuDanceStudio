#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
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
    std::optional<SasBindings> standaloneBindings;
    SasEffect* sas = nullptr;
    int sceneTechIndex = -1;
    SasTechniqueTable drawTechniques;

    SasResource* target(unsigned turnId) const;
};

MaterialBinding* MmePrepareModelDraw(ModelData* model, const RenderSnapshot& snap);

void MmeBindFrameParameters(ModelData* model, MaterialBinding* binding, ModelData* offscreenOwner);
void MmeBindModelParameters(ModelData* model, MaterialBinding* binding, const RenderSnapshot& snap);
void MmeBindPassParameters(ModelData* model, MaterialBinding* binding, const RenderSnapshot& snap);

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

// Only a whole-object assignment can classify a scene carrier.
MaterialBinding* MmeBindLoadedEffect(ModelData* model, int subset, const std::string& path,
                                     const std::shared_ptr<LoadedEffect>& source);
MaterialBinding* MmeResolveModelEffectBinding(ModelData* model);

// Resolve one explicit per-material assignment. Unlike the whole-object
// binding this never changes the carrier's scene/pass classification.
// An empty path creates a null-effect binding, overriding whole-object fallback.
MaterialBinding* MmeResolveSubsetEffectBinding(ModelData* model, int subsetIndex,
                                                const std::string& effectPath);

// Query the main scene even while drawing an offscreen turn.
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

// A turn is active even when its target has no default effect rows.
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

} // namespace mme
