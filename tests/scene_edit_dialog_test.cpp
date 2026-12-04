#include "scene_fixture.hpp"
#include "mikudancestudio/menu_commands.h"

#include <algorithm>

namespace mikudancestudio {
void CmdViewMenu(MMDApp*, HWND, std::uint16_t, std::uint16_t);
}

namespace {
struct DialogReply {
    int button;
    std::vector<const char*> edits;
    std::vector<float> initial;
    int visits = 0;
};
DialogReply reply{IDCANCEL};

LRESULT CALLBACK AnswerDialog(int code, WPARAM window, LPARAM data) {
    const auto dialog = reinterpret_cast<HWND>(window);
    char name[32]{};
    if (code == HCBT_ACTIVATE && GetClassNameA(dialog, name, sizeof(name)) &&
        std::strcmp(name, "#32770") == 0) {
        ++reply.visits;
        const int fields[] = {panel::kNumInputPosXEdit, panel::kNumInputPosYEdit,
                              panel::kNumInputPosZEdit, panel::kNumInputRotXEdit,
                              panel::kNumInputRotYEdit, panel::kNumInputRotZEdit,
                              panel::kNumInputDistEdit};
        for (size_t i = 0; i < reply.edits.size() && GetDlgItem(dialog, fields[i]); ++i) {
            char text[32]{};
            GetDlgItemTextA(dialog, fields[i], text, sizeof(text));
            reply.initial.push_back(static_cast<float>(std::atof(text)));
            SetDlgItemTextA(dialog, fields[i], reply.edits[i]);
        }
        const int button = GetDlgItem(dialog, reply.button) ? reply.button : IDCANCEL;
        PostMessageA(dialog, WM_COMMAND, button, 0);
    }
    return CallNextHookEx(nullptr, code, window, data);
}

void CheckNumeric(Fixture& f, std::initializer_list<float> expected) {
    CmdViewMenu(f.app.get(), f.window, MDS_CMD_NUMERIC_INPUT, 0);
    Check(reply.visits == 1 && reply.initial.size() == expected.size(), "numeric dialog fields");
    size_t field = 0;
    for (float value : expected)
        Near(reply.initial[field++], value, "prefilled dialog value");
}

void CameraInput(Fixture& f) {
    auto& app = *f.app;
    app.CameraMode() = 1;
    app.CameraPosition()[0] = 1.25f;
    app.CameraPosition()[1] = -2.5f;
    app.CameraPosition()[2] = 4;
    app.CameraPitch() = -1.5707963f;
    app.CameraYaw() = .7853982f;
    app.CameraRoll() = 0;
    app.CameraDistance() = -24;
    reply = {IDOK, {"4", "5", "6", "30", "-45", "60", "17"}};
    CheckNumeric(f, {1.25f, -2.5f, 4, 90, 45, 0, 24});
    Check(app.CameraPitch() == -.523599148f && app.CameraYaw() == -.785398722f &&
              app.CameraRoll() == 1.04719830f,
          "camera angles use the original confirmation scale");
    Check(app.CameraPosition()[0] == 4 && app.CameraPosition()[1] == 5 &&
              app.CameraPosition()[2] == 6 && app.CameraDistance() == -17 && app.SceneModified(),
          "camera position, distance and modified flag");
    app.SceneModified() = 0;
    reply = {IDCANCEL, {"0", "0", "0", "0", "0", "0", "0"}};
    CheckNumeric(f, {4, 5, 6, 30, -45, 60, 17});
    Check(app.CameraPosition()[0] == 4 && app.CameraDistance() == -17 && !app.SceneModified(),
          "cancel keeps camera state");
}

void BoneInput(Fixture& f) {
    auto& app = *f.app;
    auto& model = f.LoadModel(0, 1);
    app.CameraMode() = 0;
    app.EnglishUI() = 0;
    app.SetSelectedModelSlot(0);
    model.selectedBone = 1;
    model.boneSelection[1] = 1;
    auto& bone = model.boneTable[1];
    const float initial[] = {.024941698f, -.338381886f, .444259435f, .829161704f};
    std::copy_n(initial, 4, bone.rotQuat);
    const auto cursor = model.UndoCursor();
    reply = {IDOK, {"1", "-2", "3", "30", "45", "60"}};
    CheckNumeric(f, {0, 0, 0, 20, 35, -50});
    const float edited[] = {.391903728f, -.200562149f, -.360423326f, .822363138f};
    for (int i = 0; i < 4; ++i)
        Near(bone.rotQuat[i], edited[i], "bone rotation after accepting the dialog");
    Check(bone.trans[0] == 1 && bone.trans[1] == -2 && bone.trans[2] == 3 &&
              model.UndoCursor() != cursor && model.bonePhysicsState[1] && app.SceneModified(),
          "bone position, undo and edited flags");
    const float singular[] = {.5f, .5f, -.5f, .5f};
    std::copy_n(singular, 4, bone.rotQuat);
    app.SceneModified() = 0;
    const auto editedCursor = model.UndoCursor();
    reply = {IDCANCEL, {"0", "0", "0", "0", "0", "0"}};
    CheckNumeric(f, {1, -2, 3, 90, 180, 180});
    Check(std::equal(singular, singular + 4, bone.rotQuat) && model.UndoCursor() == editedCursor &&
              !app.SceneModified(),
          "cancel keeps bone pose and undo cursor");
}

void SkippedModel(Fixture& f) {
    const auto path = f.directory / L"complex.pmx";
    WriteComplexModel(path);
    auto& first = f.LoadModelFile(path, 0, 1);
    auto& second = f.LoadModel(7, 2);
    strcpy_s(first.boneTable[1].name, "old-hip");
    Check(first.ikChainCount && first.boneOrderCount, "fixture has IK and parent selectors");
    first.displayKeys[0].next = 2;
    auto& key = first.displayKeys[2];
    key.frame = 15;
    key.allocated = 1;
    mdl::IkStates(key)[0] = 0;
    mdl::SelectorStates(key)[0] = {7, 1};
    second.displayKeys[0].next = 3;
    second.displayKeys[3].frame = 23;
    second.displayKeys[3].allocated = 1;
    mdl::SelectorStates(second.displayKeys[3])[0] = {7, 1};
    second.frameRegistrationSelection = 4;
    f.app->CameraMode() = 1;
    f.app->CameraKeys()[0].distance = -27;
    f.Save(L"skip.pmm");

    const auto backup = f.directory / L"stored.pmx";
    std::filesystem::rename(path, backup);
    constexpr int skipMissing = 0x2B0, skipMismatch = 0x2B1;
    for (int button : {skipMissing, skipMismatch}) {
        if (button == skipMismatch)
            std::filesystem::rename(backup, path);
        reply = {button};
        f.Reload(L"skip.pmm");
        Check(reply.visits == 1 && !f.app->ModelSlot(0) && f.app->ModelSlot(7),
              "skip first model and read second model");
        const auto& survivor = *f.app->ModelSlot(7);
        const auto& sparse = survivor.displayKeys[3];
        const auto& parent = mdl::SelectorStates(sparse)[0];
        Check(survivor.displayKeys[0].next == 3 && sparse.frame == 23 && sparse.allocated &&
                  parent.modelIndex == 7 && parent.boneIndex == 1,
              "read the surviving model's sparse display key and parent");
        Check(survivor.frameRegistrationSelection == 4, "read registration for surviving slot");
        Near(f.app->CameraKeys()[0].distance, -27, "read camera track after skipped model");
    }
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    HMODULE resources =
        argc == 2 ? LoadLibraryExW(argv[1], nullptr,
                                   LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE)
                  : nullptr;
    if (!resources)
        return 1;
    HHOOK hook = SetWindowsHookExW(WH_CBT, AnswerDialog, nullptr, GetCurrentThreadId());
    if (!hook)
        return 1;
    int result = 0;
    try {
        {
            Fixture f(true);
            Check(f.ready, "scene fixture");
            f.app->HInstance() = resources;
            CameraInput(f);
            BoneInput(f);
        }
        Fixture f(true);
        Check(f.ready, "PMM fixture");
        f.app->HInstance() = resources;
        SkippedModel(f);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        result = 1;
    }
    UnhookWindowsHookEx(hook);
    FreeLibrary(resources);
    return result;
}
