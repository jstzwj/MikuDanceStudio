#include "scene_fixture.hpp"
#include "mikudancestudio/mme_bridge.hpp"
#include "emm_manager.h"
#include "mme_abi.h"
#include "mme_context.h"
#include "mme_globals.h"
#include "model_data.h"

namespace {

void CheckSavedProject(const std::filesystem::path& path, const std::filesystem::path& model) {
    ::mme::EmmFile mapping;
    Check(mapping.Load(path.string().c_str()), "load sibling EMM");
    const auto& objects = mapping.objectRecords();
    Check(objects.size() == 1 && objects.front().isModel &&
              objects.front().objectPath == model.string(),
          "queued save retains the outgoing project's model");
    const auto& sections = mapping.effectSections();
    Check(!sections.empty() && sections.front().entries.size() == 1 &&
              sections.front().entries.front().key == objects.front().key &&
              !sections.front().entries.front().shown,
          "queued save retains the outgoing project's assignment");
}

void Run() {
    Fixture f(true);
    Check(f.ready, "project fixture");
    const auto first = f.directory / "first.pmd";
    const auto second = f.directory / "second.pmd";
    const auto firstPath = first.string();
    const auto secondPath = second.string();
    WriteModel(first);
    WriteModel(second);
    WriteLegacyScene(f.directory / "legacy.pmm", first);
    WriteLegacyScene(f.directory / "other.pmm", second);
    std::ofstream(f.directory / "legacy.emm")
        << "[Info]\nVersion=3\n[Object]\nPmd1=first.pmd\n"
           "[Effect]\nDefault=none\nPmd1=none\nPmd1.show=false\n";

    // Drive the same registration callbacks as BeginScene without compiling shaders.
    ::mme::MmeContext context(nullptr);
    ::mme::g_context = &context;
    mikudancestudio::mme::OnDeviceCreated(f.app.get(), f.window);
    const auto registerModel = [&](const std::string& path) {
        const auto id = reinterpret_cast<std::uintptr_t>(f.app->ModelSlot(0));
        OnCreateModel(nullptr, id, path.c_str(), 1, 1, nullptr, nullptr);
        OnBeginScene(nullptr);
        auto* model = context.findModel(id);
        Check(model != nullptr, "registered PMM model");
        return model;
    };
    f.Reload(L"legacy.pmm");
    auto* model = registerModel(firstPath);
    Check(!model->shown(), "PMM v1 automatically loads its sibling EMM");
    model->setShown(true);
    OnBeginScene(nullptr);
    Check(model->shown(), "the next frame preserves a live edit");
    model->setShown(false);
    f.Save(L"take.01.pmm");
    f.Save(L"take.02.pmm");

    // Both saves and the next open can arrive between two frames.
    f.Reload(L"other.pmm");
    OnDeleteModel(nullptr, model->objectId());
    CheckSavedProject(f.directory / "take.01.emm", first);
    CheckSavedProject(f.directory / "take.02.emm", first);
    model = registerModel(secondPath);
    Check(model->shown(), "a project without an EMM starts with default visibility");

    f.Reload(L"take.02.pmm");
    OnDeleteModel(nullptr, model->objectId());
    model = registerModel(firstPath);
    Check(!model->shown(), "PMM v2 restores the saved mapping");
    OnDeleteModel(nullptr, model->objectId());
    mikudancestudio::mme::OnDeviceDestroyed(f.app.get());
    Check(!::mme::g_context && !dialogs, "project runtime shutdown");
}

} // namespace

int main() {
    SetWindowsHookExW(WH_CBT, CloseUnexpectedDialog, nullptr, GetCurrentThreadId());
    try {
        Run();
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "MME project: %s\n", error.what());
        return 1;
    }
}
