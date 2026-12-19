// model_data.h - ModelData (original: 0x370-byte object at ModelData ctor
// 0x180058c70 / dtor 0x1800595a0; layout in globals_structures.md section 2).
//
// PHASE 1 DIVERGENCE (documented): this port is not 0x370 bytes and drops the
// dual vftable subobjects (ModelData + RenderCallback RTTI at 0x1800D79B0 /
// 0x1800D79D0) and the SSO std::string raw layout. Field ORDER and SEMANTICS
// follow the original offsets; the raw offsets are noted per field.
#pragma once

#include "object_plan_state.h"

#include <map>
#include <memory>
#include <string>
#include <vector>

#include <d3d9.h>

#include "render_snapshot.h"
#include "sas_exec.h"   // SasRunState (the +0x358 suspended-scene run state)

namespace mme {

class ModelData {
public:
    // [0x180058c70] MME_ModelData_Constructor port.
    //   device:           +0x10 (AddRef'd)
    //   objectId:         +0x18
    //   filename:         +0x20 (BORROWED pointer, like the original)
    //   kind:             +0x28 (1 = PMD/PMX model, else accessory)
    //   materialCount:    +0x38
    //   reservedObject:   +0x40 (IUnknown*, AddRef'd; swapped if differing)
    ModelData(IDirect3DDevice9* device,
              unsigned long long objectId,
              const char* filename,
              int kind,
              unsigned int materialCount,
              IUnknown* reservedObject);

    // [0x1800595a0] MME_ModelData_Destructor port: releases the name map,
    // material vectors, the reserved COM object and the device.
    ~ModelData();

    ModelData(const ModelData&) = delete;
    ModelData& operator=(const ModelData&) = delete;

    // --- field accessors (offsets noted for evidence) ---
    unsigned long long objectId() const { return objectId_; }            // +0x18
    int kind() const { return kind_; }                                   // +0x28
    int materialCount() const { return materialCount_; }                 // +0x38
    IDirect3DDevice9* device() const { return device_; }                 // +0x10
    const std::string& name() const { return name_; }                    // +0x48
    const char* filename() const { return filename_; }                   // +0x20 (borrowed)

    const std::wstring& displayFilename() const { return displayFilename_; }
    void setDisplayFilename(const wchar_t* path) { displayFilename_ = path ? path : L""; }

    // Scene carriers inherit the script order of their active effect.
    int renderClass() const { return renderClass_; }
    void setRenderClass(int value) { renderClass_ = value; }

    // +0x360: the assigned scene effect's scriptClass (SasScriptClass).
    int scriptClass() const { return scriptClass_; }
    void setScriptClass(int value) { scriptClass_ = value; }

    // The two halves of a scene technique share state across ScriptExternal.
    SasRunState* runState() const { return runState_.get(); }
    void beginSceneRun(IDirect3DDevice9* device) {
        runState_ = std::make_unique<SasRunState>(device);
    }
    void endSceneRun() { runState_.reset(); }

    // Reset the SAS binding fields (effect unassigned / model unregistered):
    // destroy a suspended run state and restore the plain-object class flags
    // (+0x360 = 0, +0x364 = 0, +0x368 = 1).
    void ClearSasBinding();

    // +0xe8 current draw-type index (compared/updated by
    // MME_ApplyModelRenderSnapshot [kit 18005a1e0 L16-23]; init -1).
    int drawTypeIndex() const { return drawTypeIndex_; }
    void setDrawTypeIndex(int value) { drawTypeIndex_ = value; }

    // +0x3c cached per-vertex value (init -1; recomputed by MmeCachePerVertexValue).
    int cachedPerVertexValue() const { return cachedPerVertexValue_; }
    void setCachedPerVertexValue(int value) { cachedPerVertexValue_ = value; }

    // --- Phase 2 additions (effect assignment / EMM / attach state) ---
    // The assigned effect file (narrow CP 0 path; "" = none). Recorded by the
    // EMM manager / auto-assignment; consumed by the effect-owner bindings.
    const std::string& effectFile() const { return effectFile_; }
    void setEffectFile(const std::string& path) { effectFile_ = path; }

    // EMM shown/hide state (the ".show" rows of the [Effect] section).
    const std::map<int, bool>& subsetShows() const { return subsetShows_; }
    void setSubsetShown(int subset, bool shown) { subsetShows_[subset] = shown; }
    void resetSubsetShown(int subset) { subsetShows_.erase(subset); }
    void clearSubsetShows() { subsetShows_.clear(); }
    void resetSubsetEffect(int subset) { subsetEffects_.erase(subset); }

    bool shown() const { return shown_; }
    void setShown(bool value) { shown_ = value; shownRecorded_ = true; }
    bool shownRecorded() const { return shownRecorded_; }
    void resetShown() { shown_ = true; shownRecorded_ = false; }

