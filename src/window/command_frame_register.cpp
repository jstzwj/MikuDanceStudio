#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikudancestudio/menu_commands.h"
#include <Windows.h>

#include <commctrl.h>
#include <cstdint>
#include <cstdio>

#include "window_commands.hpp"
#include "panel_input.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "frame_key_selection.hpp"
#include "slider_position.hpp"

namespace mikudancestudio {

void JumpPrevKeyframe(MMDApp* app);
void JumpNextKeyframe(MMDApp* app);
void ApplyCameraReferenceModeChange(MMDApp* app, int oldMode);

void panel::ShowMorphWeight(HWND window, const MorphRow& row, float weight) {
    SendDlgItemMessageA(window, row.weight.slider, TBM_SETPOS, TRUE,
                        SliderPositionInHundredths(weight));
    char text[64];
    sprintf_s(text, "%5.4f", weight);
    SetDlgItemTextA(window, row.weight.edit, text);
}

namespace {

void StepMorph(mdl::ModelRecord& model, HWND window, const panel::MorphRow& row, bool next) {
    const int lane = row.weight.morphLane;
    const int count = static_cast<int>(model.morphCount);
    const int current = model.selectedMorphs[lane];
    if (!model.morphs || current < 0 || current >= count ||
        (current == 0 && model.physicsMode != 2))
        return;

    int index = current;
    for (int step = 1; step < count; ++step) {
        index = (index + (next ? 1 : count - 1)) % count;
        if (model.morphs[index].panel != static_cast<mdl::MorphPanel>(lane + 1))
            continue;

        model.selectedMorphs[lane] = index;
        const HWND combo = GetDlgItem(window, row.combo);
        const auto items = SendMessageA(combo, CB_GETCOUNT, 0, 0);
        const auto selected = SendMessageA(combo, CB_GETCURSEL, 0, 0);
        const auto target = next ? (selected == items - 1 ? 0 : selected + 1)
                                 : (selected == 0 ? items - 1 : selected - 1);
        SendMessageA(combo, CB_SETCURSEL, target, 0);
        panel::ShowMorphWeight(window, row, model.morphs[index].value);
        return;
    }
}

void RegisterMorph(MMDApp& app, int lane) {
    app.SceneModified() = 1;
    if (auto* model = app.SelectedModel()) {
        mdl::ClearModelKeySelection(*model);
        RegisterMorphKeyCurrent(model, model->selectedMorphs[lane], app.CurrentFrame());
        if (app.LastRegisteredFrame() < model->maxFrame)
            app.LastRegisteredFrame() = model->maxFrame;
        PanelPaint(&app);
    }
}

bool HandleMorphButton(MMDApp& app, HWND window, std::uint16_t id) {
    for (const auto& row : panel::kMorphRows) {
        if (id == row.registerButton) {
            RegisterMorph(app, row.weight.morphLane);
            return true;
        }
        if (id == row.previous || id == row.next) {
            if (auto* model = app.SelectedModel())
                StepMorph(*model, window, row, id == row.next);
            return true;
        }
    }
    return false;
}

} // namespace

bool HandleFrameRegisterControl(MMDApp* app, HWND hwnd, std::uint16_t id) {
    switch (id) {

    case panel::kRegisterFrameButton: {
        auto* model = app->SelectedModel();
        if (!model)
            break;
        app->SceneModified() = 1;
        RegisterSelectedBoneKeys(model, app->CurrentFrame(), app->PlaybackPhysicsMode());
        if (app->LastRegisteredFrame() < model->maxFrame)
            app->LastRegisteredFrame() = model->maxFrame;
        PanelPaint(app);
        SelectionReeval(app);
        break;
    }

    case panel::kSelectUnregisteredBonesButton: {
        if (app->SelectedModel() == nullptr) {
            break;
        }
        SendMessageA(GetDlgItem(hwnd, panel::kBoneSelectRadio), BM_SETCHECK, 1, 0);
        SendMessageA(hwnd, WM_COMMAND, panel::kBoneSelectRadio, 0);
        auto* model = app->SelectedModel();
        model->selectedBone = -1;
        for (std::uint32_t i = 0; i < model->boneCount; ++i)
            model->boneSelection[i] = model->bonePhysicsState[i] != 0;
        RebuildTimelineTrackPanel(app);
        InvalidateSelectionReadouts(app);
        break;
    }

    case panel::kCameraRefBoneCheckbox: {
        if (SendMessageA(GetDlgItem(hwnd, panel::kCameraRefBoneCheckbox), BM_GETCHECK, 0, 0) == 1) {
            const int oldMode = static_cast<int>(app->CameraReferenceMode());
            app->CameraReferenceMode() = CameraAttachmentReference::SelectedBone;
            SendMessageA(GetDlgItem(hwnd, panel::kCameraRefModelCheckbox), BM_SETCHECK, 0, 0);
            if (app->CameraMode() == 0)
                ApplyCameraReferenceModeChange(app, oldMode);
        } else {

            const int oldMode = static_cast<int>(app->CameraReferenceMode());
            app->CameraReferenceMode() = CameraAttachmentReference::None;
            if (app->CameraMode() == 0)
                ApplyCameraReferenceModeChange(app, oldMode);
        }
        break;
    }

    case panel::kNextKeyframeButton:
        JumpNextKeyframe(app);
        break;
    case panel::kPreviousKeyframeButton:
        JumpPrevKeyframe(app);
        break;

    case panel::kFollowCameraCheckbox: {
        if (SendMessageA(GetDlgItem(hwnd, panel::kFollowCameraCheckbox), BM_GETCHECK, 0, 0) == 1) {

            app->state.followCameraEnabled = 1;
            app->ViewOffsetX() = 0.0f;
            app->ViewOffsetY() = 0.0f;
            CheckMenuItem(GetMenu(hwnd), MDS_CMD_TOGGLE_CAMERA_TRACKING, MF_CHECKED);
            RefreshGlobalTracks(app);
            if (app->CameraMode() == 0) {
                app->CameraAttachmentTransformSuppressed() = 0;
                PostModelReload(app);
            }
            InvalidateSelectionReadouts(app);
        } else {

            app->state.followCameraEnabled = 0;
            CheckMenuItem(GetMenu(hwnd), MDS_CMD_TOGGLE_CAMERA_TRACKING, MF_UNCHECKED);
            if (app->CameraMode() == 0) {
                const std::int32_t sel = app->CameraParentModel();
                if (sel == app->SelectedModelSlot() && sel >= 0) {
                    app->CameraAttachmentTransformSuppressed() = 0;
                    PostModelReload(app);
                }
            }
            InvalidateSelectionReadouts(app);
        }
        break;
    }

    case panel::kFirstFrameButton:
        JumpToFrame(*app, 0);
        break;
    case panel::kLastFrameButton:
        JumpToFrame(*app, app->LastRegisteredFrame());
        break;

    case panel::kEditOffCheckbox:
    case panel::kEditMode1Checkbox:
    case panel::kEditMode2Checkbox:
        for (int button = panel::kEditOffCheckbox; button <= panel::kEditMode2Checkbox; ++button)
            CheckDlgButton(hwnd, button, button == id ? BST_CHECKED : BST_UNCHECKED);
        app->SelfShadowMode() = id - panel::kEditOffCheckbox;
        SelectTimelineTrack(GlobalTimelineTrack::SelfShadow);
        break;

    case panel::kRegisterSelfShadowButton: {
        CommitSelfShadowRange(*app, hwnd);
        app->SceneModified() = 1;
        editor::ClearGlobalKeySelection(*app);
        RegisterSelfShadowState(app, app->state.currentFrame);
        SelectTimelineTrack(GlobalTimelineTrack::SelfShadow);
        PanelPaint(app);
        break;
    }

    default:
        return HandleMorphButton(*app, hwnd, id);
    }
    return true;
}

} // namespace mikudancestudio
