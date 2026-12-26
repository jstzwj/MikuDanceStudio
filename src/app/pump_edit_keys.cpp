// Panel focus traversal and edit-key actions used by the keyboard sequencer.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <cstdint>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "pump_input.hpp"
#include "../window/frame_key_selection.hpp"
#include "../window/window_commands.hpp"

namespace mikudancestudio {

namespace {

void FocusField(HWND window, int id) {
    const HWND field = GetDlgItem(window, id);
    SetFocus(field);
    SendMessageA(field, EM_SETSEL, 0, GetWindowTextLengthA(field));
}

void CycleFields(MMDApp& app, HWND window, HWND focus, int id, int first, int last) {
    if (app.state.tabKeyState != key::Pressed)
        return;
    if (app.ShiftModifierActive()) {
        FocusField(window, id == first ? last : id - 1);
    } else {
        FocusField(window, id == last ? first : id + 1);
        // Opacity is committed once more after the forward wrap to position X.
        if (id == panel::kAccOpacityEdit)
            CommitEditControl(&app, focus);
    }
}

void NavigateCombo(MMDApp& app, int next) {
    const auto& state = app.state;
    const HWND main = app.MainWindow();
    if (state.tabKeyState == key::Pressed) {
        if (next == panel::kAccPosXEdit)
            FocusField(main, next);
        else
            SetFocus(GetDlgItem(main, next));
        MessageBeep(0);
    }
    for (int arrow :
         {state.leftKeyState, state.rightKeyState, state.upKeyState, state.downKeyState})
        if (arrow == key::Pressed)
            SetFocus(GetDlgItem(main, 0));
}

} // namespace

bool PumpPanelFocusChain(MMDApp* app, HWND focus) {
    if (!focus)
        return false;
    const int id = GetDlgCtrlID(focus);
    const HWND main = app->MainWindow();
    const HWND viewport = app->ViewportWindow();
    if (id >= panel::kReadoutPosXEdit && id <= panel::kReadoutDistEdit) {
        if (focus != GetDlgItem(viewport, id))
            return false;
        const int last = app->CameraMode() ? panel::kReadoutDistEdit : panel::kReadoutRotZEdit;
        CycleFields(*app, viewport, focus, id, panel::kReadoutPosXEdit, last);
        return true;
    }
    if (id == panel::kGotoFrameEdit)
        return focus == GetDlgItem(viewport, id);
    if (focus != GetDlgItem(main, id))
        return false;

    const bool tab = app->state.tabKeyState == key::Pressed;
    if (id >= panel::kLightColorEditR && id <= panel::kLightDirEditZ) {
        CycleFields(*app, main, focus, id, panel::kLightColorEditR, panel::kLightDirEditZ);
        return true;
    }
    if (id >= panel::kAccPosXEdit && id <= panel::kAccOpacityEdit) {
        CycleFields(*app, main, focus, id, panel::kAccPosXEdit, panel::kAccOpacityEdit);
        return true;
    }

    switch (id) {
    case panel::kPlayStartFrameEdit:
    case panel::kPlayStopFrameEdit:
        if (tab)
            FocusField(main, id == panel::kPlayStartFrameEdit ? panel::kPlayStopFrameEdit
                                                              : panel::kPlayStartFrameEdit);
        break;
    case panel::kPlayButton:
        if (tab) {
            FocusField(main, panel::kPlayStartFrameEdit);
            MessageBeep(0);
        }
        break;
    case panel::kRangeStartEdit:
    case panel::kRangeStopEdit:
        if (tab)
            FocusField(main, id == panel::kRangeStartEdit ? panel::kRangeStopEdit
                                                          : panel::kRangeStartEdit);
        break;
    case panel::kSelectRangeButton:
    case panel::kExpandShrinkButton:
        if (tab) {
            if (id == panel::kSelectRangeButton && !app->CameraMode())
                SetFocus(GetDlgItem(main, panel::kExpandShrinkButton));
            else
                FocusField(main, panel::kRangeStartEdit);
            MessageBeep(0);
        }
        break;
    case panel::kMainComboGround:
        NavigateCombo(*app, panel::kAttachBoneCombo);
        break;
    case panel::kAttachBoneCombo:
        NavigateCombo(*app, panel::kAccPosXEdit);
        break;
    case panel::kMainComboNormal:
        NavigateCombo(*app, panel::kBoneRegisterCombo);
        break;
    case panel::kBoneRegisterCombo:
        NavigateCombo(*app, panel::kMainComboNormal);
        break;
    case panel::kCurrentFrameEdit:
    case panel::kFovEdit:
    case panel::kMorphEdit0:
    case panel::kMorphEdit1:
    case panel::kMorphEdit2:
    case panel::kMorphEdit3:
    case panel::kSelfShadowRangeEdit:
        break;
    default:
        return false;
    }
    return true;
}

void PumpInterpolationToggle(MMDApp* app, const KeyboardInputContext& input) {
    if (app->state.autoInterpolationKeyState != key::Pressed || app->PlaybackActive() ||
        !input.AllowsShortcuts(*app))
        return;
    const HWND main = app->MainWindow();
    const int id = panel::kAutoInterpolationCheckbox;
    CheckDlgButton(main, id,
                   IsDlgButtonChecked(main, id) == BST_CHECKED ? BST_UNCHECKED : BST_CHECKED);
}

void PumpDeleteRebuild(MMDApp* app, const KeyboardInputContext& input) {
    const HWND main = app->MainWindow();
    if (!input.AllowsMainWindowCommands(*app) || app->PlaybackActive() ||
        app->state.deleteKeyState != key::Pressed)
        return;
    // An earlier command can transfer focus to a frame edit in this same pass.
    const HWND current = GetFocus();
    for (int id : {panel::kRangeStopEdit, panel::kRangeStartEdit, panel::kCurrentFrameEdit,
                   panel::kPlayStopFrameEdit, panel::kPlayStartFrameEdit}) {
        if (GetDlgItem(main, id) == current)
            return;
    }
    DeleteMarkedKeyframes(app);
}

void PumpTabCycle(MMDApp* app, const KeyboardInputContext& input) {
    const auto cycle = [&](int state) {
        if (state != key::Pressed || !input.AllowsShortcuts(*app) || app->PlaybackActive() ||
            app->EnglishNameDialog())
            return;
        const HWND combo = GetDlgItem(app->MainWindow(), panel::kMainComboModel);
        int index = static_cast<int>(SendMessageA(combo, CB_GETCURSEL, 0, 0));
        if (app->ShiftModifierActive()) {
            if (--index < 0)
                index = static_cast<int>(SendMessageA(combo, CB_GETCOUNT, 0, 0)) - 1;
        } else if (++index >= SendMessageA(combo, CB_GETCOUNT, 0, 0)) {
            index = 0;
        }
        SendMessageA(combo, CB_SETCURSEL, index, 0);
        ApplyModelComboSelection(app);
    };
    cycle(app->state.tabKeyState);
    cycle(app->state.modelCycleKeyState);
}

void PumpFullscreenKeys(MMDApp* app, const KeyboardInputContext& input) {
    const auto& state = app->state;
    if (!input.focusNotInPanelEdit || !ViewportInputEnabled(*app))
        return;
    if (!app->FrameStepPlayback() && state.menuKeyState == key::Held &&
        state.enterKeyState == key::Pressed) {
        SetFullscreenMode(*app, !app->FullscreenMode());
    }
    if (app->FullscreenMode() && ViewportInputEnabled(*app) && state.escKeyState == key::Pressed)
        SetFullscreenMode(*app, false);
}

void PumpGlobalEnterRegister(MMDApp* app, const KeyboardInputContext& input) {
    if (app->state.enterKeyState != key::Pressed || app->state.menuKeyState == key::Held ||
        !app->CameraMode() || app->PlaybackActive() || !input.AllowsShortcuts(*app))
        return;
    app->SceneModified() = 1;
    editor::ClearGlobalKeySelection(*app);

    const std::int32_t frame = app->CurrentFrame();
    if (app->GlobalTrackSelected(GlobalTimelineTrack::Camera) != 0)
        RegisterCameraState(app, frame);
    if (app->GlobalTrackSelected(GlobalTimelineTrack::Light) != 0)
        RegisterLightState(app, frame);
    if (app->GlobalTrackSelected(GlobalTimelineTrack::SelfShadow) != 0)
        RegisterSelfShadowState(app, frame);
    if (app->GlobalTrackSelected(GlobalTimelineTrack::Gravity) != 0)
        RegisterGravityKeyCurrent(app, frame);
    for (int slot = 0; slot < mdl::kAccessorySlotCount; ++slot) {
        mdl::AccessoryRecord* accessory = app->AccessorySlot(slot);
        if (accessory != nullptr && accessory->rowSelected != 0)
            RegisterAccessoryKey(app, frame, slot);
    }
    RefreshFrameSelection(*app);
}

void PumpEscStop(MMDApp* app, const KeyboardInputContext& input) {
    if (ViewportInputEnabled(*app) && app->FrameStepPlayback() &&
        app->state.escKeyState == key::Pressed && input.focusNotInPanelEdit)
        FinishAviRecord(app);
}

} // namespace mikudancestudio
