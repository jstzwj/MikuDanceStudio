#include "mikudancestudio/menu_commands.h"
#include "mikudancestudio/panel_controls.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/d3d_wrapper.hpp"
#include "../src/app/pump_input.hpp"

#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

using namespace mikudancestudio;

namespace {
struct Command {
    int id;
    ViewportEditMode mode;
    bool playing;
    LRESULT playChecked;
    int frame;
    int undoCursor;
};
MMDApp* editor;
std::vector<Command> commands;
HWND edit;
bool changeFocusOnCommand;
std::vector<int> boneButtons;
ViewportEditMode modeAtCheck;

LRESULT CALLBACK CommandSink(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == BM_GETCHECK)
        return GetWindowLongPtrW(window, GWLP_USERDATA);
    if (message == BM_SETCHECK && editor) {
        const int id = GetDlgCtrlID(window);
        boneButtons.push_back(id);
        if (id == panel::kBoneSelectRadio)
            modeAtCheck = editor->EditMode();
        SetWindowLongPtrW(window, GWLP_USERDATA, w);
        return 0;
    }
    if (message == WM_COMMAND && HIWORD(w) == 0 && editor) {
        const int id = LOWORD(w);
        commands.push_back({id, editor->EditMode(), editor->PlaybackActive() != 0,
                            SendMessageW(GetDlgItem(window, panel::kPlayButton), BM_GETCHECK, 0, 0),
                            editor->CurrentFrame(),
                            editor->SelectedModel()
                                ? static_cast<int>(editor->SelectedModel()->UndoCursor())
                                : -1});
        if (id == panel::kPlayButton) {
            editor->PlaybackActive() = !editor->PlaybackActive();
        }
        if (changeFocusOnCommand)
            SetFocus(edit);
        return 0;
    }
    return DefWindowProcW(window, message, w, l);
}

bool expect(bool value, const char* description) {
    if (!value)
        std::fprintf(stderr, "%s\n", description);
    return value;
}
}

