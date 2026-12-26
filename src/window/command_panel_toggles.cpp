#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "file_dialog.hpp"
#include "window_commands.hpp"
#include "mikudancestudio/menu_commands.h"
#include <Windows.h>
#include <commctrl.h>

#include <cstdint>
#include <cstdio>

#include "mikudancestudio/bone_axis.hpp"
#include "mikudancestudio/scene_ownership.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "frame_key_selection.hpp"
#include "panel_input.hpp"

namespace mikudancestudio {

void ApplySceneLight(MMDApp* app) {
    app->Renderer()->device->SetLight(0, &app->SceneLight());
}

void EnableSceneLight(MMDApp* app) {
    app->Renderer()->device->LightEnable(0, TRUE);
}

static const char kMsgDelAccessoryJp[] =
    "\x83\x41\x83\x4E\x83\x5A\x83\x54\x83\x8A\x81\x46"
    "%s"
    "\x82\xF0\x8D\xED\x8F\x9C\x82\xB5\x82\xDC\x82\xB7\n"
    "\x83\x41\x83\x4E\x83\x5A\x83\x54\x83\x8A\x82\xCC\x83\x74\x83\x8C"
    "\x81\x5B\x83\x80\x83\x66\x81\x5B\x83\x5E\x82\xE0\x91\x53\x82\xC4"
    "\x8D\xED\x8F\x9C\x82\xB3\x82\xEA\x82\xDC\x82\xB7\n"
    "\x28\x82\xB1\x82\xCC\x91\x80\x8D\xEC\x82\xCD\x8C\xB3\x82\xC9"
    "\x96\xDF\x82\xB7\x8E\x96\x82\xCD\x82\xC5\x82\xAB\x82\xDC\x82\xB9"
    "\x82\xF1\x29\n\n"
    "\x8D\xED\x8F\x9C\x82\xB5\x82\xC4\x82\xE0\x82\xE6\x82\xEB\x82\xB5"
    "\x82\xA2\x82\xC5\x82\xB7\x82\xA9\x81\x48";
static const char kCaptionDelAccessoryJp[] =
    "\x83\x41\x83\x4E\x83\x5A\x83\x54\x83\x8A\x8D\xED\x8F\x9C";

static void DeleteSelectedAccessory(MMDApp* app, HWND hwnd) {
    const int selection =
        static_cast<int>(SendDlgItemMessageA(hwnd, panel::kAccessoryCombo, CB_GETCURSEL, 0, 0));
    const int slot = app->AccessorySlotForOrder(selection);
    if (slot < 0)
        return;

    app->state.enterKeyState = key::Pressed;
    const auto* accessory = app->AccessorySlot(slot);
    char text[256];
    if (app->EnglishUI()) {
        sprintf_s(text,
                  "Trying to delete Accessory(%s).\n"
                  "All flame data about this accessory will be deleted "
                  "too.\n(This operation cannot undo!!)\n\nAre you OK?",
                  accessory->name);
    } else {
        sprintf_s(text, kMsgDelAccessoryJp, accessory->name);
    }
    const std::uint32_t flags = app->FloatingWindow() ? (MB_OKCANCEL | MB_TOPMOST) : MB_OKCANCEL;
    const char* caption = app->EnglishUI() ? "delete accessory" : kCaptionDelAccessoryJp;
    if (MessageBoxA(hwnd, text, caption, flags) != IDOK) {
        return;
    }

    const int removedOrder = accessory->order;
    ReleaseAccessoryAndTrack(*app, slot);
    app->SceneModified() = 1;
    AllocateAccessoryTrack(*app, slot);

    SendDlgItemMessageA(hwnd, panel::kAccessoryCombo, CB_DELETESTRING, selection, 0);
    SendDlgItemMessageA(hwnd, panel::kRegisterScopeCombo, CB_DELETESTRING, selection + 4, 0);
    SendDlgItemMessageA(hwnd, panel::kAccessoryCombo, CB_SETCURSEL, 0, 0);
    for (auto* other : app->state.accessorySlots) {
        if (other && other->order > removedOrder)
            --other->order;
    }
    const int first = app->AccessorySlotForOrder(0);
    if (first < 0) {
        app->SelectedAccessorySlot() = 0;
        SendMessageA(GetDlgItem(hwnd, panel::kMainComboGround), CB_SETCURSEL, -1, 0);
    } else {
        SendMessageA(GetDlgItem(hwnd, panel::kAccessoryCombo), CB_SETCURSEL, 0, 0);
        app->SelectedAccessorySlot() = static_cast<std::uint8_t>(first);
        SyncAccessoryEditPanel(app);
    }
    SendMessageA(GetDlgItem(hwnd, panel::kAttachBoneCombo), CB_RESETCONTENT, 0, 0);
    for (int ctl = panel::kAccPosXEdit; ctl <= panel::kAccScaleEdit; ++ctl)
        panel::ReplaceEditText(hwnd, ctl, "");
    EnableMenuItem(GetMenu(hwnd), MDS_CMD_ACCESSORY_SETTINGS, MF_GRAYED);
    RebuildCameraModePanel(app);
    SendMessageA(GetDlgItem(hwnd, panel::kInterpCurveCombo), CB_DELETESTRING, 5, 0);
    SendMessageA(GetDlgItem(hwnd, panel::kInterpCurveCombo), CB_DELETESTRING, 4, 0);
    PostModelReload2(app);
    app->GlobalTrackSelected(GlobalTimelineTrack::Camera) = 0;
    SelectTimelineTrack(GlobalTimelineTrack::Camera);
    InvalidateRect(hwnd, nullptr, FALSE);
    InvalidateSelectionReadouts(app);
}

bool HandlePanelControl(MMDApp* app, HWND hwnd, std::uint16_t id) {
    const auto selectTool = [&](ViewportEditMode mode) {
        panel::ClearOtherBoneTools(hwnd, id);
        app->EditMode() = IsDlgButtonChecked(hwnd, id) ? mode : ViewportEditMode::None;
    };
    switch (id) {
    case panel::kResetCameraButton: {
        app->CameraPositionX() = 0.0f;
        app->CameraPositionZ() = 0.0f;
        app->CameraPitch() = 0.0f;
        app->CameraYaw() = 0.0f;
        app->CameraRoll() = 0.0f;
        if (app->CameraParentModel() < 0) {
            app->CameraPositionY() = 10.0f;
            app->CameraDistance() = -45.0f;
        } else {
            app->CameraPositionY() = 0.0f;
            app->CameraDistance() = 0.0f;
        }
        SelectTimelineTrack(GlobalTimelineTrack::Camera);
        PostViewRefresh(app);
        break;
    }

    case panel::kRegisterCameraButton: {
        app->SceneModified() = 1;
        editor::ClearGlobalKeySelection(*app);
        SelectTimelineTrack(GlobalTimelineTrack::Camera);
        RegisterCameraState(app, app->CurrentFrame());
        PanelPaint(app);
        SelectionReeval(app);
        break;
    }

    case panel::kResetLightButton: {
        app->ResetSceneLight();
        float* const direction = app->LightDirection();
        ApplySceneLight(app);
        EnableSceneLight(app);

        char buf[256];
        for (int ch = 0; ch < 3; ++ch) {
            sprintf_s(buf, 0x100, "%3d",
                      static_cast<int>(static_cast<double>(app->LightColor()[ch]) * 256.0));
            SetWindowTextA(GetDlgItem(hwnd, panel::kLightColorEditR + ch), buf);
        }
        for (int ax = 0; ax < 3; ++ax) {
            sprintf_s(buf, 0x100, "%+3.1f", static_cast<double>(direction[ax]));
            SetWindowTextA(GetDlgItem(hwnd, panel::kLightDirEditX + ax), buf);
        }
        for (int ch = 0; ch < 3; ++ch) {
            SendMessageA(GetDlgItem(hwnd, panel::kLightColorSliderR + ch), TBM_SETPOS, 1,
                         static_cast<LPARAM>(
                             static_cast<int>(static_cast<double>(app->LightColor()[ch]) * 256.0)));
        }
        for (int ax = 0; ax < 3; ++ax) {
            SendMessageA(
                GetDlgItem(hwnd, panel::kLightDirSliderX + ax), TBM_SETPOS, 1,
                static_cast<LPARAM>(static_cast<int>(static_cast<double>(direction[ax]) * 100.0)));
        }
        SelectTimelineTrack(GlobalTimelineTrack::Light);
        break;
    }

    case panel::kRegisterLightButton: {
        app->SceneModified() = 1;
        editor::ClearGlobalKeySelection(*app);
        SelectTimelineTrack(GlobalTimelineTrack::Light);
        RegisterLightState(app, app->CurrentFrame());
        PanelPaint(app);
        break;
    }

    case panel::kLoadAccessoryButton:
        files::Open(*app, files::Type::Accessory);
        break;

    case panel::kDeleteAccessoryButton: {
        DeleteSelectedAccessory(app, hwnd);
        break;
    }

    case panel::kAccessoryVisibleCheckbox:
    case panel::kAccessoryShadowCheckbox: {
        const auto slot = app->SelectedAccessorySlot();
        if (auto* accessory = app->AccessorySlot(slot)) {
            auto& enabled = id == panel::kAccessoryVisibleCheckbox ? accessory->visible
                                                                   : accessory->shadowEnabled;
            enabled = !enabled;
            CheckDlgButton(hwnd, id, enabled ? BST_CHECKED : BST_UNCHECKED);
            SelectAccessoryTimelineTrack(slot);
        }
        break;
    }
    case panel::kAccessoryAddBlendCheckbox:
        if (auto* accessory = app->AccessorySlot(app->SelectedAccessorySlot()))
            accessory->additiveBlend = !accessory->additiveBlend;
        break;

    case panel::kRegisterAccessoryButton: {
        for (int ctl = panel::kAccPosXEdit; ctl <= panel::kAccScaleEdit; ++ctl) {
            CommitEditControl(app, GetDlgItem(hwnd, ctl));
        }
        app->SceneModified() = 1;
        const std::uint8_t idx = app->SelectedAccessorySlot();
        if (app->AccessorySlot(idx) == nullptr) {
            break;
        }
        editor::ClearGlobalKeySelection(*app);
        SelectAccessoryTimelineTrack(idx);
        RegisterAccessoryKey(app, app->CurrentFrame(), idx);
        PanelPaint(app);
        break;
    }

    case panel::kBoneSelectRadio:
        selectTool(ViewportEditMode::Bone);
        break;
    case panel::kBoxSelectRadio:
        selectTool(ViewportEditMode::BoneBox);
        break;
    case panel::kBoneMoveRadio:
        selectTool(ViewportEditMode::Move);
        break;
    case panel::kBoneRotateRadio:
        selectTool(ViewportEditMode::Rotate);
        break;

    case panel::kSelectAllBonesButton: {
        if (auto* model = app->SelectedModel()) {
            for (std::uint32_t i = 0; i < model->boneCount; ++i) {
                const auto& bone = model->boneTable[i];
                if (bone.type <= mdl::BoneType::Effector || mdl::HasFixedRotationAxis(bone))
                    model->boneSelection[i] = 1;
            }
        }
        CheckDlgButton(hwnd, panel::kBoneSelectRadio, BST_CHECKED);
        SendMessageA(hwnd, WM_COMMAND, panel::kBoneSelectRadio, 0);
        RebuildTimelineTrackPanel(app);
        InvalidateSelectionReadouts(app);
        break;
    }

    case panel::kResetBonePoseButton: {
        ResetSelectedBonePose(app);
        break;
    }

    case panel::kCopyBonePoseButton: {
        CopySelectedBonePose(app, hwnd);
        break;
    }

    case panel::kBonePasteButton: {
        PasteCopiedBonePose(app, hwnd);
        break;
    }

    case panel::kBoneReversePasteButton: {
        PasteMirroredBonePose(app, hwnd);
        break;
    }

    default:
        return false;
    }
    return true;
}

} // namespace mikudancestudio
