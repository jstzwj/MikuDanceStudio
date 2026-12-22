#include "emm_manager.h"
#include <shlwapi.h>

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <cstring>
#include <io.h>
#include <map>
#include <memory>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "effect_engine.h"
#include "ini_file.h"
#include "material_bind.h"   // eager binding build / drop
#include "mme_context.h"
#include "mme_globals.h"
#include "mme_log.h"
#include "mme_util.h"
#include "model_data.h"
#include "sas_exec.h"

#include "../include/MMDExport.h"  // ExpGetPmd*/ExpGetAcs* host enumeration

namespace mme {

namespace {

const char kErrFailedMapping[] =
    "Failed to load effect mapping for the following objects:\n";  // [0x1800B4D30]
const char kErrMissingFx[] =
    "The following effect files do not exist:\n";                  // [0x1800B4DA0]
const char kNone[] = "none";                                       // [0x1800B3AB8]

bool ParseInteger(std::string_view text, int& number)
{
    if (!text.empty() && text.front() == '+') {
        text.remove_prefix(1);
        if (text.empty() || text.front() == '-')
            return false;
    }
    const auto end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, number);
    return result.ec == std::errc{} && result.ptr == end;
}

// --- Path helpers -----------------------------------------------------------

// FUN_180067870: normalize to an absolute path (relative paths resolve
// against the current directory, like GetFullPathName).
std::string AbsPathCopy(const std::string& path)
{
    if (path.empty()) {
        return path;
    }
    char full[_MAX_PATH];
    if (_fullpath(full, path.c_str(), sizeof(full)) != nullptr) {
        return std::string(full);
    }
    return path;
}

// FUN_18002E6F0: splitpath filename+extension ("" - actually "(null)" - when
// the split fails).
std::string FileNameOf(const std::string& path)
{
    char fname[0x100] = { 0 };
    char ext[0x40] = { 0 };
    if (_splitpath_s(path.c_str(), nullptr, 0, nullptr, 0,
                     fname, sizeof(fname), ext, sizeof(ext)) != 0) {
        return "(null)";
    }
    return std::string(fname) + ext;
}

std::string JoinPath(const std::string& emmDir, const std::string& path)
{
    // The "Path" global join (FUN_18002A630): the EMM's directory + a
    // possibly relative record path. Absolute/rooted paths pass through.
    if (path.size() >= 2 && isalpha(static_cast<unsigned char>(path[0])) && path[1] == ':') {
        return path;
    }
    if (!path.empty() && (path[0] == '/' || path[0] == '\\')) {
        return path;
    }
    if (emmDir.empty()) {
        return path;
    }
    std::string result = emmDir;
    if (result[result.size() - 1] != '/' && result[result.size() - 1] != '\\') {
        result += '\\';
    }
    result += path;
    return result;
}

// Case-insensitive "shorter string equals the tail of the longer" (the
// FUN_18002E8D0 suffix fallback handles one-absolute-one-relative pairs).
bool TailIEqual(const std::string& a, const std::string& b)
{
    size_t n = a.size() < b.size() ? a.size() : b.size();
    if (n == 0 || a.size() == b.size()) {
        return _stricmp(a.c_str(), b.c_str()) == 0;
    }
    const std::string& longer = a.size() > b.size() ? a : b;
    return _stricmp(longer.c_str() + (longer.size() - n), n == a.size() ? a.c_str() : b.c_str()) == 0;
}

bool ObjectPathMatches(const std::string& recordPath, const std::string& objectPath,
                       const std::string& emmDir)
{
    if (_stricmp(recordPath.c_str(), objectPath.c_str()) == 0) {
        return true;
    }
    const std::string absRecord = AbsPathCopy(recordPath);
    const std::string absJoined = AbsPathCopy(JoinPath(emmDir, recordPath));
    const std::string absObject = AbsPathCopy(objectPath);
    if (_stricmp(absRecord.c_str(), absObject.c_str()) == 0) {
        return true;
    }
    if (_stricmp(absJoined.c_str(), absObject.c_str()) == 0) {
        return true;
    }
    return TailIEqual(absRecord, absObject) || TailIEqual(absJoined, absObject);
}

std::string KeyName(bool isModel, int slot)
{
    return (isModel ? "Pmd" : "Acs") + std::to_string(slot);
}

// --- Manager state ------------------------------------------------------------
std::string& DefaultEffectRef()
{
    static std::string path;
    return path;
}

struct SceneObject {
    bool isModel;
    ModelData* model;
    std::string path;

    int order() const { return model ? model->plan().renderOrder : 0; }
    std::string key() const { return KeyName(isModel, order()); }
};

// Both duplicate-file matching and EMM numbering follow the host's draw order.
std::vector<SceneObject> SceneObjects()
{
    std::vector<SceneObject> objects;
    if (!g_context)
        return objects;
    const auto append = [&](bool isModel, unsigned long long id, const char* file) {
        objects.push_back({isModel, g_context->findModel(id), file ? file : ""});
    };
    const int models = ExpGetPmdNum();
    for (int i = 0; i < models; ++i)
        append(true, reinterpret_cast<unsigned long long>(ExpGetPmdID(i)), ExpGetPmdFilename(i));
    const int accessories = ExpGetAcsNum();
    for (int i = 0; i < accessories; ++i)
        append(false, reinterpret_cast<unsigned long long>(ExpGetAcsID(i)), ExpGetAcsFilename(i));
    std::stable_sort(objects.begin(), objects.end(), [](const SceneObject& a, const SceneObject& b) {
        return a.order() < b.order();
    });
    return objects;
}

void ReportEffectLoadFailure(const std::string& effectPath,
                             const std::shared_ptr<LoadedEffect>& loaded);

void LogDoneOnce(const std::shared_ptr<LoadedEffect>& loaded);

bool LoadAssignment(ModelData* model, int subset, const std::string& path, bool logCompletion)
{
    if (!g_context)
        return false;
    auto source = MmeEngineLoadEffectFile(g_context->device(), path, model->materialCount());
    if (!source || !source->effect) {
        if (source && !source->errorText.empty())
            ReportEffectLoadFailure(path, source);
        return false;
    }
    auto* binding = MmeBindLoadedEffect(model, subset, path, source);
    if (logCompletion)
        LogDoneOnce(source);
    return binding != nullptr;
}

void ApplyEffectToModel(ModelData* model, const std::string& effectPath)
{
    if (!model)
        return;
    model->setEffectFile(effectPath);
    if (effectPath.empty()) {
        MmeDropMainBinding(model, -1);
        return;
    }
    // Keep the requested path on failure, but release the old instance first.
    MmeEnsureMaterialBinding(0, model, -1, nullptr, effectPath, nullptr);
    LoadAssignment(model, -1, effectPath, true);
}

void ApplySubsetEffectToModel(ModelData* model, int subsetIndex, const std::string& rawPath)
{
    const std::string path = rawPath == kNone ? std::string() : rawPath;
    model->setSubsetEffect(subsetIndex, path);
    MmeEnsureMaterialBinding(0, model, subsetIndex, nullptr, path, nullptr);
    if (!path.empty())
        LoadAssignment(model, subsetIndex, path, false);
}

enum class MappingFile { Scene, Object };

class MappingReader final : public IniReader {
public:
    explicit MappingReader(MappingFile kind) : preset_(kind == MappingFile::Object) {}

