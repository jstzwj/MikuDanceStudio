#include "original_model.hpp"
#include "mikudancestudio/dialog_resources.h"

namespace {
constexpr bool x64 = sizeof(void*) == 8;

std::vector<std::wstring> messages;
LRESULT CALLBACK CaptureMessage(int code, WPARAM window, LPARAM data) {
    auto dialog = reinterpret_cast<HWND>(window);
    if (code == HCBT_ACTIVATE && GetDlgItem(dialog, IDOK) && GetDlgItem(dialog, 0xffff)) {
        wchar_t title[128]{}, text[1024]{};
        GetWindowTextW(dialog, title, _countof(title));
        GetDlgItemTextW(dialog, 0xffff, text, _countof(text));
        messages.emplace_back(std::wstring(title) + L"\n" + text);
        SendMessageA(dialog, WM_COMMAND, IDOK, 0);
    }
    return CallNextHookEx(nullptr, code, window, data);
}

struct Editors {
    Fixture& fixture;
    OriginalPhysicsModule& binary;
    OriginalModelScene original;
    std::unique_ptr<MMDApp> native = std::make_unique<MMDApp>();
    MMDAppState** global = binary.Function<MMDAppState**>(x64 ? 0x1445F8 : 0x14593C);
    MMDAppState* previous = *global;
    HINSTANCE resources;

    Editors(Fixture& f, OriginalPhysicsModule& image, HINSTANCE module)
        : fixture(f), binary(image), original(image, f, f.directory / L"first.pmd", 1, true),
          resources(module) {
        auto& app = *fixture.app;
        app.SetSelectedModelSlot(0);
        app.CameraMode() = 0;
        app.PlaybackPhysicsMode() = 0;
        app.HInstance() = module;
        native->state = app.state;
        native->ModelSlot(0) = original.model.get();
        native->Renderer() = original.renderer.get();
        native->Physics() = &original.scene;
        *global = &native->state;
        for (auto* editor : {&app, native.get()}) {
            editor->SelectedModel()->comboSelIndex = 1;
            RebuildTimelineTrackPanel(editor);
        }
    }

    ~Editors() { *global = previous; }
    MMDApp& App(bool reference) { return reference ? *native : *fixture.app; }

