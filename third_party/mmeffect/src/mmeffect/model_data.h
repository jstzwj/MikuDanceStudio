#pragma once

#include "object_plan_state.h"

#include <map>
#include <memory>
#include <string>
#include <vector>

#include <d3d9.h>
#include <wrl/client.h>

#include "render_snapshot.h"
#include "sas_exec.h"

namespace mme {

enum class AccessoryItem { X, Y, Z, XYZ, Rx, Ry, Rz, Rxyz, Size, Transparency };

class ModelData {
public:
    // The host owns the filename and keeps it valid for the model lifetime.
    ModelData(IDirect3DDevice9* device,
              unsigned long long objectId,
              const char* filename,
              int kind,
              unsigned int materialCount,
              IUnknown* reservedObject);

    ModelData(const ModelData&) = delete;
    ModelData& operator=(const ModelData&) = delete;

    unsigned long long objectId() const { return objectId_; }
    bool isModel() const { return isModel_; }
    bool isAccessory() const { return !isModel_; }
    int materialCount() const { return materialCount_; }
    IDirect3DDevice9* device() const { return device_.Get(); }
    const std::string& name() const { return name_; }
    const char* filename() const { return filename_; }

    const std::wstring& displayFilename() const { return displayFilename_; }
    void setDisplayFilename(const wchar_t* path) { displayFilename_ = path ? path : L""; }

    // Scene carriers inherit the script order of their active effect.
    int renderClass() const { return renderClass_; }
    void setRenderClass(int value) { renderClass_ = value; }

    int scriptClass() const { return scriptClass_; }
    void setSceneEffect(const SasEffect& effect);

    // The two halves of a scene technique share state across ScriptExternal.
    SasRunState* runState() const { return runState_.get(); }
    void beginSceneRun(IDirect3DDevice9* device) {
        runState_ = std::make_unique<SasRunState>(device);
    }
    void endSceneRun() { runState_.reset(); }

    void cancelSceneRun();
    void clearSasBinding();

    int drawTypeIndex() const { return drawTypeIndex_; }
    void setDrawTypeIndex(int value) { drawTypeIndex_ = value; }

    int vertexCount();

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

    bool drawsGeometry() const { return drawsGeometry_; }

    const ObjectPlanState& plan() const { return plan_; }
    void updatePlan(int hostIndex);
    void setPlan(const ObjectPlanState& plan) {
        plan_ = plan;
        // A scene script can run before the host draws this carrier.
        snapshot_.model_world = plan.world;
    }
    void resetFrame();
    void resetPass();

    RenderSnapshot& snapshot() { return snapshot_; }
    const RenderSnapshot& snapshot() const { return snapshot_; }

    // Bones use nonnegative indices. Morph i is stored as -1 - i.
    const int* findNameIndex(const std::string& name) const;

    const std::vector<std::wstring>& materialNames(bool english) const {
        return english ? materialNamesEn_ : materialNamesJp_;
    }

private:
    void BuildName();
    void BuildNameTable();
    void BuildMaterialNames();

    Microsoft::WRL::ComPtr<IDirect3DDevice9> device_;
    const unsigned long long objectId_;
    const char* filename_;
    const bool isModel_;
    const int materialCount_;
    Microsoft::WRL::ComPtr<IUnknown> reserved_;
    std::wstring displayFilename_;
    std::string name_;
    std::map<std::string, int> nameToIndex_;
    std::vector<std::wstring> materialNamesJp_;
    std::vector<std::wstring> materialNamesEn_;
    int vertexCount_ = -1;
    int drawTypeIndex_ = -1;
    std::unique_ptr<SasRunState> runState_;
    int scriptClass_ = kSasClassObject;
    int renderClass_ = kSasOrderStandard;
    bool drawsGeometry_ = true;
    ObjectPlanState plan_;
    RenderSnapshot snapshot_{};
    std::string effectFile_;
    bool shown_ = true;
    bool shownRecorded_ = false;
    std::map<int, bool> subsetShows_;
    std::map<int, std::string> subsetEffects_;
    std::map<std::string, std::string> subsetEffectsByName_;  // @name rows
};

} // namespace mme