    bool Load(const char* path);
    int version = 0;
    std::vector<EmmObjectRecord> objects;
    std::vector<EmmEffectSection> sections;

private:
    bool OnSection(const std::string& name) override;
    Result OnEntry(const std::string& section, const std::string& key,
                   const std::string& value) override;
    bool ReadObject(const std::string& key, const std::string& value);
    bool ReadEffect(const std::string& key, const std::string& value);

    const bool preset_;
    std::set<std::string> sectionNames_;
    std::set<std::string> objectKeys_;
    std::set<std::string> keys_;
    std::map<std::string, size_t> entryIndices_;
};

bool MappingReader::OnSection(const std::string& name)
{
    if (!sectionNames_.insert(name).second)
        return false;
    keys_.clear();
    if (name == "Info")
        return true;
    if (name == "Object")
        return !preset_;

    EmmEffectSection section;
    section.name = name;
    if (name != "Effect") {
        static const std::regex named(R"(^Effect@(\w+)(?:\(\d+\))?$)");
        std::smatch match;
        if (preset_ || !std::regex_match(name, match, named))
            return false;
        section.baseName = match[1].str();
    }
    entryIndices_.clear();
    sections.push_back(std::move(section));
    return true;
}

IniReader::Result MappingReader::OnEntry(const std::string& section, const std::string& key,
                                         const std::string& value)
{
    auto& keys = section == "Object" ? objectKeys_ : keys_;
    if (value.empty() || !keys.insert(key).second)
        return Result::Invalid;
    if (section == "Info") {
        if (key != "Version" || !ParseInteger(value, version))
            return Result::Invalid;
        return version >= 1 && version <= 3 ? Result::Accepted : Result::UnsupportedVersion;
    }
    const bool accepted = section == "Object" ? ReadObject(key, value) : ReadEffect(key, value);
    return accepted ? Result::Accepted : Result::Invalid;
}

bool MappingReader::ReadObject(const std::string& key, const std::string& value)
{
    static const std::regex object(R"(^(Pmd|Acs)(\d+)$)");
    std::smatch match;
    int slot;
    if (!std::regex_match(key, match, object) || !ParseInteger(match[2].str(), slot))
        return false;
    objects.push_back({match[1] == "Pmd", slot, value, key});
    return true;
}

bool ReadOwner(EmmEffectSection& section, const std::string& value)
{
    static const std::regex owner(R"(^((?:Pmd|Acs)\d+)(?:\[(\d+)\])?(?:@(\w+(?:\(\d+\))?))?$)");
    std::smatch match;
    if (!std::regex_match(value, match, owner))
        return false;
    section.ownerKey = match[1].str();
    section.ownerMaterialName = match[3].str();
    return !match[2].matched || ParseInteger(match[2].str(), section.ownerSubsetIndex);
}

bool MappingReader::ReadEffect(const std::string& key, const std::string& value)
{
    auto& section = sections.back();
    if (key == "Default") {
        if (preset_ || !section.isDefault())
            return false;
        section.defaultPath = value;
        return true;
    }
    if (key == "Owner")
        return ReadOwner(section, value);

    static const std::regex assignment(R"(^((?:Pmd|Acs)\d+|Obj)(?:\[(\d+)\])?(\.show)?$)");
    std::smatch match;
    if (!std::regex_match(key, match, assignment) || (match[1] == "Obj") != preset_)
        return false;
    int subset = -1;
    if (match[2].matched && !ParseInteger(match[2].str(), subset))
        return false;

    const auto [it, added] = entryIndices_.emplace(match[1].str(), section.entries.size());
    if (added)
        section.entries.emplace_back().key = it->first;
    auto& entry = section.entries[it->second];
    if (match[3].matched) {
        if (value != "true" && value != "false")
            return false;
        if (subset < 0) {
            entry.hasShow = true;
            entry.shown = value == "true";
        } else {
            entry.subsetShows[subset] = value == "true";
        }
    } else if (subset < 0) {
        entry.effectPath = value;
    } else {
        entry.subsetPaths[subset] = value;
    }
    return true;
}

bool MappingReader::Load(const char* path)
{
    if (!Read(path))
        return false;

    auto fail = [path](const std::string& reason, const std::string& section = {}) {
        std::string message = std::string("Error: failed to load file: ") + path + " ";
        if (!section.empty())
            message += "([" + section + "])";
        message += ":\n  " + reason;
        MmeLogWrite(message.c_str(), 1);
        return false;
    };
    if (!sectionNames_.count("Info"))
        return fail("section 'Info' was not found");
    if (!version)
        return fail("key 'Version' was not found", "Info");
    if (!preset_ && !sectionNames_.count("Object"))
        return fail("section 'Object' was not found");
    if (!sectionNames_.count("Effect"))
        return fail("section 'Effect' was not found");
    if (preset_)
        return sections.front().entries.size() == 1 || fail("key 'Obj' was not found", "Effect");

    for (const auto& section : sections) {
        if (section.isDefault()) {
            if (section.defaultPath.empty())
                return fail("key 'Default' was not found", section.name);
        } else {
            if (section.ownerKey.empty())
                return fail("key 'Owner' was not found", section.name);
            if (!objectKeys_.count(section.ownerKey))
                return fail("unknown object '" + section.ownerKey + "'", section.name);
        }
        // The original checks references in key order, independently of file order.
        const std::string* unknown = nullptr;
        for (const auto& entry : section.entries)
            if (!objectKeys_.count(entry.key) && (!unknown || entry.key < *unknown))
                unknown = &entry.key;
        if (unknown)
            return fail("unknown object '" + *unknown + "'", section.name);
    }
    return true;
}

std::string MappingDirectory(const char* path)
{
    char drive[_MAX_DRIVE], directory[_MAX_DIR];
    if (_splitpath_s(path, drive, sizeof(drive), directory, sizeof(directory),
                     nullptr, 0, nullptr, 0) != 0)
        return {};
    return std::string(drive) + directory;
}

std::string ResolveEffectPath(const std::string& value, const std::string& directory)
{
    if (value.empty() || value == kNone || value == "hide" || value == "main_default")
        return {};
    return JoinPath(directory, value);
}

void ReportMissingEffects(const std::set<std::string>& paths)
{
    std::string missing;
    for (const auto& path : paths)
        if (!path.empty() && _access_s(path.c_str(), 0) != 0)
            missing += "\n" + path;
    if (!missing.empty())
        MmeLogWrite((kErrMissingFx + missing).c_str(), 1);
}

void ClearAssignments(MmeAssignmentTarget target, ModelData* model)
{
    if (!target.resource) {
        model->setEffectFile({});
        model->clearSubsetEffects();
        model->clearSubsetShows();
        model->resetShown();
        MmeDropMaterialBindings(model);
        return;
    }
    target.resource->eraseObject(model->objectId());
}

// File rows are explicit even when they agree with the inherited value.
void ApplyEntry(MmeAssignmentTarget target, ModelData* model, const EmmEffectEntry& entry,
                const std::string& directory, std::set<std::string>& paths)
{
    const auto id = model->objectId();
    const auto applyPath = [&](int subset, const std::string& value) {
        const auto path = ResolveEffectPath(value, directory);
        if (!path.empty())
            paths.insert(path);
        if (target.resource)
            target.resource->effectOverrides[{id, subset}] = path.empty() ? kNone : path;
        else if (subset < 0)
            ApplyEffectToModel(model, path);
        else
            ApplySubsetEffectToModel(model, subset, path);
    };
    const auto applyShown = [&](int subset, bool shown) {
        if (target.resource)
            target.resource->shownOverrides[{id, subset}] = shown;
        else if (subset < 0)
            model->setShown(shown);
        else
            model->setSubsetShown(subset, shown);
    };

    if (!entry.effectPath.empty())
        applyPath(-1, entry.effectPath);
    if (entry.hasShow)
        applyShown(-1, entry.shown);
    for (const auto& row : entry.subsetPaths)
        if (row.first >= 0 && row.first < model->materialCount())
            applyPath(row.first, row.second);
    for (const auto& row : entry.subsetShows)
        if (row.first >= 0 && row.first < model->materialCount())
            applyShown(row.first, row.second);
}

EmmEffectEntry CaptureEntry(MmeAssignmentTarget target, ModelData* model,
                            const std::string& key, const std::string& directory = {})
{
    EmmEffectEntry entry;
    entry.key = key;
    if (!model) {
        entry.effectPath = kNone;
        return entry;
    }

    const auto savedPath = [&](const std::string& value) -> std::string {
        const auto path = ResolveEffectPath(value, directory);
        if (path.empty())
            return kNone;
        const auto absolute = AbsPathCopy(path);
        // A preset travels with its effects. Scene files retain absolute paths.
        char relative[MAX_PATH]{};
        if (!directory.empty() && PathRelativePathToA(relative, directory.c_str(),
                FILE_ATTRIBUTE_DIRECTORY, absolute.c_str(), FILE_ATTRIBUTE_NORMAL))
            return std::strncmp(relative, ".\\", 2) == 0 ? relative + 2 : relative;
        return absolute;
    };
    const auto id = model->objectId();
    entry.shown = target.shown(model);
    entry.hasShow = model->shownRecorded();
    if (target.resource) {
        const auto& res = *target.resource;
        const auto* rule = MmeFindDefaultEffectRow(res.defaultEffectMap, model, target.owner);
        entry.hasShow = res.shownOverrides.count({id, -1}) || (rule && rule->second == "hide");
    }
    if (model->renderClass() == kSasOrderStandard || key == "Obj")
        entry.effectPath = savedPath(target.effectPath(model));
    if (model->renderClass() != kSasOrderStandard)
        return entry;

    if (target.resource) {
        const auto& res = *target.resource;
        for (int n = 0; n < model->materialCount(); ++n) {
            if (res.effectOverrides.count({id, n}))
                entry.subsetPaths[n] = savedPath(target.effectPath(model, n));
            const auto show = res.shownOverrides.find({id, n});
            if (show != res.shownOverrides.end())
                entry.subsetShows[n] = show->second;
        }
    } else {
        for (const auto& row : model->subsetEffects())
            if (row.first >= 0 && row.first < model->materialCount())
                entry.subsetPaths[row.first] = savedPath(row.second);
        for (const auto& row : model->subsetShows())
            if (row.first >= 0 && row.first < model->materialCount())
                entry.subsetShows.insert(row);
    }
    return entry;
}

void ApplyOwnerSections(const std::vector<EmmEffectSection> &sections,
                        const std::map<std::string, ModelData*>& byKey,
                        const std::string& directory, std::set<std::string>& paths)
{
    struct OwnerTarget
    {
        ModelData *model;
        SasResource *resource;
        unsigned turn;
    };
    std::map<std::string, OwnerTarget> owners;
    std::set<const EmmEffectSection *> applied;
    bool progressed;
    do
    {
        progressed = false;
        for (const auto &section : sections)
        {
            if (section.isDefault())
                continue;
            if (applied.count(&section))
                continue;
            const auto owner = byKey.find(section.ownerKey);
            if (owner == byKey.end() || !owner->second)
                continue;
            MaterialBinding *binding = nullptr;
            if (section.ownerMaterialName.empty())
            {
                binding = g_context->effects.find({0, owner->second, section.ownerSubsetIndex}, true);
            }
            else
            {
                const auto parent = owners.find(section.ownerMaterialName);
                if (parent == owners.end())
                    continue;
                binding = MmeResolveTurnEffectBinding(parent->second.turn, *parent->second.resource,
                                                      parent->second.model, owner->second,
                                                      section.ownerSubsetIndex);
            }
            if (!binding || !binding->sas)
                continue;
            for (auto &resource : binding->sas->resources)
            {
                if (resource.semanticId != kSasOffScreenRenderTarget || resource.name != section.baseName)
                    continue;
                const unsigned turn = g_context->effects.turnId(*binding, resource.name);
                owners[section.name.substr(7)] = {owner->second, &resource, turn};
                applied.insert(&section);
                progressed = true;
                for (const auto &entry : section.entries)
                {
                    const auto object = byKey.find(entry.key);
                    if (object == byKey.end() || !object->second)
                        continue;
                    ApplyEntry({owner->second, &resource}, object->second, entry, directory, paths);
                }
            }
        }
    } while (progressed);
}

std::vector<EmmEffectSection> CollectOwnerSections(const std::vector<SceneObject>& rows)
{
    // RVA 30590 walks assignment-owned offscreen resources recursively;
    // their paths and visibility are scoped to the declaring assignment.
    std::vector<EmmEffectSection> ownerSections;
    std::map<std::string, unsigned> nameCounts;
    if (!g_context)
        return ownerSections;
    std::set<unsigned> visitedTurns;
    const auto collect = [&](const auto &self, unsigned turnId, const std::string &parent) -> void {
        if (!visitedTurns.insert(turnId).second)
            return;
        for (const auto& owner : rows)
        {
            if (!owner.model)
                continue;
            for (int subset = -1; subset < owner.model->materialCount(); ++subset)
            {
                auto* binding = g_context->effects.find({turnId, owner.model, subset});
                if (!binding || !binding->sas)
                    continue;
                std::map<std::string, SasResource *> resources;
                for (auto &resource : binding->sas->resources)
                    if (resource.semanticId == kSasOffScreenRenderTarget)
                        resources[resource.name] = &resource;
                for (const auto &named : resources)
                {
                    auto &resource = *named.second;
                    EmmEffectSection section;
                    section.baseName = resource.name;
                    const auto count = nameCounts[resource.name]++;
                    const auto label = resource.name + (count ? "(" + std::to_string(count) + ")" : "");
                    section.name = "Effect@" + label;
                    section.ownerKey = owner.key();
                    section.ownerSubsetIndex = subset;
                    section.ownerMaterialName = parent;
                    const auto turn = binding->offscreenTurns.find(resource.name);
                    for (const auto &row : rows)
                    {
                        if (!row.model)
                            continue;
                        section.entries.push_back(CaptureEntry({owner.model, &resource},
                                                               row.model, row.key()));
                    }
                    ownerSections.push_back(std::move(section));
                    if (turn != binding->offscreenTurns.end() && turn->second)
                        self(self, turn->second, label);
                }
            }
        }
    };
    collect(collect, 0, std::string());
    return ownerSections;
}

std::string SubsetKey(const std::string& key, int index)
{
    return key + "[" + std::to_string(index) + "]";
}

void WriteEntry(IniFile::Section& section, const std::string& key, const EmmEffectEntry& entry)
{
    if (!entry.effectPath.empty())
        section.Add(key, entry.effectPath);
    if (entry.hasShow)
        section.Add(key + ".show", entry.shown ? "true" : "false");

    // Merge sparse path and visibility rows by material, path first on ties.
    auto path = entry.subsetPaths.lower_bound(0);
    auto show = entry.subsetShows.lower_bound(0);
    while (path != entry.subsetPaths.end() || show != entry.subsetShows.end()) {
        if (show == entry.subsetShows.end() ||
            (path != entry.subsetPaths.end() && path->first <= show->first)) {
            section.Add(SubsetKey(key, path->first), path->second);
            ++path;
        } else {
            section.Add(SubsetKey(key, show->first) + ".show", show->second ? "true" : "false");
            ++show;
        }
    }
}

} // namespace

