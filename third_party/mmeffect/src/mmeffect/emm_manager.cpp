// emm_manager.cpp - see emm_manager.h for the byte-verified format contract.
#include "emm_manager.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <io.h>
#include <map>
#include <memory>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "effect_engine.h"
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

// --- Generic IniFile line scanner (FUN_180047BD0; see ini_file.cpp) --------
const unsigned char kUtf8Bom[3] = { 0xEF, 0xBB, 0xBF };   // [0x1800B52E8]

const char kErrOpen[]   = "Error: failed to open file ";
const char kErrLoad[]   = "Error: failed to load file: ";
const char kErrFileFmt[] =
    "MikuMikuEffect ver.0.37 cannot support this file format:\n";
const char kErrEmmFmt[] =
    "MikuMikuEffect ver.0.37 cannot support this EMM file format:\n";
const char kErrFailedMapping[] =
    "Failed to load effect mapping for the following objects:\n";  // [0x1800B4D30]
const char kErrMissingFx[] =
    "The following effect files do not exist:\n";                  // [0x1800B4DA0]
const char kNone[] = "none";                                       // [0x1800B3AB8]

std::string TrimCopy(const std::string& s)
{
    // regex "^\s+|\s+$" [0x1800B52A8]
    size_t b = 0;
    size_t e = s.size();
    while (b < e && isspace(static_cast<unsigned char>(s[b]))) {
        ++b;
    }
    while (e > b && isspace(static_cast<unsigned char>(s[e - 1]))) {
        --e;
    }
    return s.substr(b, e - b);
}

std::string StripComment(const std::string& s)
{
    // regex "[;#].*$" [0x1800B52A0]
    size_t cut = s.find_first_of(";#");
    if (cut == std::string::npos) {
        return s;
    }
    return s.substr(0, cut);
}

// regex "^\[([^\[\]]+)\]$" [0x1800B52B8]
bool MatchSectionHeader(const std::string& text, std::string* name)
{
    if (text.size() < 2 || text[0] != '[' || text[text.size() - 1] != ']') {
        return false;
    }
    for (size_t i = 1; i + 1 < text.size(); ++i) {
        if (text[i] == '[' || text[i] == ']') {
            return false;
        }
    }
    *name = text.substr(1, text.size() - 2);
    return true;
}

// regex "^([^=\s]+)\s*=\s*(.*)$" [0x1800B52D0]
bool MatchKeyValuePair(const std::string& text, std::string* key, std::string* value)
{
    size_t eq = text.find('=');
    if (eq == std::string::npos) {
        return false;
    }
    std::string k = TrimCopy(text.substr(0, eq));
    if (k.empty() || k.find_first_of(" \t") != std::string::npos) {
        return false;
    }
    *key = k;
    *value = TrimCopy(text.substr(eq + 1));
    return true;
}

// --- boost::lexical_cast<int> (sub_180051450): optional sign, >=1 digit,
// full consume, no overflow. Anything else "throws" (= returns false).
bool LexicalCastInt(const std::string& s, int* out)
{
    if (s.empty()) {
        return false;
    }
    size_t i = 0;
    bool negative = false;
    if (s[0] == '-' || s[0] == '+') {
        negative = (s[0] == '-');
        i = 1;
    }
    if (i >= s.size()) {
        return false;
    }
    long long value = 0;
    for (; i < s.size(); ++i) {
        if (!isdigit(static_cast<unsigned char>(s[i]))) {
            return false;
        }
        value = value * 10 + (s[i] - '0');
        if (value > 0x7FFFFFFFLL) {
            return false;
        }
    }
    if (negative) {
        value = -value;
    }
    *out = static_cast<int>(value);
    return true;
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
    char buf[32];
    sprintf_s(buf, sizeof(buf), "%s%d", isModel ? "Pmd" : "Acs", slot);
    return std::string(buf);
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

    int order() const { return model ? model->passPlanScratch().renderOrder : 0; }
    std::string key() const { return KeyName(isModel, order()); }
};

