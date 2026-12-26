#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "window_commands.hpp"
#include "menu_state.hpp"
#include "../render/shadow_resources.hpp"

#include <cstdlib>

#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/menu_commands.h"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "mikudancestudio/ported_funcs.hpp"

namespace mikudancestudio {
namespace {

// MMD uses a different coefficient on X. The 64-bit build rounds the
// product before division, while the 32-bit build rounds only at the end.
float ResetRotationRadians(float degrees, bool xAxis) {
#if defined(_M_X64)
    const float coefficient = xAxis ? 3.141594886779785f : -3.141592025756836f;
    return degrees * coefficient / 180.0f;
#else
    const double coefficient = xAxis ? 3.141594886779785 : -3.141592025756836;
    return static_cast<float>(degrees * coefficient / 180.0);
#endif
}

void ResetBoneRotation(MMDApp& app, mdl::BoneRecord& bone, int axis) {
    float& x = app.BoneRotationEditDegreesX();
    float& y = app.BoneRotationEditDegreesY();
    float& z = app.BoneRotationEditDegreesZ();
    x = axis == 0 ? 0.0f : ResetRotationRadians(x, true);
    y = axis == 1 ? 0.0f : ResetRotationRadians(y, false);
    z = axis == 2 ? 0.0f : ResetRotationRadians(z, false);

    d3dx::D3DXMATRIXF rotation, component;
    d3dx::Api::rotZ(&rotation, z);
    d3dx::Api::rotX(&component, x);
    d3dx::Api::multiply(&rotation, &rotation, &component);
    d3dx::Api::rotY(&component, y);
    d3dx::Api::multiply(&rotation, &rotation, &component);
    d3dx::Api::quatFromMatrix(bone.rotQuat, &rotation);
}

enum class Transform {
    Position,
    Rotation
};

void ResetAxis(MMDApp& app, Transform transform, int axis) {
    if (app.CameraMode()) {
        auto* values =
            transform == Transform::Position ? app.CameraPosition() : app.CameraRotation();
        values[axis] = 0.0f;
        SelectTimelineTrack(GlobalTimelineTrack::Camera);
    } else if (auto* model = app.SelectedModel()) {
        const int bone = model->selectedBone;
        if (bone >= 0) {
            PushBoneEditUndo(&app);
            if (transform == Transform::Position)
                model->boneTable[bone].trans[axis] = 0.0f;
            else
                ResetBoneRotation(app, model->boneTable[bone], axis);
            model->bonePhysicsState[bone] = 1;
        }
    }
    PostViewRefresh(&app);
}

void ToggleModelEdit(MMDApp& app) {
    const int selection = app.CameraMode() ? app.MainModelComboSelection() : 0;
    if (app.CameraMode() && selection == 0) {
        SendMessageA(app.MainWindow(), WM_COMMAND, panel::kLoadModelButton, 0);
        return;
    }
    SendDlgItemMessageA(app.MainWindow(), panel::kMainComboModel, CB_SETCURSEL, selection, 0);
    ApplyModelComboSelection(&app);
}

void ResizeShadowMap(D3DRenderer& renderer, HWND window) {
    const bool large = IsDlgButtonChecked(window, panel::kSelfShadowCheckbox) == BST_CHECKED;
    renderer.renderTargetWidth = renderer.renderTargetHeight = large ? 4096 : 2048;
    ReleaseShadowResources(renderer);
}

} // namespace

void JumpToFrame(MMDApp& app, int frame) {
    app.CurrentFrame() = frame;
    RefreshAfterFrameApply(&app);
    PostViewRefresh(&app);
    SetDlgItemInt(app.MainWindow(), panel::kCurrentFrameEdit, app.CurrentFrame(), TRUE);
}

void GoToEnteredFrame(MMDApp& app, HWND window) {
    char text[10]{};
    GetDlgItemTextA(window, panel::kGotoFrameEdit, text, sizeof text);
    const int frame = std::atoi(text);
    JumpToFrame(app, frame < 0 ? 0 : frame);
}

void ToggleInformation(MMDApp& app) {
    app.FpsOverlayEnabled() = !app.FpsOverlayEnabled();
    if (app.FpsOverlayEnabled()) {
        app.FpsOverlayElapsedSeconds() = 0.0f;
        app.FpsOverlayFrameCount() = 0;
    }
    CheckMenuItem(GetMenu(app.MainWindow()), MDS_CMD_TOGGLE_INFORMATION,
                  app.FpsOverlayEnabled() ? MF_CHECKED : MF_UNCHECKED);
}

void ToggleModelTransparency(MMDApp& app) {
    auto& transparent = app.state.characterTransparentMode;
    menu::ToggleFlag(app.MainWindow(), MDS_CMD_TOGGLE_MODEL_TRANSPARENCY, transparent);
    for (int slot = 0; slot < kModelSlotCount; ++slot) {
        if (auto* model = app.ModelSlot(slot))
            model->displayState = transparent;
    }
}

void ToggleCoordinateAxis(MMDApp& app) {
    app.GroundGridEnabled() = !app.GroundGridEnabled();
    CheckMenuItem(GetMenu(app.MainWindow()), MDS_CMD_TOGGLE_COORDINATE_AXIS,
                  app.GroundGridEnabled() ? MF_CHECKED : MF_UNCHECKED);
}

void ToggleLowPower(MMDApp& app, HWND checkboxOwner) {
    const HMENU menu = GetMenu(app.MainWindow());
    const bool enabled = !(GetMenuState(menu, MDS_CMD_TOGGLE_LOW_POWER, MF_BYCOMMAND) & MF_CHECKED);
    CheckMenuItem(menu, MDS_CMD_TOGGLE_LOW_POWER, enabled ? MF_CHECKED : MF_UNCHECKED);
    if (checkboxOwner)
        CheckDlgButton(checkboxOwner, panel::kFrameVolumeCheckbox,
                       enabled ? BST_CHECKED : BST_UNCHECKED);
    app.FrameVolumeControlEnabled() = enabled;
}

bool HandleViewportCommand(MMDApp& app, HWND window, std::uint16_t id) {
    switch (id) {
    case panel::kModelEditToggle:
        ToggleModelEdit(app);
        break;
    case panel::kResetPositionXButton:
    case panel::kResetPositionYButton:
    case panel::kResetPositionZButton:
        ResetAxis(app, Transform::Position, id - panel::kResetPositionXButton);
        break;
    case panel::kResetRotationXButton:
    case panel::kResetRotationYButton:
    case panel::kResetRotationZButton:
        ResetAxis(app, Transform::Rotation, id - panel::kResetRotationXButton);
        break;
    case panel::kCameraDistanceButton:
        if (app.CameraMode()) {
            app.CameraDistance() = 0.0f;
            if (window == app.MainWindow())
                SelectTimelineTrack(GlobalTimelineTrack::Camera);
        }
        PostViewRefresh(&app);
        break;
    case panel::kInfoCheckbox:
        ToggleInformation(app);
        break;
    case panel::kFrameVolumeCheckbox:
        ToggleLowPower(app, nullptr);
        break;
    case panel::kGoToFrameButton:
        GoToEnteredFrame(app, window);
        break;
    case panel::kSetGoToFrameButton:
        SetDlgItemInt(window, panel::kGotoFrameEdit, app.CurrentFrame(), TRUE);
        break;
    case panel::kSelfShadowCheckbox:
        ResizeShadowMap(*app.Renderer(), window);
        break;
    case panel::kCoordAxisCheckbox:
        ToggleCoordinateAxis(app);
        break;
    default:
        return false;
    }
    return true;
}

void DispatchSeparateWindowCommand(MMDApp* app, unsigned short id) {
    HandleViewportCommand(*app, app->FloatingWindow(), id);
}

} // namespace mikudancestudio