bool EmmFile::Load(const char* path)
{
    MappingReader parsed(MappingFile::Scene);
    if (!parsed.Load(path))
        return false;
    version_ = parsed.version;
    objectRecords_ = std::move(parsed.objects);
    effectSections_ = std::move(parsed.sections);
    return true;
}

const std::string& EmmFile::defaultEffect() const
{
    for (const auto& section : effectSections_)
        if (section.isDefault())
            return section.defaultPath;
    static const std::string empty;
    return empty;
}

EmmEffectSection& EmmFile::MainSection()
{
    for (auto& section : effectSections_)
        if (section.isDefault())
            return section;
    auto& section = *effectSections_.emplace(effectSections_.begin());
    section.name = "Effect";
    return section;
}

void EmmFile::SetOwnerSections(const std::vector<EmmEffectSection>& sections)
{
    std::vector<EmmEffectSection> updated{MainSection()};
    for (const auto& section : sections)
        if (!section.isDefault())
            updated.push_back(section);
    effectSections_ = std::move(updated);
}

bool EmmFile::Save(const char* path) const
{
    IniFile file;
    file.AddSection("Info").Add("Version", "3");
    auto& objects = file.AddSection("Object");
    for (const auto& object : objectRecords_)
        objects.Add(object.key.empty() ? KeyName(object.isModel, object.slot) : object.key,
                    object.objectPath);

    auto& main = file.AddSection("Effect");
    const auto& fallback = defaultEffect();
    main.Add("Default", fallback.empty() ? kNone : fallback);
    for (const auto& section : effectSections_) {
        if (!section.isDefault())
            continue;
        for (const auto& entry : section.entries)
            WriteEntry(main, entry.key, entry);
    }

    for (const auto& section : effectSections_) {
        if (section.isDefault())
            continue;
        auto& target = file.AddSection(section.name);
        auto owner = section.ownerKey;
        if (section.ownerSubsetIndex >= 0)
            owner = SubsetKey(owner, section.ownerSubsetIndex);
        if (!section.ownerMaterialName.empty())
            owner += "@" + section.ownerMaterialName;
        target.Add("Owner", owner);
        for (const auto& entry : section.entries)
            WriteEntry(target, entry.key, entry);
    }
    return file.Save(path);
}