// Both duplicate-file matching and EMM numbering follow the host's draw order.
std::vector<SceneObject> SceneObjects()
{
    std::vector<SceneObject> objects;
    if (!g_context)
        return objects;
    const auto& registry = g_context->modelRegistry;
    const auto append = [&](bool isModel, unsigned long long id, const char* file) {
        const auto it = registry.find(id);
        objects.push_back({isModel, it == registry.end() ? nullptr : it->second, file ? file : ""});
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

// Apply one assignment to a live model: record it in ModelData and load the
// effect through the engine (the load logs "Loading effect file: ...").
void ApplyEffectToModel(ModelData* model, const std::string& effectPath)
{
    if (model == nullptr) {
        return;
    }
    model->setEffectFile(effectPath);
    if (effectPath.empty()) {
        MmeDropMainBinding(model, -1);
        return;
    }
    // Native 0x18002CC4C..0x18002CC61 releases the previous binding before
    // loading its replacement. 0x18002D0F6..0x18002D10F returns on failure
    // without erasing the working-map path.
    MmeEnsureMaterialBinding(0, model, -1, nullptr, effectPath, nullptr);
    MmeContext* ctx = g_context;
    IDirect3DDevice9* device = ctx != nullptr ? ctx->device : nullptr;
    std::shared_ptr<LoadedEffect> loaded = MmeEngineLoadEffectFile(device, effectPath, model->materialCount());
    if (loaded != nullptr && loaded->effect == nullptr && !loaded->errorText.empty()) {
        ReportEffectLoadFailure(effectPath, loaded);
        return;
    }
    // Eager binding build (the original's FUN_18002ca80 runs at ASSIGNMENT
    // time, not first draw): a scene-class effect writes its scriptClass/
    // scriptOrder into the ModelData now, so a carrier that never draws as a
    // plain object (hidden helper accessories like ray.x after a PMM load)
    // still enters passPlanA/B and drives the repeat.
    if (loaded != nullptr && loaded->effect != nullptr) {
        MmeResolveModelEffectBinding(model);
        // [0x18000bc10-0x18000bc53] "done.\n\n" (0x1800B3AE0) closes a fresh
        // load/reload of this file: v11 is set only when this round actually
        // ran the loader, so a stamp-unchanged (cache-hit) apply stays silent.
        if (!loaded->doneLogged) {
            loaded->doneLogged = true;
            MmeLogWrite("done.\n\n", 0);
        }
    }
}

// An explicit [n]=none selects the standard shader for that material. It is
// distinct from an absent row, which inherits the whole-object assignment.
void ApplySubsetEffectToModel(ModelData* model, int subsetIndex, const std::string& rawPath)
{
    const std::string effectPath = rawPath == kNone ? std::string() : rawPath;
    model->setSubsetEffect(subsetIndex, effectPath);
    MmeEnsureMaterialBinding(0, model, subsetIndex, nullptr, effectPath, nullptr);
    if (!effectPath.empty()) {
        auto loaded = MmeEngineLoadEffectFile(g_context ? g_context->device : nullptr,
                                              effectPath, model->materialCount());
        if (!loaded || !loaded->effect) {
            if (loaded && !loaded->errorText.empty()) ReportEffectLoadFailure(effectPath, loaded);
            return;
        }
    }
    MmeResolveSubsetEffectBinding(model, subsetIndex, effectPath);
}

// --- EmmFile parse state (the EmmFile virtuals, file-local) -----------------

struct ParsedEmm {
    int version = 0;
    bool versionParsed = false;
    bool errorReported = false;
    std::vector<std::string> sectionNames;  // the OnSection registry
    std::vector<EmmObjectRecord> objects;
    std::vector<EmmEffectSection> sections;
    int currentSection = -1;                // *(this+0xA8): last Effect record
    // The this+0x60 registry of FUN_180049EB0: current section name -> the
    // keys already seen in it (outer map sub_18004E8E0, inner count
    // sub_18004F200 / insert sub_18004F0B0).
    std::map<std::string, std::set<std::string>> seenKeys;
};

EmmObjectRecord* FindObjectRecord(ParsedEmm* p, bool isModel, int slot)
{
    for (size_t i = 0; i < p->objects.size(); ++i) {
        if (p->objects[i].isModel == isModel && p->objects[i].slot == slot) {
            return &p->objects[i];
        }
    }
    EmmObjectRecord rec;
    rec.isModel = isModel;
    rec.slot = slot;
    p->objects.push_back(rec);
    return &p->objects.back();
}

EmmEffectEntry* FindEffectEntry(EmmEffectSection* section, const std::string& key)
{
    for (size_t i = 0; i < section->entries.size(); ++i) {
        if (section->entries[i].key == key) {
            return &section->entries[i];
        }
    }
    EmmEffectEntry entry;
    entry.key = key;
    section->entries.push_back(entry);
    return &section->entries.back();
}

bool HasSectionName(const ParsedEmm& p, const char* name)
{
    for (size_t i = 0; i < p.sectionNames.size(); ++i) {
        if (p.sectionNames[i] == name) {
            return true;
        }
    }
    return false;
}

// OnSection (FUN_180049930): duplicate names are rejected; "Info"/"Object"
// register without a record; "Effect" creates the default record;
// ^Effect@((\w+)(\(\d+\))?)$ creates a named record with the bare base name.
bool HandleSection(ParsedEmm* p, const std::string& name)
{
    if (HasSectionName(*p, name.c_str())) {
        return false;   // FUN_18004EA90: already registered
    }
    p->sectionNames.push_back(name);
    if (name == "Info" || name == "Object") {
        return true;
    }
    if (name == "Effect") {
        EmmEffectSection section;
        section.name = name;
        // baseName stays "" (FUN_180049930 assigns the empty string)
        p->sections.push_back(section);
        p->currentSection = static_cast<int>(p->sections.size()) - 1;
        return true;
    }
    static const std::regex namedRe("^Effect@((\\w+)(\\(\\d+\\))?)$",
                                    std::regex::ECMAScript);
    std::cmatch m;
    if (std::regex_match(name.c_str(), m, namedRe)) {
        EmmEffectSection section;
        section.name = name;
        section.baseName = m[2].str();   // what(2): base name without "(n)"
        p->sections.push_back(section);
        p->currentSection = static_cast<int>(p->sections.size()) - 1;
        return true;
    }
    return false;
}

bool HandleKeyValue(ParsedEmm* p, const std::string& sectionName,
                    const std::string& key, const std::string& value,
                    const std::string& filePath, bool isEmd)
{
    if (value.empty() || !p->seenKeys[sectionName].insert(key).second)
        return false;

    if (sectionName == "Info") {
        // Only "Version" is consumed [0x18004A01D gate].
        if (key != "Version") {
            return false;
        }
        int v = 0;
        if (!LexicalCastInt(value, &v)) {
            return false;
        }
        p->version = v;
        p->versionParsed = true;
        if (v > 0 && v <= 3) {
            return true;
        }
        // Report the specific version error once, without an extra line error.
        MmeLogWrite((std::string(kErrEmmFmt) + filePath).c_str(), 1);
        p->errorReported = true;
        return false;
    }
    if (sectionName == "Object") {
        // [0x1800B5470] ^((Pmd|Acs)(\d+))$ - the bare form only.
        static const std::regex objectKeyRe("^((Pmd|Acs)(\\d+))$", std::regex::ECMAScript);
        std::cmatch m;
        if (!std::regex_match(key.c_str(), m, objectKeyRe)) {
            return false;
        }
        int slot = 0;
        if (!LexicalCastInt(m[3].str(), &slot)) {
            return false;
        }
        EmmObjectRecord* rec = FindObjectRecord(p, m[2].str() == "Pmd", slot);
        rec->objectPath = value;   // duplicates never reach here (first wins)
        return true;
    }
    if (sectionName.size() >= 6 && memcmp(sectionName.data(), "Effect", 6) == 0) {
        if (p->currentSection < 0) {
            return false;   // rows before any [Effect*] header
        }
        EmmEffectSection* section = &p->sections[p->currentSection];
        if (key == "Default") {
            // Only in the bare section: the record's base-name field is ""
            // [FUN_180049930 @0x18004ACC8 checks rec-0xF0 == ""].
            if (!section->isDefault()) {
                return false;
            }
            section->defaultPath = value;
            return true;
        }
        if (key == "Owner") {
            // [0x1800B5498] value regex; groups 1/4/6.
            static const std::regex ownerValueRe(
                "^((Pmd|Acs)\\d+)(\\[(\\d+)\\])?(@(\\w+(\\(\\d+\\))?))?$",
                std::regex::ECMAScript);
            std::cmatch m;
            if (!std::regex_match(value.c_str(), m, ownerValueRe)) {
                return false;
            }
            int subset = -1;
            if (m[4].matched && !LexicalCastInt(m[4].str(), &subset)) {
                return false;
            }
            section->ownerKey = m[1].str();
            section->ownerSubsetIndex = subset;
            section->ownerMaterialName = m[6].matched ? m[6].str() : "";
            return true;
        }
        // [0x1800B54C8] assignment rows. The key gate at 0x18004B282 accepts
        // the row iff isEmd == (g1 == "Obj"): the EmmFile rejects "Obj" keys,
        // the EmdFile accepts them and rejects "(Pmd|Acs)<N>" instead (that
        // spelling belongs to the EmdFile callback FUN_18004D5A0's callers).
        static const std::regex assignKeyRe(
            "^((Pmd|Acs)\\d+|Obj)(\\[(\\d+)\\])?(\\.show)?$",
            std::regex::ECMAScript);
        std::cmatch m;
        if (!std::regex_match(key.c_str(), m, assignKeyRe)) {
            return false;
        }
        if ((m[1].str() == "Obj") != isEmd) {
            return false;
        }
        int subset = -1;
        if (m[4].matched && !LexicalCastInt(m[4].str(), &subset)) {
            return false;
        }
        EmmEffectEntry* entry = FindEffectEntry(section, m[1].str());
        if (m[5].matched) {
            // ".show" rows: the value must be exactly true/false
            // [0x1800B5200/0x1800B5208]; the flag lands on the whole entry
            // or the [n] subset (FUN_1800343F0 resolver).
            bool shown = false;
            if (value == "true") {
                shown = true;
            } else if (value == "false") {
                shown = false;
            } else {
                return false;
            }
            if (subset < 0) {
                entry->hasShow = true;
                entry->shown = shown;
            } else {
                entry->subsetShows[subset] = shown;
            }
        } else if (subset < 0) {
            entry->effectPath = value;
        } else {
            entry->subsetPaths[subset] = value;
        }
        return true;
    }
    return false;
}

bool ObjectKeyExists(const ParsedEmm& p, const std::string& key)
{
    // "Pmd<N>"/"Acs<N>" spelling of the (type, slot) records.
    for (size_t i = 0; i < p.objects.size(); ++i) {
        if (KeyName(p.objects[i].isModel, p.objects[i].slot) == key) {
            return true;
        }
    }
    return false;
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
        return path.empty() ? kNone : AbsPathCopy(path);
    };
    const auto id = model->objectId();
    entry.shown = target.shown(model);
    entry.hasShow = model->shownRecorded();
    if (target.resource) {
        const auto& res = *target.resource;
        const auto* rule = MmeFindDefaultEffectRow(res.defaultEffectMap, model, target.owner);
        entry.hasShow = res.shownOverrides.count({id, -1}) || (rule && rule->second == "hide");
    }
    if (model->renderClass() == 0 || key == "Obj")
        entry.effectPath = savedPath(target.effectPath(model));
    if (model->renderClass() != 0)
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
                binding = MmeFindMaterialBinding(0, owner->second, section.ownerSubsetIndex, true);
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
                unsigned &turn = binding->offscreenTurns[resource.name];
                if (!turn)
                    turn = ++g_ownerManager->nextTurnId;
                g_ownerManager->turnOwners[turn] = owner->second;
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
    if (!g_ownerManager)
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
                const auto assignment = g_ownerManager->bindings.find({turnId, owner.model, subset});
                if (assignment == g_ownerManager->bindings.end())
                    continue;
                auto *binding = assignment->second;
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

enum class MappingFile { Scene, Object };

std::string ValidateMapping(const ParsedEmm& parsed, MappingFile kind)
{
    if (!HasSectionName(parsed, "Info"))
        return "section 'Info' was not found";
    if (!parsed.versionParsed || !parsed.version)
        return "key 'Version' was not found";
    if (kind == MappingFile::Scene && !HasSectionName(parsed, "Object"))
        return "section 'Object' was not found";
    if (!HasSectionName(parsed, "Effect"))
        return "section 'Effect' was not found";
    if (kind == MappingFile::Object)
        return parsed.sections.front().entries.size() == 1 ? "" : "key 'Obj' was not found";

    for (const auto& section : parsed.sections) {
        if (section.isDefault()) {
            if (section.defaultPath.empty())
                return "key 'Default' was not found";
        } else {
            if (section.ownerKey.empty())
                return "key 'Owner' was not found";
            if (!ObjectKeyExists(parsed, section.ownerKey))
                return "unknown object '" + section.ownerKey + "'";
        }
        for (const auto& entry : section.entries) {
            if (!ObjectKeyExists(parsed, entry.key))
                return "unknown object '" + entry.key + "'";
        }
    }
    return {};
}

using MappingStream = std::unique_ptr<FILE, decltype(&fclose)>;

MappingStream OpenMapping(const char* path, const char* mode)
{
    FILE* file = nullptr;
    if (path && *path && fopen_s(&file, path, mode) != 0)
        MmeLogWrite((std::string(kErrOpen) + path).c_str(), 1);
    return MappingStream(file, fclose);
}

bool ReadMapping(const char* path, MappingFile kind, ParsedEmm& parsed)
{
    auto file = OpenMapping(path, "rt");
    if (!file)
        return false;

    const bool preset = kind == MappingFile::Object;
    std::string section;
    int lineNo = 0;
    char line[1024]{};
    while (fgets(line, sizeof(line), file.get())) {
        ++lineNo;
        if (lineNo == 1 && std::memcmp(line, kUtf8Bom, sizeof(kUtf8Bom)) == 0) {
            MmeLogWrite((std::string(kErrLoad) + path).c_str(), 0);
            MmeLogWrite((std::string(kErrFileFmt) + path).c_str(), 1);
            return false;
        }

        const auto text = TrimCopy(StripComment(line));
        if (text.empty())
            continue;
        std::string name, key, value;
        if (MatchSectionHeader(text, &name)) {
            if ((!preset || name == "Info" || name == "Effect") && HandleSection(&parsed, name)) {
                section = name;
                continue;
            }
        } else if (MatchKeyValuePair(text, &key, &value) &&
                   !(preset && section == "Effect" && key == "Default") &&
                   HandleKeyValue(&parsed, section, key, value, path, preset)) {
            continue;
        }
        if (!parsed.errorReported) {
            const std::string message = std::string(kErrLoad) + path + " (line " +
                std::to_string(lineNo) + "):\n  '" + line + "'";
            MmeLogWrite(message.c_str(), 1);
        }
        return false;
    }
    if (ferror(file.get()))
        return false;
    const auto error = ValidateMapping(parsed, kind);
    if (error.empty())
        return true;
    MmeLogWrite((error + "\n").c_str(), 1);
    MmeLogWrite((std::string(kErrLoad) + path + " (line " + std::to_string(lineNo) + ")").c_str(), 1);
    return false;
}

void WriteEntry(FILE* file, const char* key, const EmmEffectEntry& entry)
{
    if (!entry.effectPath.empty())
        fprintf(file, "%s = %s\n", key, entry.effectPath.c_str());
    if (entry.hasShow)
        fprintf(file, "%s.show = %s\n", key, entry.shown ? "true" : "false");

    auto path = entry.subsetPaths.begin();
    auto show = entry.subsetShows.begin();
    while (path != entry.subsetPaths.end() || show != entry.subsetShows.end()) {
        if (show == entry.subsetShows.end() ||
            (path != entry.subsetPaths.end() && path->first <= show->first)) {
            if (path->first >= 0)
                fprintf(file, "%s[%d] = %s\n", key, path->first, path->second.c_str());
            ++path;
        } else {
            if (show->first >= 0)
                fprintf(file, "%s[%d].show = %s\n", key, show->first, show->second ? "true" : "false");
            ++show;
        }
    }
}

bool FinishMapping(MappingStream& file)
{
    const bool written = !ferror(file.get());
    return fclose(file.release()) == 0 && written;
}

} // namespace

bool EmmFile::Load(const char* path)
{
    ParsedEmm parsed;
    if (!ReadMapping(path, MappingFile::Scene, parsed))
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
    auto stream = OpenMapping(path, "wt");
    if (!stream)
        return false;
    auto* file = stream.get();
    fprintf(file, "[Info]\nVersion = 3\n\n[Object]\n");
    for (const auto& object : objectRecords_)
        fprintf(file, "%s%d = %s\n", object.isModel ? "Pmd" : "Acs", object.slot, object.objectPath.c_str());

    const auto& fallback = defaultEffect();
    fprintf(file, "\n[Effect]\nDefault = %s\n", fallback.empty() ? kNone : fallback.c_str());
    auto write = [&](const EmmEffectSection& section) {
        for (const auto& entry : section.entries)
            WriteEntry(file, entry.key.c_str(), entry);
    };
    for (const auto& section : effectSections_)
        if (section.isDefault())
            write(section);
    for (const auto& section : effectSections_) {
        if (section.isDefault())
            continue;
        fprintf(file, "\n[%s]\nOwner = %s", section.name.c_str(), section.ownerKey.c_str());
        if (section.ownerSubsetIndex >= 0)
            fprintf(file, "[%d]", section.ownerSubsetIndex);
        if (!section.ownerMaterialName.empty())
            fprintf(file, "@%s", section.ownerMaterialName.c_str());
        fprintf(file, "\n");
        write(section);
    }
    fprintf(file, "\n");
    return FinishMapping(stream);
}

bool EmdFile::Load(const char* path)
{
    ParsedEmm parsed;
    if (!ReadMapping(path, MappingFile::Object, parsed))
        return false;
    version_ = parsed.version;
    SetEntry(parsed.sections.front().entries.front());
    return true;
}

bool EmdFile::Save(const char* path) const
{
    auto stream = OpenMapping(path, "wt");
    if (!stream)
        return false;
    fprintf(stream.get(), "[Info]\nVersion = 3\n\n[Effect]\n");
    WriteEntry(stream.get(), "Obj", entry_);
    fprintf(stream.get(), "\n");
    return FinishMapping(stream);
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
    for (const auto* model : g_context->models) {
        if (!model)
            continue;
        auto& row = snapshot->objects[model->objectId()];
        row.effect = model->effectFile();
        row.materials = model->subsetEffects();
        row.named = model->subsetEffectsByName();
        if (model->shownRecorded())
            row.shown = model->shown();
        row.visibility = model->subsetShows();
    }

    if (!g_ownerManager)
        return snapshot;
    for (const auto& entry : g_ownerManager->bindings) {
        const auto& key = entry.first;
        const auto* binding = entry.second;
        if (!binding || !key.model)
            continue;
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
    for (auto& target : snapshot.targets)
        for (auto& resource : target.overrides)
            resource.second.eraseObject(id);
}

void MmeRestoreAssignments(const MmeAssignmentSnapshot& snapshot)
{
    MmeEmmSetDefaultEffect(snapshot.defaultEffect);
    if (!g_context)
        return;

    std::map<unsigned long long, ModelData*> models;
    for (auto* model : g_context->models) {
        if (!model)
            continue;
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
    if (!g_ownerManager)
        return;
    std::map<unsigned, MmeAssignmentTarget> parents;
    for (const auto& row : snapshot.targets) {
        const auto owner = models.find(row.owner);
        if (owner == models.end())
            continue;
        auto* model = owner->second;
        auto* binding = MmeFindMaterialBinding(row.parent, model, row.subset, false);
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

    for (auto* model : ctx->models)
        if (model)
            ClearAssignments({}, model);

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
            byKey[KeyName(record.isModel, record.slot)] = live[i].model;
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
        objects.push_back({row.isModel, row.order(), row.path.empty() ? "" : AbsPathCopy(row.path)});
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
    // [FUN_180030590] per-object / per-subset assignment.
    MmeContext* ctx = g_context;
    if (ctx == nullptr) {
        return false;
    }
    std::unordered_map<unsigned long long, ModelData*>::const_iterator it =
        ctx->modelRegistry.find(objectId);
    if (it == ctx->modelRegistry.end() || it->second == nullptr) {
        return false;
    }
    ModelData* model = it->second;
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
    for (auto* model : g_context->models) {
        if (!model)
            continue;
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

// Load (failures have already been reported through sub_18000B880's failure path); return the cached entry on success.
std::shared_ptr<LoadedEffect> ReloadEffectForRebind(IDirect3DDevice9* device,
                                                    const std::string& effectPath, int materialCount)
{
    std::shared_ptr<LoadedEffect> loaded = MmeEngineLoadEffectFile(device, effectPath, materialCount);
    if (loaded == nullptr || loaded->effect == nullptr) {
        if (loaded != nullptr && !loaded->errorText.empty()) {
            ReportEffectLoadFailure(effectPath, loaded);
        }
        // Empty errorText = missing file (stamp==0): sub_18000BC90 at 0x18000bd19
        // returns early and silently, without a log or dialog.
        return std::shared_ptr<LoadedEffect>();
    }
    return loaded;
}

// [0x18000bc10-0x18000bc53] v11 latch for "done.\n\n" (0x1800B3AE0): log only once for files
// actually passed through the loader this round (LoadedEffect::doneLogged); cache hits are silent.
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
        auto fresh = ReloadEffectForRebind(g_context->device, file, model->materialCount());
        if (!fresh)
            return;
        if (subset < 0)
            MmeResolveModelEffectBinding(model);
        else
            MmeResolveSubsetEffectBinding(model, subset, file);
        LogDoneOnce(fresh);
        any = true;
    });
    return any;
}

bool MmeAnyEffectBindingForPath(const std::string& path)
{
    // [0x18000b972 `if (!*(a1))`] File-level equivalent: whether any live binding still references this .fx and holds
    // an effect. Traverse the manager binding tree directly (without MmeFindMaterialBinding's
    // offscreen DefaultEffect shortcut; polling semantics are independent of the drawing window).
    EffectOwnerManager* manager = g_ownerManager;
    if (manager == nullptr) {
        return false;
    }
    for (std::map<EffectOwnerManager::BindingKey, MaterialBinding*>::const_iterator it =
             manager->bindings.begin();
         it != manager->bindings.end(); ++it) {
        MaterialBinding* binding = it->second;
        if (binding != nullptr && binding->effect != nullptr &&
            binding->effectPath == path) {
            return true;
        }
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
