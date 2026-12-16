#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikudancestudio/menu_commands.h"
#include <Windows.h>

#include <cstdint>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "../window/edit_history.hpp"
#include "../window/window_commands.hpp"
#include "pump_input.hpp"

namespace mikudancestudio {

namespace {

void ToggleMenuFlag(HWND window, int command, std::uint8_t& flag) {
    flag = !flag;
    CheckMenuItem(GetMenu(window), command, flag ? MF_CHECKED : MF_UNCHECKED);
}

void ToggleBoneSelection(MMDApp& app) {
    const HWND window = app.MainWindow();
    CheckDlgButton(window, panel::kBoxSelectRadio, BST_UNCHECKED);
    CheckDlgButton(window, panel::kBoneMoveRadio, BST_UNCHECKED);
    CheckDlgButton(window, panel::kBoneRotateRadio, BST_UNCHECKED);
    const bool select = IsDlgButtonChecked(window, panel::kBoneSelectRadio) != BST_CHECKED;
    app.EditMode() = select ? ViewportEditMode::Bone : ViewportEditMode::None;
    CheckDlgButton(window, panel::kBoneSelectRadio, select ? BST_CHECKED : BST_UNCHECKED);
}

void SetBoneTool(MMDApp& app, ViewportEditMode mode) {
    const HWND window = app.MainWindow();
    const bool rotate = mode == ViewportEditMode::Rotate;
    CheckDlgButton(window, panel::kBoneSelectRadio, BST_UNCHECKED);
    CheckDlgButton(window, panel::kBoxSelectRadio, BST_UNCHECKED);
    CheckDlgButton(window, rotate ? panel::kBoneMoveRadio : panel::kBoneRotateRadio, BST_UNCHECKED);
    CheckDlgButton(window, rotate ? panel::kBoneRotateRadio : panel::kBoneMoveRadio, BST_CHECKED);
    app.EditMode() = mode;
}

} // namespace

void ConsumeKeyboardInput(MMDApp* app, const KeyboardInputContext& input) {
    auto& state = app->state;
    const HWND main = app->MainWindow();
    const auto pressed = [&](LetterKey letter) {
        return app->LetterKeyState(letter) == key::Pressed;
    };
    const auto command = [&](int id) { SendMessageA(main, WM_COMMAND, id, 0); };
    // Commands run synchronously. Keep the original focus snapshot, but read
    // playback and viewport state again after commands that can change them.
    const auto enabled = [&] { return input.AllowsShortcuts(*app); };

    if (pressed(LetterKey::B) && enabled())
        ToggleMenuFlag(main, MDS_CMD_TOGGLE_BLACK_BACKGROUND, state.blackBackgroundEnabled);
    if (pressed(LetterKey::V) && enabled()) {
        if (app->CtrlModifierActive() && !app->PlaybackActive()) {
            command(panel::kPasteButton);
        } else if (app->ShiftModifierActive()) {
            ToggleMenuFlag(main, MDS_CMD_TOGGLE_MODEL_NON_DISPLAY, state.modelNonDisplayMode);
        } else {
            ToggleMenuFlag(main, MDS_CMD_TOGGLE_MODEL_TRANSPARENCY, state.characterTransparentMode);
            for (int slot = 0; slot < kModelSlotCount; ++slot) {
                if (auto* model = app->ModelSlot(slot))
                    model->displayState = state.characterTransparentMode;
            }
        }
    }
    if (pressed(LetterKey::C) && enabled() && !app->PlaybackActive()) {
        if (app->CtrlModifierActive())
            command(panel::kCopyFramesButton);
        else if (!app->CameraMode())
            ToggleBoneSelection(*app);
    }
    PumpInterpolationToggle(app, input);
    PumpDeleteRebuild(app, input);

    if (input.focus == main && input.focusNotInPanelEdit) {
        if (pressed(LetterKey::H) && !app->CameraMode() && !app->PlaybackActive())
            command(MDS_CMD_REGISTER_ALL_MORPH_FRAMES);
        if (pressed(LetterKey::I) && !app->PlaybackActive())
            InsertBoneCameraFrameLine(app);
        if (pressed(LetterKey::K) && !app->PlaybackActive())
            DeleteBoneCameraFrameLine(app);
        if (pressed(LetterKey::U) && !app->PlaybackActive())
            InsertFacialLightFrameLine(app);
        if (pressed(LetterKey::J) && !app->PlaybackActive())
            DeleteFacialLightFrameLine(app);
    }
    PumpTabCycle(app, input);
    PumpFullscreenKeys(app, input);

    if (pressed(LetterKey::G) && enabled()) {
        if (app->ShiftModifierActive())
            app->SelfShadowCompositionEnabled() = !app->SelfShadowCompositionEnabled();
        else if (app->CtrlModifierActive())
            FineShadowModeNotice(app);
        else
            GoToEnteredFrame(*app, app->FloatingWindow() ? app->FloatingWindow() : main);
    }
    if (pressed(LetterKey::L) && enabled())
        app->CycleViewportCoordinates();
    ConsumeArrowKeyNavigation(app, input);

    // Save also works while an edit control has focus.
    if (pressed(LetterKey::S) && app->CtrlModifierActive() && input.HasFocus(*app)) {
        command(MDS_CMD_SAVE_PROJECT);
        MessageBeep(MB_ICONINFORMATION);
    }
    if (pressed(LetterKey::P) && enabled() && !app->FrameStepPlayback()) {
        CheckDlgButton(main, panel::kPlayButton,
                       app->PlaybackActive() ? BST_UNCHECKED : BST_CHECKED);
        command(panel::kPlayButton);
        SetFocus(main);
    }
    if (pressed(LetterKey::F) && enabled() && !app->FrameStepPlayback())
        command(MDS_CMD_PASTE_AT_DIFFERENT_FRAME);

    PumpGlobalEnterRegister(app, input);
    if (enabled() && !app->CameraMode() && !app->PlaybackActive()) {
        if (pressed(LetterKey::X)) {
            if (app->CtrlModifierActive())
                editor::ApplyHistory(*app, main, panel::kRedoButton,
                                     editor::HistorySource::Shortcut);
            else
                SetBoneTool(*app, ViewportEditMode::Rotate);
        }
        if (pressed(LetterKey::Z)) {
            if (app->CtrlModifierActive())
                editor::ApplyHistory(*app, main, panel::kUndoButton,
                                     editor::HistorySource::Shortcut);
            else
                SetBoneTool(*app, ViewportEditMode::Move);
        }
        if (state.enterKeyState == key::Pressed && state.menuKeyState != key::Held)
            command(panel::kRegisterFrameButton);
        if (pressed(LetterKey::A))
            command(panel::kSelectAllBonesButton);
        if (pressed(LetterKey::S) && !app->CtrlModifierActive())
            command(panel::kSelectUnregisteredBonesButton);
        if (pressed(LetterKey::D))
            command(MDS_CMD_CENTER_POSITION_BIAS);
    }
    PumpEscStop(app, input);
    ConsumeNumpadViewPresets(app, input);
    if (pressed(LetterKey::R) && enabled() && !app->CameraMode() && !app->FrameStepPlayback())
        command(MDS_CMD_MULTIPLY_BONE_FRAMES);
}

void ConsumeKeyboardInput(MMDApp* app) {
    KeyboardInputContext input{};
    input.focus = GetFocus();
    input.focusNotInPanelEdit = !PumpPanelFocusChain(app, input.focus);
    ConsumeKeyboardInput(app, input);
}

} // namespace mikudancestudio
