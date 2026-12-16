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

namespace mikudancestudio {

namespace {

// The 0x220..0x226 / 0x22A probes run against the floating viewport
// window when one exists (x64 0x44EB00..0x44EB23 / 0x44ECD7).
HWND PanelEditOwner(MMDApp* app) {
    HWND owner = app->FloatingWindow();
    return owner != nullptr ? owner : static_cast<HWND>(app->Hwnd());
}

} // namespace

// ---------------------------------------------------------------------------
// G12 - panel focus chain (x86 0x471342..0x471EB5, x64 0x44DEF6..0x44ED16).
// `focus` is the GetFocus() snapshot the pump caches before any block runs
// (x64 0x44DEF8).  Returns true when the focus ended up being inside one
// of the panel edits, i.e. the inverse of the r13 flag the segments below
// receive as focusNotInPanelEdit.
// ---------------------------------------------------------------------------
bool PumpPanelFocusChain(MMDApp* app, HWND focus) {
    auto& state = app->state;
    const HWND main = static_cast<HWND>(app->Hwnd());
    const HWND owner = PanelEditOwner(app);
    const bool tab = state.tabKeyState == key::Pressed; // +0x80 cell
    const bool shift = app->ShiftModifierActive();      // +0x24 cell
    const bool cameraMode = app->CameraMode() != 0;     // +0x2F8 byte
    bool notInEdit = true;                              // bl at 0x44DEF6

    const auto focusIs = [&](HWND on, int id) { return GetDlgItem(on, id) == focus; };
    // SetFocus + optional select-all + optional beep; the original
    // re-fetches GetDlgItem before every call, kept.
    const auto moveTo = [&](HWND on, int id, bool selectAll, bool beep) {
        SetFocus(GetDlgItem(on, id));
        if (selectAll) {
            const LRESULT len = GetWindowTextLengthA(GetDlgItem(on, id));
            SendMessageA(GetDlgItem(on, id), EM_SETSEL, 0, len);
        }
        if (beep)
            MessageBeep(0);
    };
    // The 0x1DA / 0x1C1 / 0x1DB / 0x1C2 rows park focus on the panel root
    // control (id 0) when any arrow key fires (order: LEFT, RIGHT, UP,
    // DOWN - independent ifs, several can fire in one frame).
    const auto arrowsToPanelRoot = [&]() {
        if (state.leftKeyState == key::Pressed)
            SetFocus(GetDlgItem(main, 0));
        if (state.rightKeyState == key::Pressed)
            SetFocus(GetDlgItem(main, 0));
        if (state.upKeyState == key::Pressed)
            SetFocus(GetDlgItem(main, 0));
        if (state.downKeyState == key::Pressed)
            SetFocus(GetDlgItem(main, 0));
    };

    // ---- 0x44DF19: frame-scale edits 0x199 <-> 0x19A ----------------------
    if (focusIs(main, panel::kPlayStartFrameEdit)) {
        if (tab)
            moveTo(main, panel::kPlayStopFrameEdit, true, false);
        notInEdit = false;
    }
    if (focusIs(main, panel::kPlayStopFrameEdit)) {
        if (tab)
            moveTo(main, panel::kPlayStartFrameEdit, true, false);
        notInEdit = false;
    }
    // ---- 0x44E00F: play-button row edit 0x198 -> 0x199 (with beep) --------
    if (focusIs(main, panel::kPlayButton)) {
        if (tab)
            moveTo(main, panel::kPlayStartFrameEdit, true, true);
        notInEdit = false;
    }
    // ---- 0x44E0B1: frame edit 0x1A1 is gated but has no TAB move ----------
    if (focusIs(main, panel::kCurrentFrameEdit))
        notInEdit = false;
    // ---- 0x44E0C8 / 0x44E142: 0x1A9 <-> 0x1AA -----------------------------
    if (focusIs(main, panel::kRangeStartEdit)) {
        if (tab)
            moveTo(main, panel::kRangeStopEdit, true, false);
        notInEdit = false;
    }
    if (focusIs(main, panel::kRangeStopEdit)) {
        if (tab)
            moveTo(main, panel::kRangeStartEdit, true, false);
        notInEdit = false;
    }
    // ---- 0x44E1C9: 0x19F -> 0x1A9 (camera mode, select-all) or 0x1A8 ------
    if (focusIs(main, panel::kSelectRangeButton)) {
        if (tab) {
            if (cameraMode)
                moveTo(main, panel::kRangeStartEdit, true, true);
            else
                moveTo(main, panel::kExpandShrinkButton, false, true);
        }
        notInEdit = false;
    }
    // ---- 0x44E281: 0x1A8 -> 0x1A9 ----------------------------------------
    if (focusIs(main, panel::kExpandShrinkButton)) {
        if (tab)
            moveTo(main, panel::kRangeStartEdit, true, false);
        notInEdit = false;
    }

    const int id = GetDlgCtrlID(focus);
    const auto cycleFields = [&](HWND window, int first, int last, int wrap) {
        if (!focus || id < first || id > last || !focusIs(window, id))
            return;
        notInEdit = false;
        if (!tab)
            return;
        const int next = shift ? (id == first ? wrap : id - 1) : (id == wrap ? first : id + 1);
        moveTo(window, next, true, false);
        // On forward wrap MMD explicitly commits opacity again after moving focus.
        if (!shift && id == panel::kAccOpacityEdit)
            CommitEditControl(app, focus);
    };
    cycleFields(main, panel::kLightColorEditR, panel::kLightDirEditZ, panel::kLightDirEditZ);
    cycleFields(main, panel::kAccPosXEdit, panel::kAccOpacityEdit, panel::kAccOpacityEdit);
    if (focusIs(main, panel::kMorphEdit0) || focusIs(main, panel::kMorphEdit1) ||
        focusIs(main, panel::kMorphEdit2) || focusIs(main, panel::kMorphEdit3) ||
        focusIs(main, panel::kSelfShadowRangeEdit))
        notInEdit = false;

    if (focusIs(main, panel::kMainComboGround)) {
        if (tab)
            moveTo(main, panel::kAttachBoneCombo, false, true);
        arrowsToPanelRoot();
        notInEdit = false;
    }
    if (focusIs(main, panel::kMainComboNormal)) {
        if (tab)
            moveTo(main, panel::kBoneRegisterCombo, false, true);
        arrowsToPanelRoot();
        notInEdit = false;
    }
    if (focusIs(main, panel::kAttachBoneCombo)) {
        if (tab)
            moveTo(main, panel::kAccPosXEdit, true, true);
        arrowsToPanelRoot();
        notInEdit = false;
    }
    if (focusIs(main, panel::kBoneRegisterCombo)) {
        if (tab)
            moveTo(main, panel::kMainComboNormal, false, true);
        arrowsToPanelRoot();
        notInEdit = false;
    }

    // ---- 0x44EAF0 loop: 0x220..0x226 on the panel owner ------------------
    // The chain end depends on the mode: 0x226 in camera/accessory mode,
    // 0x225 in model mode (the extra edit only exists there).
    cycleFields(owner, panel::kReadoutPosXEdit, panel::kReadoutDistEdit,
                cameraMode ? panel::kReadoutDistEdit : panel::kReadoutRotZEdit);
    if (focusIs(owner, panel::kGotoFrameEdit))
        notInEdit = false;

    return !notInEdit;
}

void PumpInterpolationToggle(MMDApp* app, const KeyboardInputContext& input) {
    if (app->state.keyState221 != key::Pressed || app->PlaybackActive() ||
        !input.AllowsShortcuts(*app))
        return;
    const HWND main = app->MainWindow();
    const int id = panel::kAutoInterpolationCheckbox;
    CheckDlgButton(main, id,
                   IsDlgButtonChecked(main, id) == BST_CHECKED ? BST_UNCHECKED : BST_CHECKED);
}

void PumpDeleteRebuild(MMDApp* app, const KeyboardInputContext& input) {
    const HWND main = app->MainWindow();
    if (input.focus != main || !input.focusNotInPanelEdit || app->PlaybackActive() ||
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
    cycle(app->state.keyState226);
}

void PumpFullscreenKeys(MMDApp* app, const KeyboardInputContext& input) {
    const auto& state = app->state;
    if (!input.focusNotInPanelEdit || !ViewportInputEnabled(*app))
        return;
    if (!app->FrameStepPlayback() && state.menuKeyState == key::Held &&
        state.enterKeyState == key::Pressed) {
        app->FullscreenMode() = !app->FullscreenMode();
        ApplyFullscreenWindowState(app);
        PostDeviceReset(app);
    }
    if (app->FullscreenMode() && ViewportInputEnabled(*app) && state.escKeyState == key::Pressed) {
        app->FullscreenMode() = 0;
        ApplyFullscreenWindowState(app);
        PostDeviceReset(app);
    }
}

void PumpGlobalEnterRegister(MMDApp* app, const KeyboardInputContext& input) {
    if (app->state.enterKeyState != key::Pressed || app->state.menuKeyState == key::Held ||
        !app->CameraMode() || app->PlaybackActive() || !input.AllowsShortcuts(*app))
        return;
    app->SceneModified() = 1;
    editor::ClearGlobalKeySelection(*app);

    const std::int32_t frame = app->CurrentFrame(); // 0x980
    if (app->GlobalTrackSelected(GlobalTimelineTrack::Camera) != 0)
        RegisterCameraState(app, frame); // 0x410560
    if (app->GlobalTrackSelected(GlobalTimelineTrack::Light) != 0)
        RegisterLightState(app, frame); // 0x411630
    if (app->GlobalTrackSelected(GlobalTimelineTrack::SelfShadow) != 0)
        RegisterSelfShadowState(app, frame); // 0x411DF0
    if (app->GlobalTrackSelected(GlobalTimelineTrack::Gravity) != 0)
        RegisterGravityKeyCurrent(app, frame); // 0x412B20
    for (int slot = 0; slot < mdl::kAccessorySlotCount; ++slot) {
        mdl::AccessoryRecord* accessory = app->AccessorySlot(slot);
        if (accessory != nullptr && accessory->rowSelected != 0)
            RegisterAccessoryKey(app, frame, slot); // 0x413CB0
    }
    PanelPaint(app); // 0x414610
    SelectionReeval(app);
}

void PumpEscStop(MMDApp* app, const KeyboardInputContext& input) {
    if (ViewportInputEnabled(*app) && app->FrameStepPlayback() &&
        app->state.escKeyState == key::Pressed && input.focusNotInPanelEdit)
        FinishAviRecord(app);
}

} // namespace mikudancestudio
