#pragma once

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace mme {

class ModelData;

struct EmmObjectRecord {
    bool isModel = true;
    int slot = 0; // Pmd<N> or Acs<N> in display order
    std::string objectPath;
    std::string key; // References use the exact spelling, including leading zeroes.
};

struct EmmEffectEntry {
    std::string key;
    std::string effectPath; // Empty omits the row. "none" explicitly removes the effect.
    bool hasShow = false;
    bool shown = true;
    std::map<int, std::string> subsetPaths;
    std::map<int, bool> subsetShows;
};

struct EmmEffectSection {
    std::string name;     // Effect@Hair(1)
    std::string baseName; // Hair
    std::string ownerKey;
    int ownerSubsetIndex = -1;
    std::string ownerMaterialName;
    std::string defaultPath;
    std::vector<EmmEffectEntry> entries;

    bool isDefault() const { return baseName.empty(); }
};

// EMD contains one reusable Obj entry. EMM also records object identity and owner sections.
class EmdFile {
public:
    bool Load(const char* path);
    bool Save(const char* path) const;

    int version() const { return version_; }
    bool hasEntry() const { return hasEntry_; }
    const EmmEffectEntry& entry() const { return entry_; }

    void SetEntry(const EmmEffectEntry& entry) { entry_ = entry; hasEntry_ = true; }

private:
    int version_ = 0;              // [Info] Version (0 = not parsed)
    bool hasEntry_ = false;        // exactly one "Obj" entry parsed
    EmmEffectEntry entry_;         // the [Effect] Obj entry
};

class EmmFile {
public:
    bool Load(const char* path);
    bool Save(const char* path) const;

    int version() const { return version_; }
    const std::vector<EmmObjectRecord>& objectRecords() const {
        return objectRecords_;
    }
    const std::vector<EmmEffectSection>& effectSections() const {
        return effectSections_;
    }
    const std::string& defaultEffect() const;
    void SetObjectRecords(const std::vector<EmmObjectRecord>& records) { objectRecords_ = records; }
    void SetDefaultEffect(const std::string& path) { MainSection().defaultPath = path; }
    void SetDefaultEntries(const std::vector<EmmEffectEntry>& entries) { MainSection().entries = entries; }
    void SetOwnerSections(const std::vector<EmmEffectSection>& sections);

private:
    EmmEffectSection& MainSection();
    int version_ = 0;
    std::vector<EmmObjectRecord> objectRecords_;
    std::vector<EmmEffectSection> effectSections_;
};

const std::string& MmeEmmDefaultEffect();
void MmeEmmSetDefaultEffect(const std::string& path);
bool MmeEmmLoad(const char* path);
bool MmeEmmSave(const char* path);

struct MmeAssignmentSnapshot;
std::shared_ptr<MmeAssignmentSnapshot> MmeCaptureAssignments();
void MmeForgetAssignments(MmeAssignmentSnapshot& snapshot, unsigned long long id);
void MmeRestoreAssignments(const MmeAssignmentSnapshot& snapshot);

struct SasResource;

// Main has no resource. Each offscreen target belongs to a specific effect instance.
struct MmeAssignmentTarget {
    ModelData* owner = nullptr;
    SasResource* resource = nullptr;

    const std::string& effectPath(ModelData* model, int subset = -1) const;
    bool shown(ModelData* model, int subset = -1) const;
    void setShown(ModelData* model, int subset, bool value) const;
    void assign(ModelData* model, int subset, const std::string& path) const;
    void reset(ModelData* model, int subset = -1) const;
};

bool MmeEmdLoad(const char* path, const std::vector<ModelData*>& targets,
                MmeAssignmentTarget target = {});
bool MmeEmdSave(const char* path, ModelData* model, MmeAssignmentTarget target = {});

// Import keeps explicit .show rows. Interactive edits use MmeAssignmentTarget::setShown.
void MmeEmmSetSubsetShown(ModelData* model, int subsetIndex, bool shown);
bool MmeEmmSubsetShowRecorded(const ModelData* model, int subsetIndex,
                              bool* shown);
bool MmeEmmEffectiveSubsetShown(const ModelData* model, int subsetIndex);
void MmeEmmClearSubsetShows(ModelData* model);

// A programmatic whole-object assignment also replaces its material paths.
bool MmeAssignEffect(unsigned long long objectId, int subsetIndex, const std::string& path);

// An empty path reloads every assigned effect without changing the mapping.
void MmeReleaseEffectBindings(const std::string& path);
bool MmeRebindEffectAssignments(const std::string& path);
bool MmeAnyEffectBindingForPath(const std::string& path);

std::string MmeFindEffectFileForModel(ModelData* model);
void MmeBindDiscoveredEffect(ModelData* model);

void MmeAutoSaveEmmForPmm(const wchar_t* pmmPath);
void MmeAutoLoadEmmForPmm(const char* pmmAnsi);
bool MmeBuildEmmPathForPmm(const char* pmmAnsi, std::string* out);

} // namespace mme