int main() {
    WNDCLASSW cls{};
    cls.lpfnWndProc = CommandSink;
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpszClassName = L"MDSInputSequenceTest";
    if (!RegisterClassW(&cls))
        return 1;
    HWND window = CreateWindowExW(WS_EX_TOOLWINDOW, cls.lpszClassName, L"", WS_POPUP, 0, 0, 1, 1,
                                  nullptr, nullptr, cls.hInstance, nullptr);
    if (!window)
        return 1;
    auto app = std::make_unique<MMDApp>();
    editor = app.get();
    const auto reset = [&] {
        std::memset(&app->state, 0, sizeof(app->state));
        app->MainWindow() = window;
        commands.clear();
        changeFocusOnCommand = false;
    };
    const auto child = [&](int id, const wchar_t* type, DWORD style) {
        return CreateWindowExW(0, type, L"", WS_CHILD | style, 0, 0, 1, 1, window,
                               reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), cls.hInstance,
                               nullptr);
    };
    if (!child(panel::kPlayButton, L"BUTTON", BS_CHECKBOX))
        return 1;
    edit = child(panel::kAccPosXEdit, L"EDIT", 0);
    if (!edit)
        return 1;
    // Inject a captured input context without activating or synthesizing input
    // in the user's desktop. Dispatch still executes real product code and
    // synchronous Win32 messages; only the window command handler is a sink.
    const KeyboardInputContext input{window, true};
    bool ok = true;

    reset();
    app->LetterKeyState(mikudancestudio::LetterKey::X) =
        1; // X changes edit mode before Enter registers.
    app->state.enterKeyState = 1;
    ConsumeKeyboardInput(app.get(), input);
    ok &= expect(commands.size() == 1 && commands[0].id == panel::kRegisterFrameButton &&
                     commands[0].mode == ViewportEditMode::Rotate,
                 "X + Enter registered before changing the edit mode");

    reset();
    auto model = std::make_unique<mdl::ModelRecord>();
    auto renderer = std::make_unique<D3DRenderer>();
    app->Renderer() = renderer.get();
    app->ModelSlot(0) = model.get();
    model->hwnd = window;
    // Key redo seeks the model, including the permanent display track head.
    mdl::DisplayKey display{};
    display.visible = 1;
    model->displayKeys = &display;
    model->undoDirty = 1;
    model->undoRings[0].slots[0].operation = mdl::UndoOperation::BoneKeys;
    model->undoRings[0].slots[0].frame = 47;
    app->CurrentFrame() = 99;
    app->state.ctrlModifierState = 3;
    app->LetterKeyState(mikudancestudio::LetterKey::Z) = 1;
    app->state.enterKeyState = 1;
    ConsumeKeyboardInput(app.get(), input);
    ok &= expect(commands.size() == 1 && commands[0].id == panel::kRegisterFrameButton &&
                     commands[0].frame == 47 && commands[0].undoCursor == 29 &&
                     model->redoDirty == 1 && model->undoDirty == 0,
                 "Ctrl+Z + Enter did not register after restoring the real undo ring/frame");
    ok &= expect(!app->PhysicsResetPending() && !app->SceneModified(),
                 "keyboard undo must leave the button-only flags untouched");
    app->LetterKeyState(LetterKey::Z) = 0;
    app->LetterKeyState(LetterKey::X) = 1;
    app->state.enterKeyState = 0;
    app->CurrentFrame() = 63;
    ConsumeKeyboardInput(app.get(), input);
    ok &= expect(app->CurrentFrame() == 47 && model->UndoCursor() == 0 && model->loadComplete &&
                     !model->redoDirty && model->undoDirty && !app->PhysicsResetPending() &&
                     !app->SceneModified(),
                 "Ctrl+X must restore the previous frame and stop at the latest edit");
    ::operator delete(model->undoRings[1].slots[0].bonePose);
    ::operator delete(model->undoRings[1].slots[0].keySnapshots);

    reset();
    app->LetterKeyState(mikudancestudio::LetterKey::P) = 1; // P starts playback; Enter must see it.
    app->state.enterKeyState = 1;
    ConsumeKeyboardInput(app.get(), input);
    ok &= expect(commands.size() == 1 && commands[0].id == panel::kPlayButton &&
                     commands[0].playChecked == BST_CHECKED && app->PlaybackActive(),
                 "P + Enter used stale playback state or registered before starting playback");

    reset();
    app->PlaybackActive() = 1;
    app->LetterKeyState(mikudancestudio::LetterKey::P) = 1;
    app->state.enterKeyState = 1;
    ConsumeKeyboardInput(app.get(), input);
    ok &= expect(commands.size() == 2 && commands[0].id == panel::kPlayButton &&
                     commands[0].playChecked == BST_UNCHECKED &&
                     commands[1].id == panel::kRegisterFrameButton,
                 "P failed to stop playback before the following Enter");

    // Panel edits consume shortcuts even with a stale viewport-active flag.
    for (int id :
         {panel::kPlayStartFrameEdit, panel::kPlayStopFrameEdit, panel::kCurrentFrameEdit,
          panel::kExpandShrinkButton, panel::kRangeStartEdit, panel::kRangeStopEdit,
          panel::kLightColorEditR, panel::kLightDirEditZ, panel::kAccPosXEdit,
          panel::kAccOpacityEdit, panel::kMorphEdit0, panel::kMorphEdit1, panel::kMorphEdit2,
          panel::kMorphEdit3, panel::kSelfShadowRangeEdit, panel::kFovEdit}) {
        HWND control = GetDlgItem(window, id);
        if (!control)
            control = child(id, L"EDIT", 0);
        if (!control)
            return 1;
        reset();
        app->ViewportInputActive() = 1;
        app->LetterKeyState(mikudancestudio::LetterKey::F) = 1;
        app->state.enterKeyState = 1;
        KeyboardInputContext in{control, !PumpPanelFocusChain(app.get(), control)};
        ConsumeKeyboardInput(app.get(), in);
        ok &= expect(!in.focusNotInPanelEdit && commands.empty(),
                     "A panel edit failed to suppress frame commands");
    }

    reset();
    app->LetterKeyState(mikudancestudio::LetterKey::V) = 1;
    app->state.ctrlModifierState = 3;
    app->LetterKeyState(mikudancestudio::LetterKey::F) = 1;
    changeFocusOnCommand = true;
    ConsumeKeyboardInput(app.get(), input);
    ok &= expect(commands.size() == 2 && commands[0].id == panel::kPasteButton &&
                     commands[1].id == MDS_CMD_PASTE_AT_DIFFERENT_FRAME,
                 "F re-read focus after Ctrl+V instead of retaining the pump snapshot");

    reset();
    app->LetterKeyState(mikudancestudio::LetterKey::D) =
        app->LetterKeyState(mikudancestudio::LetterKey::A) =
            app->LetterKeyState(mikudancestudio::LetterKey::S) = 1;
    app->CameraMode() = 1;
    ConsumeKeyboardInput(app.get(), input);
    ok &= expect(commands.empty(), "A/S/D escaped the shared model-edit gate");

    reset();
    app->state.ctrlModifierState = key::Held;
    app->state.shiftModifierState = key::Held;
    app->LetterKeyState(LetterKey::V) = key::Pressed;
    app->LetterKeyState(LetterKey::C) = key::Pressed;
    ConsumeKeyboardInput(app.get(), input);
    ok &= expect(commands.size() == 2 && commands[0].id == panel::kPasteButton &&
                     commands[1].id == panel::kCopyFramesButton && !app->state.modelNonDisplayMode,
                 "Ctrl+Shift+V must paste before copying on C");
    app->PlaybackActive() = 1;
    ConsumeKeyboardInput(app.get(), input);
    ok &= expect(commands.size() == 2 && app->state.modelNonDisplayMode,
                 "during playback Shift+V wins and copy is blocked");

    reset();
    app->state.ctrlModifierState = key::Pressed;
    app->LetterKeyState(LetterKey::V) = key::Pressed;
    ConsumeKeyboardInput(app.get(), input);
    ok &= expect(commands.empty() && app->state.characterTransparentMode,
                 "a newly pressed Ctrl is not yet held");
    app->LetterKeyState(LetterKey::V) = key::Held;
    app->state.ctrlModifierState = key::Held;
    ConsumeKeyboardInput(app.get(), input);
    ok &= expect(commands.empty() && app->state.characterTransparentMode,
                 "held V must not retrigger the command");

    reset();
    app->ViewportInputActive() = 1;
    app->state.ctrlModifierState = key::Held;
    app->LetterKeyState(LetterKey::S) = key::Pressed;
    app->LetterKeyState(LetterKey::V) = key::Pressed;
    ConsumeKeyboardInput(app.get(), {edit, false});
    ok &= expect(commands.size() == 1 && commands.front().id == MDS_CMD_SAVE_PROJECT,
                 "panel edit focus allows Ctrl+S while blocking Ctrl+V");

    reset();
    HWND floating = child(900, L"STATIC", 0);
    app->FloatingWindow() = floating;
    const HWND dockedEdit = child(panel::kReadoutPosXEdit, L"EDIT", 0);
    const HWND floatingEdit =
        CreateWindowW(L"EDIT", L"", WS_CHILD, 0, 0, 1, 1, floating,
                      reinterpret_cast<HMENU>(static_cast<INT_PTR>(panel::kReadoutPosXEdit)),
                      cls.hInstance, nullptr);
    ok &= expect(dockedEdit && floatingEdit && !PumpPanelFocusChain(app.get(), dockedEdit) &&
                     PumpPanelFocusChain(app.get(), floatingEdit),
                 "only the active viewport owns the position edit");

    reset();
    const std::vector<int> order = {panel::kBoxSelectRadio, panel::kBoneMoveRadio,
                                    panel::kBoneRotateRadio, panel::kBoneSelectRadio};
    for (int id : order)
        if (!child(id, cls.lpszClassName, 0))
            return 1;
    app->EditMode() = ViewportEditMode::Rotate;
    for (auto mode : {ViewportEditMode::Bone, ViewportEditMode::None}) {
        boneButtons.clear();
        app->LetterKeyState(LetterKey::C) = key::Pressed;
        ConsumeKeyboardInput(app.get(), input);
        ok &= expect(boneButtons == order && modeAtCheck == mode && app->EditMode() == mode,
                     "C changes mode before notifying the selection button");
    }

    editor = nullptr;
    DestroyWindow(window);
    UnregisterClassW(cls.lpszClassName, cls.hInstance);
    return ok ? 0 : 1;
}