bool EmdFile::Load(const char* path)
{
    MappingReader parsed(MappingFile::Object);
    if (!parsed.Load(path))
        return false;
    version_ = parsed.version;
    SetEntry(parsed.sections.front().entries.front());
    return true;
}

bool EmdFile::Save(const char* path) const
{
    IniFile file;
    file.AddSection("Info").Add("Version", "3");
    WriteEntry(file.AddSection("Effect"), "Obj", entry_);
    return file.Save(path);
}

const std::string& MmeEmmDefaultEffect()
{
    return DefaultEffectRef();
}

void MmeEmmSetDefaultEffect(const std::string& path)
{
    DefaultEffectRef() = path;
}

void MmeEmmSetSubsetShown(ModelData* model, int subsetIndex, bool shown)
{
    if (model && subsetIndex >= 0)
        model->setSubsetShown(subsetIndex, shown);
}

bool MmeEmmSubsetShowRecorded(const ModelData* model, int subsetIndex, bool* shown)
{
    if (!model || !shown || subsetIndex < 0)
        return false;
    const auto it = model->subsetShows().find(subsetIndex);
    if (it == model->subsetShows().end())
        return false;
    *shown = it->second;
    return true;
}

bool MmeEmmEffectiveSubsetShown(const ModelData* model, int subsetIndex)
{
    bool shown;
    return MmeEmmSubsetShowRecorded(model, subsetIndex, &shown) ? shown : !model || model->shown();
}

