#include "emm_manager.h"
#include "material_bind.h"
#include "mme_context.h"
#include "mme_globals.h"
#include "model_data.h"
#include "mme_dlg.h"
#include "mme_log.h"
#include "mme_host_api.h"
#include "mme_abi.h"
#include <fstream>
#include <combaseapi.h>
#include "../third_party/mmeffect/src/mmhack/mmhack_state.h"

#include "mikudancestudio/globals.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"

#include <array>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <stdexcept>

namespace {
void Check(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

const mme::EmmEffectEntry& Entry(const mme::EmmEffectSection& section, const char* key) {
    for (const auto& entry : section.entries)
        if (entry.key == key)
            return entry;
    throw std::runtime_error("missing saved object entry");
}

struct Globals {
    mikudancestudio::MMDApp* app = mikudancestudio::g_Block;
    mme::MmeContext* context = mme::g_context;
    ~Globals() {
        mikudancestudio::g_Block = app;
        mme::g_context = context;
    }
};

void Run() {
    using namespace mikudancestudio;
    auto app = std::make_unique<MMDApp>();
    auto model = std::make_unique<mdl::ModelRecord>();
    std::array<mdl::AccessoryRecord, 2> accessories{};
    std::memset(&app->state, 0, sizeof app->state);
    wcscpy_s(model->path, L"C:\\fixture\\first.pmd");
    std::array<mdl::BoneRecord, 2> bones{};
    std::array<mdl::MorphRecord, 2> morphs{};
    strcpy_s(bones[0].name, "shared");
    strcpy_s(bones[1].name, "hand");
    strcpy_s(morphs[0].name, "smile");
    strcpy_s(morphs[1].name, "shared");
    model->boneTable = bones.data();
    model->morphs = morphs.data();
    model->boneCount = model->morphCount = 2;
    model->loadComplete = 1;
    app->ModelSlot(0) = model.get();
    for (int i = 0; i < 2; ++i) {
        wcscpy_s(accessories[i].sourcePath, L"C:\\fixture\\multi.x");
        app->AccessorySlot(i) = &accessories[i];
    }
    mme::MmeContext context(nullptr);
    mme::SasEffect effect, nestedEffect, secondEffect;
    Globals globals;
    g_Block = app.get();
    mme::g_context = &context;
    const auto add = [&](void* id, const char* path, int kind) {
        const auto key = reinterpret_cast<unsigned long long>(id);
        return context.addModel(key, path, kind, 2);
    };
    const auto modelId = reinterpret_cast<unsigned long long>(model.get());
    Microsoft::WRL::ComPtr<IStream> geometry;
    Check(SUCCEEDED(CreateStreamOnHGlobal(nullptr, TRUE, &geometry)), "test geometry lifetime");
    g_mmh.objects.synchronize({{modelId, mme::HostObjectKind::Model, 0, geometry.Get()}},
        [](auto) {},
        [](auto& object, int) {
            object.materials.resize(2);
            object.materials[0].japaneseName = L"\u6750\u8cea\u540d";
            object.materials[1].japaneseName = L"Japanese";
            object.materials[1].englishName = L"English";
        },
        [](const auto&) { return 1; });
    auto* pmd = add(model.get(), "C:\\fixture\\first.pmd", 1);
    g_mmh.objects.clear();
    const auto* hand = pmd->findNameIndex("hand");
    const auto* smile = pmd->findNameIndex("smile");
    const auto* shared = pmd->findNameIndex("shared");
    Check(hand && *hand == 1 && smile && *smile == -1 && shared && *shared == -2 &&
              !pmd->findNameIndex("missing"),
          "morphs follow bones and replace earlier entries with the same name");
    auto* carrier = add(&accessories[0], "C:\\fixture\\multi.x", 0);
    auto* other = add(&accessories[1], "C:\\fixture\\multi.x", 0);
    Check(mme::MmeDlgSubsetRowLabel(*pmd, 0, true) == L"  |-- 0: subset0" &&
              mme::MmeDlgSubsetRowLabel(*pmd, 1, true) == L"  `-- 1: English" &&
              mme::MmeDlgSubsetRowLabel(*pmd, 0, false) == L"  |-- 0: \u6750\u8cea\u540d" &&
              mme::MmeDlgSubsetRowLabel(*carrier, 1, false) == L"  `-- 1: \u6750\u8cea1",
          "GUI labels retain subset number, cached localized name and Unicode fallback");
    // A real GUI save with one loaded model writes Pmd1, not Pmd0. Keys
    // follow the absolute display order, including mixed object types.
    pmd->setPlan({1});
    carrier->setPlan({0});
    other->setPlan({2});
    const std::string main = "C:\\effects\\Main\\main.fx";
    pmd->setEffectFile(main);
    other->setEffectFile(main);
    carrier->setEffectFile("C:\\effects\\ray.fx");
    carrier->setRenderClass(mme::kSasOrderPostprocess);
    auto* binding = context.effects.replace({0, carrier, -1}, std::make_unique<mme::MaterialBinding>());
    binding->sas = &effect;

    // These names, owner rows and visibility-presence expectations were
    // captured from MMEffect 0.37's real writer after drawing ray-mmd.
    // Only the local absolute path prefix is replaced in this CPU fixture.
    const std::array<const char*, 9> names = {"EnvLightMap", "FogMap", "LightMap",
                                              "MaterialMap", "PSSM1",  "PSSM2",
                                              "PSSM3",       "PSSM4",  "SSAOMap"};
    for (const char* name : names) {
        mme::SasResource resource;
        resource.name = name;
        resource.semanticId = mme::kSasOffScreenRenderTarget;
        if (resource.name == "MaterialMap") {
            resource.defaultEffectMap = {{"self", "hide"},
                                         {"*.pmd", "C:\\effects\\materials\\material_2.0.fx"},
                                         {"*", "hide"}};
        } else if (resource.name.compare(0, 4, "PSSM") == 0) {
            resource.defaultEffectMap = {{"self", "hide"},
                                         {"*.pmd", "C:\\effects\\shadow\\" + resource.name + ".fx"},
                                         {"*", "hide"}};
        } else if (resource.name == "SSAOMap") {
            resource.defaultEffectMap = {{"self", "hide"},
                                         {"*", "C:\\effects\\shadow\\SSAO visibility 1.0.fx"}};
        } else {
            resource.defaultEffectMap = {{"*", "hide"}};
        }
        effect.resources.push_back(std::move(resource));
    }
    const auto output = std::filesystem::absolute("mme-emm-save.emm").string();
    Check(mme::MmeEmmSave(output.c_str()), "save live mapping without D3D");
    mme::EmmFile saved;
    Check(saved.Load(output.c_str()), "parse saved live mapping");
    Check(saved.objectRecords().size() == 3 && saved.effectSections().size() == 10,
          "save all duplicate instances and nine offscreen owners");
    Check(saved.Save(output.c_str()), "write a parsed mapping without reconstructing it");
    mme::EmmFile roundtrip;
    Check(roundtrip.Load(output.c_str()) && roundtrip.defaultEffect() == saved.defaultEffect() &&
          roundtrip.effectSections().size() == saved.effectSections().size() &&
          Entry(roundtrip.effectSections().front(), "Pmd1").effectPath == main,
          "load-save retains the main section alongside its offscreen sections");
    const auto& root = saved.effectSections().front();
    Check(root.isDefault() && root.entries.size() == 2, "scene carrier has no base path row");
    Check(saved.objectRecords()[0].slot == 0 && !saved.objectRecords()[0].isModel &&
              saved.objectRecords()[1].slot == 1 && saved.objectRecords()[1].isModel &&
              saved.objectRecords()[2].slot == 2,
          "EMM object keys and row ordering use absolute draw order");
    Check(Entry(root, "Pmd1").effectPath == main && !Entry(root, "Pmd1").hasShow &&
              Entry(root, "Acs2").effectPath == main && !Entry(root, "Acs2").hasShow,
          "implicit visibility must not become explicit show rows");
    for (std::size_t i = 0; i < names.size(); ++i) {
        const auto& section = saved.effectSections()[i + 1];
        Check(section.name == std::string("Effect@") + names[i] && section.ownerKey == "Acs0" &&
                  section.ownerSubsetIndex == -1 && section.ownerMaterialName.empty(),
              "native owner names and scope");
        const auto& self = Entry(section, "Acs0");
        Check(self.effectPath.empty() && self.hasShow && !self.shown && self.subsetPaths.empty(),
              "carrier serializes only its hidden flag");
        const bool utility = i < 3;
        const auto& modelEntry = Entry(section, "Pmd1");
        Check(modelEntry.effectPath ==
                  (utility  ? "none"
                   : i == 3 ? "C:\\effects\\materials\\material_2.0.fx"
                   : i < 8  ? "C:\\effects\\shadow\\" + std::string(names[i]) + ".fx"
                            : "C:\\effects\\shadow\\SSAO visibility 1.0.fx"),
              "native resolved offscreen model assignment");
        Check(modelEntry.hasShow == utility && (!utility || !modelEntry.shown),
              "native model visibility-presence rules");
        const auto& accessoryEntry = Entry(section, "Acs2");
        Check(accessoryEntry.hasShow == (i != 8) && (i == 8 || !accessoryEntry.shown),
              "duplicate accessory has independent scoped visibility");
    }
    other->setShown(true);
    Check(mme::MmeEmmSave(output.c_str()) && saved.Load(output.c_str()), "save explicit true");
    Check(Entry(saved.effectSections().front(), "Acs2").hasShow &&
              Entry(saved.effectSections().front(), "Acs2").shown,
          "explicit true remains distinguishable from an absent row");
    other->resetShown();
    Check(mme::MmeEmmSave(output.c_str()) && saved.Load(output.c_str()), "save reset visibility");
    Check(!Entry(saved.effectSections().front(), "Acs2").hasShow,
          "reset clears visibility row presence");

    // sdPBR's pre/post effects are also hidden on targets owned by a different object.
    auto& target = effect.resources.back();
    mme::MmeAssignmentTarget offscreen{carrier, &target};
    for (auto order : {mme::kSasOrderPreprocess, mme::kSasOrderPostprocess}) {
        other->setRenderClass(order);
        const auto checkVisibility = [&](bool visible) {
            Check(mme::MmeEmmSave(output.c_str()) && saved.Load(output.c_str()),
                  "save a scene effect matched by a wildcard path");
            const auto& entry = Entry(saved.effectSections().back(), "Acs2");
            Check(entry.effectPath.empty() && entry.hasShow && entry.shown == visible,
                  "a scene effect saves only its offscreen visibility");
        };
        checkVisibility(false);
        offscreen.setShown(other, -1, true);
        checkVisibility(true);
        offscreen.reset(other, -1);
        checkVisibility(false);
    }
    other->setRenderClass(mme::kSasOrderStandard);

    pmd->setPlan({10});
    carrier->setPlan({20});
    other->setPlan({30});
    binding->offscreenTurns["MaterialMap"] = 7;
    auto* nestedBinding = context.effects.replace({7, pmd, 0}, std::make_unique<mme::MaterialBinding>());
    nestedBinding->sas = &nestedEffect;
    auto* secondBinding = context.effects.replace({0, other, -1}, std::make_unique<mme::MaterialBinding>());
    secondBinding->sas = &secondEffect;
    mme::SasResource nested;
    nested.name = "MaterialMap";
    nested.semanticId = mme::kSasOffScreenRenderTarget;
    nestedEffect.resources.push_back(nested);
    secondEffect.resources.push_back(nested);
    Check(mme::MmeEmmSave(output.c_str()) && saved.Load(output.c_str()), "save nested owners");
    Check(saved.effectSections().size() == 12, "serialize each scoped resource once");
    const auto& nestedSection = saved.effectSections()[5];
    Check(nestedSection.name == "Effect@MaterialMap(1)" && nestedSection.ownerKey == "Pmd10" &&
              nestedSection.ownerSubsetIndex == 0 &&
              nestedSection.ownerMaterialName == "MaterialMap",
          "nested owner suffix and parent follow the native depth-first walk");
    const auto& secondSection = saved.effectSections().back();
    Check(secondSection.name == "Effect@MaterialMap(2)" && secondSection.ownerKey == "Acs30" &&
              secondSection.ownerMaterialName.empty(),
          "same-name owners are numbered by display order, independently of pointer order");

    // The native loader walks absolute display order before consuming
    // same-path Object rows. Named rows whose owner cannot be resolved do
    // not become base assignments (MMEffect x64 2E8D0 / x86 2B970).
    mme::EmmFile incoming;
    incoming.SetObjectRecords(saved.objectRecords());
    incoming.SetDefaultEffect("none");
    std::vector<mme::EmmEffectEntry> entries;
    for (const char* key : {"Pmd10", "Acs20", "Acs30"}) {
        mme::EmmEffectEntry entry;
        entry.key = key;
        entry.effectPath = "none";
        if (entry.key == "Acs20") {
            entry.hasShow = true;
            entry.shown = false;
        }
        entries.push_back(std::move(entry));
    }
    entries[0].subsetPaths[2147483647] = "none";
    entries[0].subsetShows[2147483647] = false;
    incoming.SetDefaultEntries(entries);
    mme::EmmEffectSection unresolved;
    unresolved.name = "Effect@MaterialMap";
    unresolved.baseName = "MaterialMap";
    unresolved.ownerKey = "Acs20";
    mme::EmmEffectEntry scoped;
    scoped.key = "Pmd10";
    scoped.effectPath = "none";
    scoped.hasShow = true;
    scoped.shown = false;
    unresolved.entries.push_back(scoped);
    incoming.SetOwnerSections({unresolved});
    Check(incoming.Save(output.c_str()), "write reordered incoming mapping");
    pmd->setPlan({2});
    carrier->setPlan({3});
    other->setPlan({1});
    Check(mme::MmeEmmLoad(output.c_str()), "apply mapping without D3D");
    Check(!other->shown() && other->shownRecorded() && carrier->shown() &&
              !carrier->shownRecorded(),
          "duplicate rows match current display order");
    Check(pmd->shown() && !pmd->shownRecorded(),
          "unresolved offscreen visibility must not overwrite base visibility");

    Check(!pmd->subsetEffects().count(2147483647) && !pmd->subsetShows().count(2147483647),
          "ignore sparse file entries beyond the model's material count");

    // Prime the log's repeated-message filter so these expected errors stay non-modal.
    mme::MmeLogFlush(1);
    const auto error = "Error: failed to load file: " + output + " (line 8):\r\n  'Pmd10 = none'\r\n";
    mme::MmeLogShouldShowMessageBox(error.c_str());
    std::ofstream(output) << "[Info]\nVersion = 3\n[Object]\nPmd10 = first.pmd\n"
                            "[Effect]\nDefault = none\nPmd10 = none\nPmd10 = none";
    Check(!saved.Load(output.c_str()) && saved.effectSections().size() == 12,
          "a duplicate row rejects the entire file and retains the last good parse");
    Check(!mme::MmeEmmLoad(output.c_str()) && !other->shown() && other->shownRecorded(),
          "a failed scene import does not change existing assignments");
    mme::MmeLogFlush(0);

    const auto preset = std::filesystem::absolute("mme-assignment.emd").string();
    pmd->setShown(false);
    pmd->setSubsetEffect(1, "");
    mme::MmeEmmSetSubsetShown(pmd, 1, true);
    Check(mme::MmeEmdSave(preset.c_str(), pmd), "save explicitly hidden model with no effect");
    mme::EmdFile emd;
    Check(emd.Load(preset.c_str()) && emd.entry().hasShow && !emd.entry().shown &&
          emd.entry().effectPath == "none" && emd.entry().subsetPaths.at(1) == "none" &&
          emd.entry().subsetShows.at(1), "visibility is independent of the assigned path");
    Check(mme::MmeEmdLoad(preset.c_str(), {other, carrier}) &&
          !other->shown() && !carrier->shown() && mme::MmeEmmEffectiveSubsetShown(other, 1),
          "apply a single preset to all selected objects");
    mme::MmeAssignmentTarget mainTab;
    mainTab.setShown(pmd, 1, false);
    mainTab.setShown(pmd, -1, true);
    Check(mainTab.shown(pmd, 1) && pmd->subsetShows().empty(),
          "matching the parent restores inherited visibility");
    pmd->setEffectFile(main);
    pmd->setSubsetEffect(0, "test.fx");
    Check(mainTab.effectPath(pmd, 0) == "test.fx" && mainTab.effectPath(pmd, 1).empty(),
          "the path picker distinguishes a subset effect and an explicit none");
    mainTab.assign(pmd, 0, "test.fx");
    Check(mainTab.effectPath(pmd, 0) == main && !pmd->subsetEffects().count(0),
          "reselecting a subset's current path removes its assignment");

    mme::SasResource resource;
    mme::MmeAssignmentTarget tab{carrier, &resource};
    tab.assign(other, 1, "unchanged.fx");
    tab.assign(pmd, 0, "obsolete.fx");
    Check(mme::MmeEmdLoad(preset.c_str(), {pmd}, tab) &&
          !tab.shown(pmd) && tab.shown(pmd, 1) && tab.effectPath(pmd, 0).empty() &&
          mainTab.shown(pmd) && mainTab.effectPath(pmd) == main,
          "import replaces just the chosen offscreen mapping");
    Check(mme::MmeEmdSave(preset.c_str(), pmd, tab) && emd.Load(preset.c_str()) &&
          emd.entry().effectPath == "none" && emd.entry().hasShow && !emd.entry().shown &&
          emd.entry().subsetShows.at(1), "export reads from the selected tab");
    tab.setShown(pmd, 1, false);
    tab.setShown(pmd, -1, true);
    Check(tab.shown(pmd, 1), "offscreen visibility inherits from the same tab");
    tab.reset(pmd, 1);
    Check(resource.effectOverrides.count({pmd->objectId(), -1}) &&
          !resource.effectOverrides.count({pmd->objectId(), 1}),
          "resetting one material keeps the offscreen object's assignment");
    tab.reset(pmd);
    Check(resource.shownOverrides.empty() && resource.effectOverrides.size() == 1 &&
          tab.effectPath(other, 1) == "unchanged.fx", "reset leaves other objects alone");
    mainTab.assign(pmd, -1, "");
    Check(pmd->subsetEffects().count(1), "editing an object leaves explicit materials alone");
    mainTab.reset(pmd, 1);
    Check(pmd->subsetEffects().empty(), "a main material can return to inheritance");
    mme::MmeLogFlush(1);
    const bool previousLanguage = mme::g_uiJapaneseFlag;
    mme::g_uiJapaneseFlag = false;
    const auto versionError = "MikuMikuEffect ver.0.37 cannot support this EMM file format:\n" + preset;
    mme::MmeLogShouldShowMessageBox(versionError.c_str());
    std::ofstream(preset) << "[Info]\nVersion = 4\n[Effect]\nObj = none\nObj.show = false\n";
    Check(!mme::MmeEmdLoad(preset.c_str(), {pmd}) && pmd->shown(),
          "unsupported preset versions cannot replace live assignments");
    mme::MmeLogFlush(0);
    mme::g_uiJapaneseFlag = previousLanguage;
    const auto project = std::filesystem::absolute("mme.take.01.pmm");
    const auto copy = std::filesystem::absolute("mme.take.02.pmm");
    auto mapping = project;
    auto secondMapping = copy;
    mapping.replace_extension(".emm");
    secondMapping.replace_extension(".emm");
    std::filesystem::remove(mapping);
    std::filesystem::remove(secondMapping);
    const auto autoSave = mme::g_emmAutoSave;
    mme::g_emmAutoSave = false;
    MmeHostNotifyPmmSaved(project.c_str());
    OnDeleteModel(nullptr, 0);
    Check(!SavedPMMFile() && !std::filesystem::exists(mapping), "disabled auto save consumes the notification");
    mme::g_emmAutoSave = true;
    pmd->setShown(false);
    MmeHostNotifyPmmSaved(project.c_str());
    MmeHostNotifyPmmSaved(copy.c_str());
    OnDeleteModel(nullptr, 0);
    Check(!SavedPMMFile() && std::filesystem::exists(mapping) && std::filesystem::exists(secondMapping),
          "save as drains all project paths, preserving dots in the stem");
    mme::g_emmAutoSave = false;
    pmd->setShown(true);
    MmeHostNotifyPmmLoaded(L"(invalid)");
    MmeHostNotifyPmmLoaded(project.c_str());
    mme::MmeRebuildRenderPassPlan();
    Check(!pmd->shown() && !LoadedPMMFile(), "the latest project loads once even when auto save is off");
    pmd->setShown(true);
    mme::MmeRebuildRenderPassPlan();
    Check(pmd->shown(), "the next frame keeps live edits");
    std::filesystem::remove(secondMapping);
    MmeHostNotifyPmmLoaded(project.c_str());
    MmeHostNotifyPmmLoaded(copy.c_str());
    mme::MmeRebuildRenderPassPlan();
    Check(pmd->shown() && !LoadedPMMFile(), "a missing sibling does not load the previous project");
    mme::g_emmAutoSave = autoSave;
    mme::MmeLogFlush(false);
    std::filesystem::remove(mapping);
    std::filesystem::remove(preset);
    std::filesystem::remove(output);
}
} // namespace

int main() {
    try {
        Run();
        std::puts("Native EMM save field regression passed");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        return 1;
    }
}