    HWND Open(int id, DLGPROC proc) {
        messages.clear();
        const auto dialog =
            CreateDialogParamA(resources, MAKEINTRESOURCEA(id), fixture.window, proc, 0);
        Check(dialog != nullptr, "create enhanced model dialog");
        return dialog;
    }
};

std::string Text(HWND dialog, int id) {
    char text[512]{};
    GetDlgItemTextA(dialog, id, text, sizeof text);
    return text;
}

void TestNames(Editors& editors) {
    const auto run = [&](bool reference, int close) {
        auto& app = editors.App(reference);
        auto& model = *app.SelectedModel();
        app.EnhancedModelDirty() = 0;
        strcpy_s(model.commentEn, "first\nsecond");
        strcpy_s(model.boneTable[0].nameEn, "root");
        strcpy_s(model.boneTable[1].nameEn, "child");
        const auto kind = model.boneTable[1].type;
        model.boneTable[1].type = mdl::BoneType::InertTip;
        const auto proc = reference ? editors.binary.Function<DLGPROC>(x64 ? 0x8B780 : 0x64BD0)
                                    : EnglishNameDlgProc;
        HWND dialog = editors.Open(MDS_DLG_ENGLISH_NAMES_EN, proc);
        auto& handle = reference ? app.state.reservedEnglishNameDialog : app.EnglishNameDialog();
        handle = dialog;
        Check(!IsWindowEnabled(GetDlgItem(app.MainWindow(), panel::kMainComboModel)) &&
                  Text(dialog, panel::kModelCommentEnEdit) == "first\r\nsecond" &&
                  model.boneSelection[0] && model.selectedBone == 0,
              "name dialog initial selection and line breaks");
        auto enter = [&](int id, const char* value) {
            SetDlgItemTextA(dialog, id, value);
            SendDlgItemMessageA(dialog, id, WM_KEYDOWN, VK_RETURN, 0);
        };
        constexpr int lists[] = {panel::kMainComboModel, panel::kMainComboGround,
                                 panel::kMainComboNormal};
        for (int id : lists)
            SendDlgItemMessageA(app.MainWindow(), id, CB_SETCURSEL, 1, 0);
        enter(panel::kModelNameEnEdit, "12345678901234567890rest");
        Check(!std::strcmp(model.nameEn, "1234567890123456789"), "model name limit and Enter");
        for (int id : lists)
            Check(SendDlgItemMessageA(app.MainWindow(), id, CB_GETCURSEL, 0, 0) == 1 &&
                      Text(app.MainWindow(), id) == model.nameEn,
                  "name update preserves all three model selections");
        SetDlgItemTextA(dialog, panel::kBoneNameEnEdit, "renamed");
        SendMessageA(dialog, WM_COMMAND, panel::kBonePrevButton, 0);
        Check(!std::strcmp(model.boneTable[0].nameEn, "renamed") &&
                  Text(dialog, panel::kBoneNameEnEdit) == "child" && model.selectedBone == -1 &&
                  !model.boneSelection[1],
              "bone wrap saves previous name and skips inert tips");
        SetDlgItemTextA(dialog, panel::kBoneNameEnEdit, "other");
        SendMessageA(dialog, WM_COMMAND, panel::kBoneNextButton, 0);
        Check(model.selectedBone == 0 && Text(dialog, panel::kBoneNameEnEdit) == "renamed",
              "bone next wraps to first");
        enter(panel::kMorphNameEnEdit, "blink");
        SendMessageA(dialog, WM_COMMAND, panel::kMorphNextButton, 0);
        Check(!std::strcmp(model.displayFrames[0].nameEn, "blink"), "displayed morph name");
        SetDlgItemTextA(dialog, panel::kGroupNameEnEdit, std::string(51, 'G').c_str());
        SendMessageA(dialog, WM_COMMAND, panel::kGroupPrevButton, 0);
        Check(Text(dialog, panel::kGroupNameEnEdit) == std::string(49, 'G'),
              "group name limit and wrap");
        SetDlgItemTextA(dialog, panel::kBoneNameEnEdit, "final");
        SetDlgItemTextA(dialog, panel::kModelCommentEnEdit, "line1\r\nline2");
        SendMessageA(dialog, WM_COMMAND, close, 0);
        Check(!handle && !IsWindow(dialog) &&
                  IsWindowEnabled(GetDlgItem(app.MainWindow(), panel::kMainComboModel)),
              "restore model control when closing names");
        Check(!std::strcmp(model.commentEn, "line1\nline2") &&
                  !std::strcmp(model.boneTable[0].nameEn, "final") &&
                  !std::strcmp(model.displayBones[0].nameEn, "final") &&
                  !std::strcmp(model.displayBones[1].nameEn, "other"),
              "both name dialog exits commit names, comment and frame labels");
        Check(app.EnhancedModelDirty() == (close == IDOK ? 1 : 0) &&
                  messages.size() == (close == IDOK ? 1u : 0u),
              "only OK marks the enhanced model dirty");
        model.boneTable[1].type = kind;
        return messages;
    };
    for (int close : {IDCANCEL, IDOK}) {
        const auto expected = run(true, close);
        Check(run(false, close) == expected, "English name dialog prompts match MMD");
    }
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    try {
        Check(argc == 4 && !std::wcscmp(argv[2], L"--original"),
              "expected resources and original MMD path");
        const auto resources = LoadLibraryExW(
            argv[1], nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
        Check(resources != nullptr, "load dialog resources");
        Check(SetWindowsHookExA(WH_CBT, CaptureMessage, nullptr, GetCurrentThreadId()) != nullptr,
              "observe enhanced model prompts");
        OriginalPhysicsModule image(std::filesystem::absolute(argv[3]));
        Fixture f(true);
        Check(f.ready, "create enhanced model fixture");
        f.LoadModel(0, 1);
        Editors editors(f, image, resources);
        TestNames(editors);
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