void MmeEmmClearSubsetShows(ModelData* model)
{
    if (model)
        model->clearSubsetShows();
}

const std::string& MmeAssignmentTarget::effectPath(ModelData* model, int subset) const
{
    static const std::string empty;
    if (!model)
        return empty;
    if (resource) {
        const auto* value = MmeOffscreenEffectValue(*resource, model, owner, subset);
        if (!value || *value == kNone || *value == "hide")
            return empty;
        if (*value != "main_default")
            return *value;
    }
    const auto it = model->subsetEffects().find(subset);
    return it != model->subsetEffects().end() ? it->second : model->effectFile();
}

bool MmeAssignmentTarget::shown(ModelData* model, int subset) const
{
    return resource ? MmeOffscreenObjectShown(*resource, model, owner, subset)
                    : MmeEmmEffectiveSubsetShown(model, subset);
}

void MmeAssignmentTarget::setShown(ModelData* model, int subset, bool value) const
{
    if (!model)
        return;
    const bool inherit = subset >= 0 && value == shown(model);
    if (resource) {
        auto& rows = resource->shownOverrides;
        if (inherit)
            rows.erase({model->objectId(), subset});
        else
            rows[{model->objectId(), subset}] = value;
    } else if (subset < 0) {
        model->setShown(value);
    } else if (inherit) {
        model->resetSubsetShown(subset);
    } else {
        model->setSubsetShown(subset, value);
    }
}

void MmeAssignmentTarget::assign(ModelData* model, int subset, const std::string& path) const
{
    if (!model) {
        if (!resource)
            MmeEmmSetDefaultEffect(path);
        return;
    }
    if (subset >= 0 && path == effectPath(model, subset)) {
        reset(model, subset);
        return;
    }

    if (resource)
        resource->effectOverrides[{model->objectId(), subset}] = path.empty() ? kNone : path;
    else if (subset >= 0)
        ApplySubsetEffectToModel(model, subset, path);
    else
        ApplyEffectToModel(model, path);
    setShown(model, subset, true);
}

void MmeAssignmentTarget::reset(ModelData* model, int subset) const
{
    if (!model)
        return;
    if (resource) {
        resource->effectOverrides.erase({model->objectId(), subset});
        resource->shownOverrides.erase({model->objectId(), subset});
    } else if (subset >= 0) {
        model->resetSubsetEffect(subset);
        model->resetSubsetShown(subset);
        MmeDropMainBinding(model, subset);
    } else {
        model->resetShown();
        ApplyEffectToModel(model, MmeFindEffectFileForModel(model));
    }
}

// Keep editable rows, never effect instances or D3D resources. The dialog
// can stay open through a source reload, model removal or a new render plan.
struct MmeAssignmentSnapshot {
    struct Object {
        std::string effect;
        std::map<int, std::string> materials;
        std::map<std::string, std::string> named;
        std::optional<bool> shown;
        std::map<int, bool> visibility;
    };
    struct Target {
        unsigned parent;
        unsigned long long owner;
        int subset;
        std::string effect;
        std::map<std::string, unsigned> turns;
        std::map<std::string, OffscreenOverrides> overrides;
    };
    std::string defaultEffect;
    std::map<unsigned long long, Object> objects;
    std::vector<Target> targets;
};