    // Per-subset effect paths ("Pmd0[2]=fx" / "Pmd0@Hair=fx" EMM rows).
    // Phase 3 seam: recorded for EMM round-trips and the dialog; the render
    // path applies whole-object bindings only (the subsets ride along).
    void setSubsetEffect(int subsetIndex, const std::string& path)
    {
        subsetEffects_[subsetIndex] = path;
    }
    void setSubsetEffectByName(const std::string& materialName, const std::string& path)
    {
        subsetEffectsByName_[materialName] = path;
    }
    void clearSubsetEffects() { subsetEffects_.clear(); subsetEffectsByName_.clear(); }
    const std::map<int, std::string>& subsetEffects() const { return subsetEffects_; }
    const std::map<std::string, std::string>& subsetEffectsByName() const
    {
        return subsetEffectsByName_;
    }

    // Accessory attach resolution (MMHack GetAcsAttachedPmd, filled by the
    // pass planner refresh for kind != 1 objects; feeds the CONTROLOBJECT
    // "(self)" / "(AttachedModel)" / "(AttachedBone)" naming in Phase 3).
    bool attachedToModel() const { return attached_; }
    unsigned long long attachedModelId() const { return attachedModelId_; }
    int attachedBoneIndex() const { return attachedBoneIndex_; }
    void setAttachInfo(bool attached, unsigned long long modelId, int boneIndex)
    {
        attached_ = attached;
        attachedModelId_ = modelId;
        attachedBoneIndex_ = boneIndex;
    }

    bool drawsGeometry() const { return drawsGeometry_; }
    void setDrawsGeometry(bool value) { drawsGeometry_ = value; }

    const ObjectPlanState& plan() const { return plan_; }
    void setPlan(const ObjectPlanState& plan) {
        plan_ = plan;
        // A scene script can run before the host draws this carrier.
        snapshot_.model_world = plan.world;
    }
    void resetFrame();
    void resetPass();

    RenderSnapshot& snapshot() { return snapshot_; }
    const RenderSnapshot& snapshot() const { return snapshot_; }

    // +0x70 name -> index map. Bones 0..n-1, morphs -1, -2, ... (negative);
    // accessory pseudo-bones X/Y/Z/XYZ/Rx/Ry/Rz/Rxyz/Si/Tr (see ctor).
    // Returns nullptr when not found (read path used by Phase 2 binding).
    const int* findNameIndex(const std::string& name) const;

    // +0xa0 / +0xc0 per-material name vectors (Japanese / English).
    const std::vector<std::wstring>& materialNamesJp() const { return materialNamesJp_; }
    const std::vector<std::wstring>& materialNamesEn() const { return materialNamesEn_; }

private:
    void BuildName();      // [0x180058c70 L80-103] basename+extension via _splitpath_s
    void BuildNameTable(); // [0x180058c70 L104-361] bones/morphs or pseudo-bones
    void BuildMaterialNames(); // [0x180058c70 L170-218 / L340-360]

    // --- original fields (offset comments per globals_structures.md section 2) ---
    IDirect3DDevice9*     device_;              // +0x10 (AddRef'd)
    unsigned long long    objectId_;            // +0x18
    const char*           filename_;            // +0x20 (borrowed, like the original)
    int                   kind_;                // +0x28
    int                   materialCount_;       // +0x38
    IUnknown*             reserved_;            // +0x40 (AddRef'd)
    std::wstring          displayFilename_; // original loaded wide path for UI
    std::string           name_;                // +0x48 (basename+extension; "(null)" fallback)
    std::map<std::string, int> nameToIndex_;    // +0x70
    std::vector<std::wstring> materialNamesJp_; // +0xa0 (fun_18005fea0 pushes wstrings)
    std::vector<std::wstring> materialNamesEn_; // +0xc0
    int                   cachedPerVertexValue_;// +0x3c (init -1)
    int                   drawTypeIndex_;      // +0xe8 (init -1)
    std::unique_ptr<SasRunState> runState_;
    int                   scriptClass_;      // +0x360 (scriptClass when a
                                                //   scene effect is assigned)
    int                   renderClass_;         // +0x364 (scriptOrder; 0)
    bool                  drawsGeometry_;             // +0x368 (1)
    ObjectPlanState       plan_;
    RenderSnapshot        snapshot_{};
    std::string           effectFile_;          // Phase 2: assigned .fx path
    bool                  shown_;               // Phase 2: EMM shown state
    bool                  shownRecorded_ = false; // original working node hasShow byte
    std::map<int, bool> subsetShows_;
    std::map<int, std::string> subsetEffects_;      // Phase 3 seam: [n] rows
    std::map<std::string, std::string> subsetEffectsByName_;  // @name rows
    bool                  attached_;            // Phase 2: GetAcsAttachedPmd
    unsigned long long    attachedModelId_;     // Phase 2: attached model id
    int                   attachedBoneIndex_;   // Phase 2: attached bone index
};

} // namespace mme