std::shared_ptr<MmeAssignmentSnapshot> MmeCaptureAssignments()
{
    auto snapshot = std::make_shared<MmeAssignmentSnapshot>();
    snapshot->defaultEffect = MmeEmmDefaultEffect();
    if (!g_context)
        return snapshot;
    for (const auto& model : g_context->models()) {
        auto& row = snapshot->objects[model->objectId()];
        row.effect = model->effectFile();
        row.materials = model->subsetEffects();
        row.named = model->subsetEffectsByName();
        if (model->shownRecorded())
            row.shown = model->shown();
        row.visibility = model->subsetShows();
    }

    for (const auto& [key, binding] : g_context->effects.bindings()) {
        auto rows = binding->pendingOverrides;
        if (binding->sas) {
            for (const auto& resource : binding->sas->resources)
                if (resource.semanticId == kSasOffScreenRenderTarget)
                    rows[resource.name] = resource;
        }
        if (!rows.empty())
            snapshot->targets.push_back({key.turnId, key.model->objectId(), key.subset,
                                         binding->effectPath, binding->offscreenTurns, std::move(rows)});
    }
    return snapshot;
}

void MmeForgetAssignments(MmeAssignmentSnapshot& snapshot, unsigned long long id)
{
    snapshot.objects.erase(id);
    std::set<unsigned> retired;
    auto& targets = snapshot.targets;
    targets.erase(std::remove_if(targets.begin(), targets.end(), [&](auto& target) {
        if (target.owner == id || retired.count(target.parent)) {
            for (const auto& turn : target.turns)
                retired.insert(turn.second);
            return true;
        }
        for (auto& resource : target.overrides)
            resource.second.eraseObject(id);
        return false;
    }), targets.end());
}

void MmeRestoreAssignments(const MmeAssignmentSnapshot& snapshot)
{
    MmeEmmSetDefaultEffect(snapshot.defaultEffect);
    if (!g_context)
        return;

    std::map<unsigned long long, ModelData*> models;
    for (const auto& item : g_context->models()) {
        auto* model = item.get();
        const auto it = snapshot.objects.find(model->objectId());
        if (it == snapshot.objects.end())
            continue;
        models.emplace(it->first, model);
        const auto& row = it->second;
        if (model->effectFile() != row.effect)
            ApplyEffectToModel(model, row.effect);
        if (model->subsetEffects() != row.materials || model->subsetEffectsByName() != row.named) {
            const auto previous = model->subsetEffects();
            for (const auto& material : previous)
                if (!row.materials.count(material.first))
                    MmeDropMainBinding(model, material.first);
            model->clearSubsetEffects();
            for (const auto& material : row.materials) {
                const auto old = previous.find(material.first);
                if (old != previous.end() && old->second == material.second)
                    model->setSubsetEffect(material.first, material.second);
                else
                    ApplySubsetEffectToModel(model, material.first, material.second);
            }
            for (const auto& material : row.named)
                model->setSubsetEffectByName(material.first, material.second);
        }
        if (row.shown)
            model->setShown(*row.shown);
        else
            model->resetShown();
        model->clearSubsetShows();
        for (const auto& show : row.visibility)
            model->setSubsetShown(show.first, show.second);
    }

    // Binding keys are ordered by parent turn. A child is resolved only
    // after restoring the resource that originally assigned its effect.
    std::map<unsigned, MmeAssignmentTarget> parents;
    for (const auto& row : snapshot.targets) {
        const auto owner = models.find(row.owner);
        if (owner == models.end())
            continue;
        auto* model = owner->second;
        auto* binding = g_context->effects.find({row.parent, model, row.subset});
        if (row.parent && (!binding || binding->effectPath != row.effect)) {
            const auto parent = parents.find(row.parent);
            if (parent == parents.end())
                continue;
            const auto& target = parent->second;
            binding = MmeResolveTurnEffectBinding(row.parent, *target.resource, target.owner,
                                                  model, row.subset);
        }
        if (!binding || binding->effectPath != row.effect)
            continue;
        for (const auto& turn : row.turns)
            binding->offscreenTurns[turn.first] = turn.second;
        if (!binding->sas) {
            binding->pendingOverrides = row.overrides;
            continue;
        }
        for (auto& resource : binding->sas->resources) {
            if (resource.semanticId != kSasOffScreenRenderTarget)
                continue;
            const auto saved = row.overrides.find(resource.name);
            if (saved != row.overrides.end())
                static_cast<OffscreenOverrides&>(resource) = saved->second;
            const auto turn = row.turns.find(resource.name);
            if (turn != row.turns.end())
                parents[turn->second] = {model, &resource};
        }
    }
}

bool MmeEmmLoad(const char* path)
{
    EmmFile emm;
    if (!emm.Load(path)) {
        return false;
    }

    const auto emmDir = MappingDirectory(path);
    MmeEmmSetDefaultEffect(ResolveEffectPath(emm.defaultEffect(), emmDir));

    MmeContext* ctx = g_context;
    if (ctx == nullptr) {
        return true;
    }

    for (const auto& model : ctx->models())
        ClearAssignments({}, model.get());

    // --- live objects (the host enumeration FUN_18002E8D0 walks) -----------
    const auto live = SceneObjects();
    std::vector<EmmObjectRecord> records = emm.objectRecords();
    std::stable_sort(records.begin(), records.end(),
                     [](const EmmObjectRecord& a, const EmmObjectRecord& b) {
                         return a.slot < b.slot;
                     });

    std::map<std::string, ModelData*> byKey;
    std::vector<const SceneObject*> unmatched;
    // Original 2E8D0 / x86 2B970 consumes each record once. Finish the
    // exact-path walk for all objects before trying file-name-only matches;
    // otherwise duplicate files overwrite one key or steal a later exact match.
    std::vector<int> matches(live.size(), -1);
    std::vector<bool> claimed(records.size(), false);
    for (int pass = 0; pass < 2; ++pass) {
        for (size_t i = 0; i < live.size(); ++i) {
            if (matches[i] >= 0 || live[i].model == nullptr)
                continue;
            for (size_t r = 0; r < records.size(); ++r) {
                if (claimed[r] || records[r].isModel != live[i].isModel)
                    continue;
                const bool same = pass == 0
                    ? ObjectPathMatches(records[r].objectPath, live[i].path, emmDir)
                    : _stricmp(FileNameOf(records[r].objectPath).c_str(),
                               FileNameOf(live[i].path).c_str()) == 0;
                if (same) {
                    matches[i] = static_cast<int>(r);
                    claimed[r] = true;
                    break;
                }
            }
        }
    }
    for (size_t i = 0; i < live.size(); ++i) {
        if (matches[i] >= 0) {
            const EmmObjectRecord& record = records[matches[i]];
            byKey[record.key] = live[i].model;
        } else {
            unmatched.push_back(&live[i]);
        }
    }

    // [0x1800B4D30] MessageBoxA(0x40): <emm path>\n + header + "\n  <name>".
    if (!unmatched.empty()) {
        std::string list;
        for (size_t i = 0; i < unmatched.size(); ++i) {
            list += "\n  ";
            list += FileNameOf(unmatched[i]->path);
        }
        MmeLogWrite((std::string(path) + "\n" + kErrFailedMapping + list).c_str(), 1);
    }

    // Apply base assignments first, then resolve owner-scoped rows against
    std::set<std::string> assignedPaths;
    const auto& sections = emm.effectSections();
    std::map<ModelData*, const EmmEffectEntry*> mainEntries;
    for (const auto& section : sections) {
        if (!section.isDefault())
            continue;
        for (const auto& entry : section.entries) {
            const auto it = byKey.find(entry.key);
            if (it != byKey.end())
                mainEntries[it->second] = &entry;
        }
    }
    for (const auto& object : live) {
        auto* model = object.model;
        if (!model)
            continue;
        const auto it = mainEntries.find(model);
        if (it == mainEntries.end() || it->second->effectPath.empty())
            ApplyEffectToModel(model, MmeFindEffectFileForModel(model));
        if (it != mainEntries.end())
            ApplyEntry({}, model, *it->second, emmDir, assignedPaths);
    }
    ApplyOwnerSections(sections, byKey, emmDir, assignedPaths);
    ReportMissingEffects(assignedPaths);
    return true;
}

bool MmeEmmSave(const char* path)
{
    const auto rows = SceneObjects();
    std::vector<EmmObjectRecord> objects;
    std::vector<EmmEffectEntry> entries;
    objects.reserve(rows.size());
    entries.reserve(rows.size());
    for (const auto& row : rows) {
        objects.push_back({row.isModel, row.order(), AbsPathCopy(row.path), row.key()});
        entries.push_back(CaptureEntry({}, row.model, row.key()));
    }
    EmmFile emm;
    emm.SetObjectRecords(objects);

    const std::string& def = DefaultEffectRef();
    emm.SetDefaultEffect(def.empty() ? kNone : AbsPathCopy(def));
    emm.SetDefaultEntries(entries);
    emm.SetOwnerSections(CollectOwnerSections(rows));
    return emm.Save(path);
}

bool MmeEmdLoad(const char* path, const std::vector<ModelData*>& targets,
                MmeAssignmentTarget target)
{
    EmdFile emd;
    if (!emd.Load(path))
        return false;

    const auto directory = MappingDirectory(path);
    std::set<std::string> assignedPaths;
    for (auto* model : targets) {
        if (!model)
            continue;
        ClearAssignments(target, model);
        ApplyEntry(target, model, emd.entry(), directory, assignedPaths);
    }
    ReportMissingEffects(assignedPaths);
    return true;
}

bool MmeEmdSave(const char* path, ModelData* model, MmeAssignmentTarget target)
{
    if (!model || !path)
        return false;
    EmdFile emd;
    emd.SetEntry(CaptureEntry(target, model, "Obj", MappingDirectory(path)));
    return emd.Save(path);
}

void MmeBindDiscoveredEffect(ModelData* model)
{
    // An EMM assignment (including an explicit "none") takes precedence.
    // Binding just the base effect also preserves any per-material overrides.
    if (!model->effectFile().empty() && !MmeActiveModelBinding(model))
        ApplyEffectToModel(model, model->effectFile());
}

bool MmeAssignEffect(unsigned long long objectId, int subsetIndex, const std::string& path)
{
    auto* model = g_context ? g_context->findModel(objectId) : nullptr;
    if (!model)
        return false;
    if (subsetIndex >= 0) {
        ApplySubsetEffectToModel(model, subsetIndex, path);
        return true;
    } else {
        model->clearSubsetEffects();
        MmeDropMaterialBindings(model);
    }
    ApplyEffectToModel(model, path);
    return true;
}

// --- [FUN_18002DEF0 / sub_18000B880] Re-resolve bindings during hot reload ----------------------
// See the general comment in emm_manager.h: these entry points never modify assignment maps (effectFile /
// subsetEffects / show records); they rebuild binding references to cache entries from current assignments.

namespace {

template<class Visit>
void VisitEffectAssignments(const std::string& path, Visit visit)
{
    if (!g_context)
        return;
    for (const auto& item : g_context->models()) {
        auto* model = item.get();
        const auto match = [&](int subset, const std::string& file) {
            if (!file.empty() && (path.empty() || path == file))
                visit(model, subset, file);
        };
        match(-1, model->effectFile());
        for (const auto& row : model->subsetEffects())
            match(row.first, row.second);
    }
}

// [0x18000ba10-0x18000bbcf] Shared assignment/reload failure reporting.
// The working-map path survives; only the failed binding loses its effect.
// A model-specific selection failure must not evict a compatible cached source.
void ReportEffectLoadFailure(const std::string& effectPath,
                         const std::shared_ptr<LoadedEffect>& loaded)
{
    if (loaded == nullptr) {
        return;
    }
    // [0x18000ba10] First part: original errorText + one "\n" (blank-line separator).
    MmeLogWrite((loaded->errorText + "\n").c_str(), 0);
    // [0x18000ba43] Unload the failed entry before assembling the dialog text.
    MmeEngineUnloadEffectFile(effectPath, loaded);
    // [0x18000ba52-0x18000ba74] ExpGetEnglishMode (fallback byte_1800D99DD=0,
    // Japanese) selects the prefix; text = prefix + path + "\n\n" + errorText.
    const char* prefix = MmeIsEnglishUiMode()
        ? "Failed to load effect file:"   // 0x1800b3b18 (EN)
        // unk_1800B3AE8, Shift-JIS "Failed to load effect file:"
        : "\x83\x47\x83\x74\x83\x46\x83\x4E\x83\x67\x83\x74"
          "\x83\x40\x83\x43\x83\x8B\x82\xCC\x93\xC7\x82\xDD"
          "\x8D\x9E\x82\xDD\x82\xC9\x8E\xB8\x94\x73\x82\xB5"
          "\x82\xDC\x82\xB5\x82\xBD\x3A";
    std::string message = prefix;
    message += effectPath;
    message += "\n\n";
    message += loaded->errorText;
    MmeLogWrite(message.c_str(), 1);   // dedup + MessageBoxA (FUN_180009080 flag)
}

void LogDoneOnce(const std::shared_ptr<LoadedEffect>& loaded)
{
    if (loaded != nullptr && !loaded->doneLogged) {
        loaded->doneLogged = true;
        MmeLogWrite("done.\n\n", 0);
    }
}

} // namespace

void MmeReleaseEffectBindings(const std::string& path)
{
    VisitEffectAssignments(path, [](ModelData* model, int subset, const std::string& file) {
        MmeEnsureMaterialBinding(0, model, subset, nullptr, file, nullptr);
    });
}

bool MmeRebindEffectAssignments(const std::string& path)
{
    bool any = false;
    VisitEffectAssignments(path, [&](ModelData* model, int subset, const std::string& file) {
        if (LoadAssignment(model, subset, file, true))
            any = true;
    });
    return any;
}

bool MmeAnyEffectBindingForPath(const std::string& path)
{
    if (!g_context)
        return false;
    for (const auto& entry : g_context->effects.bindings()) {
        const auto& binding = *entry.second;
        if (binding.effect && binding.effectPath == path)
            return true;
    }
    return false;
}

std::string MmeFindEffectFileForModel(ModelData* model)
{
    // MMEffect.txt lines 20-38: (1) same-name .fx, (2) "[<fx>]" embedded name,
    // (3) the EMM "(default)" row. No logging here - the "AutoLoading: " log
    // belongs to the EMM autoload (MmeAutoLoadEmmForPmm, FUN_1800570D0).
    if (model == nullptr || model->filename() == nullptr) {
        return std::string();
    }
    const std::string filename = model->filename();

    char drive[3] = { 0 };
    char dir[0x100] = { 0 };
    char base[0x100] = { 0 };
    char ext[0x40] = { 0 };
    if (_splitpath_s(filename.c_str(), drive, sizeof(drive), dir, sizeof(dir),
                     base, sizeof(base), ext, sizeof(ext)) != 0) {
        return std::string();
    }

    // (1) <dir><base>.fx beside the model file.
    char candidate[0x104];
    if (_makepath_s(candidate, sizeof(candidate), drive, dir, base, ".fx") == 0 &&
        _access_s(candidate, 4) == 0) {
        return std::string(candidate);
    }

    // (2) the embedded convention: "<name>[<fx>].<ext>" -> <dir><fx>.
    const std::string baseName(base);
    size_t open = baseName.find('[');
    if (open != std::string::npos) {
        size_t close = baseName.find(']', open);
        if (close != std::string::npos && close > open + 1) {
            std::string embedded = baseName.substr(open + 1, close - open - 1);
            if (_makepath_s(candidate, sizeof(candidate), drive, dir,
                            embedded.c_str(), nullptr) == 0 &&
                _access_s(candidate, 4) == 0) {
                return std::string(candidate);
            }
        }
    }

    // (3) the EMM default row (only when the file exists; "" = none).
    const std::string& fallback = DefaultEffectRef();
    if (!fallback.empty() && _access_s(fallback.c_str(), 4) == 0) {
        return fallback;
    }
    return std::string();
}

void MmeAutoSaveEmmForPmm(const wchar_t* pmmPath)
{
    if (g_emmAutoSave == 0 || pmmPath == nullptr) {
        return;
    }
    std::string pmmAnsi = MmeWideToAnsi(pmmPath);
    if (pmmAnsi == "(invalid)") {
        return;   // the "(invalid)" marker: nothing to save [big-C 70427-70435]
    }
    std::string emmPath;
    if (!MmeBuildEmmPathForPmm(pmmAnsi.c_str(), &emmPath)) {
        return;
    }
    MmeEmmSave(emmPath.c_str());
}

void MmeAutoLoadEmmForPmm(const char* pmmAnsi)
{
    // [0x1800570D0] FUN_1800570D0: splitpath/makepath "<dir>\<name>.emm";
    // when it exists: log "AutoLoading: <emm>\n\n" and load via FUN_180042F60.
    if (pmmAnsi == nullptr) {
        return;
    }
    std::string emmPath;
    if (!MmeBuildEmmPathForPmm(pmmAnsi, &emmPath)) {
        return;
    }
    if (_access_s(emmPath.c_str(), 4) != 0) {
        return;
    }
    MmeLogWrite(("AutoLoading: " + emmPath + "\n\n").c_str(), 0);
    MmeEmmLoad(emmPath.c_str());
}

bool MmeBuildEmmPathForPmm(const char* pmmAnsi, std::string* out)
{
    if (pmmAnsi == nullptr || out == nullptr) {
        return false;
    }
    char drive[3] = { 0 };
    char dir[0x100] = { 0 };
    char base[0x100] = { 0 };
    if (_splitpath_s(pmmAnsi, drive, sizeof(drive), dir, sizeof(dir),
                     base, sizeof(base), nullptr, 0) != 0) {
        return false;
    }
    char emmPath[0x104];
    if (_makepath_s(emmPath, sizeof(emmPath), drive, dir, base, ".emm") != 0) {
        return false;
    }
    *out = emmPath;
    return true;
}

} // namespace mme
