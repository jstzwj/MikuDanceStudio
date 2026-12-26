#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/view_preset_angles.hpp"

#include "pump_input.hpp"

namespace mikudancestudio {

// Sibling-TU bodies, declared locally the key_ladder.cpp way (kept out of
// ported_funcs.hpp).
void StepFrame(MMDApp* app, bool forward);   // VA 0x00430F20 (frame +1) / 0x004312E0
                                             // (frame -1)/0x4312E0
                                             // (ui_frame_step.cpp)
void SelectPreviousDisplayBone(MMDApp* app); // VA 0x00438D60 (model_query_helpers.cpp)
void SelectNextDisplayBone(MMDApp* app);     // VA 0x00438F50 (model_query_helpers.cpp)
void SelectPrevEditTarget(MMDApp* app);      // VA 0x004391D0 (model_query_helpers.cpp)
void SelectNextEditTarget(MMDApp* app);      // VA 0x00439520 (model_query_helpers.cpp)
void JumpNextKeyframe(MMDApp* app);          // VA 0x00441070 (app_utilities.cpp)
void JumpPrevKeyframe(MMDApp* app);          // VA 0x004414C0 (app_utilities.cpp)

namespace {

constexpr float kNumpadDistance = -45.0f;            // 0xC2340000
constexpr float kNumpadCloseUpDistance = -30.0f;
constexpr float kNumpadTargetY = 10.0f;              // 0x41200000

bool CameraFollowsParent(const MMDApp& app) {
    return app.state.cameraParentModel >= 0 && (app.state.followCameraEnabled & 1) != 0;
}

// Camera/accessory-mode branch shared by every preset key (x64 sites
// 0x4501F4 / 0x45034F / 0x4504B8 / 0x450631 / 0x45079A / 0x4508F2 /
// 0x4509A4): the rotation preset + fixed distance, then the target-panel
// refresh.
void ApplyNumpadCameraPreset(MMDApp* app, float pitch, float yaw) {
    app->CameraPitch() = pitch;                       // 0x310 / x64 0x348
    app->CameraYaw() = yaw;                           // 0x314 / x64 0x34C
    app->CameraRoll() = 0.0f;                         // 0x318 / x64 0x350
    app->CameraDistance() = kNumpadDistance;          // 0xA08DC / 0xA1900
    SelectTimelineTrack(GlobalTimelineTrack::Camera); // 0x440AC0
}

struct NumpadViewPreset {
    int key;
    float pitch;
    float yaw;
};

void ApplyNumpadModelPreset(MMDApp* app, const NumpadViewPreset& preset) {
    const int parent = app->CameraParentModel();
    const bool followingParent = CameraFollowsParent(*app);
    if (followingParent && parent == app->SelectedModelSlot() && app->PlaybackActive() == 0)
        return;

    if (preset.key == 0) {
        app->CameraAttachmentTransformSuppressed() = 0;
        app->ViewOffsetX() = 0.0f;
        app->ViewOffsetY() = 0.0f;
        ReloadModels(app);
        PostModelReload(app);
        return;
    }

    if (followingParent)
        app->CameraAttachmentTransformSuppressed() = 1;
    app->ViewOffsetX() = 0.0f;
    app->CameraDistance() = preset.key == 1 ? kNumpadCloseUpDistance : kNumpadDistance;
    const bool useReferenceHeight =
        preset.pitch == 0.0f && app->CameraReferenceMode() != CameraAttachmentReference::SelectedBone;
    app->ViewOffsetY() = useReferenceHeight ? kNumpadTargetY : 0.0f;
    app->CameraPitch() = preset.pitch;
    app->CameraYaw() = preset.yaw;
    app->CameraRoll() = 0.0f;
    D3DMATRIX& basis = app->CameraAttachmentBasis();
    basis = {};
    basis._11 = basis._22 = basis._33 = basis._44 = 1.0f;
}

void PanFreeCamera(MMDApp* app, int dx, int dy, ViewportDragScalar scale) {
    d3dx::D3DXMATRIXF pitch{}, yaw{}, roll{}, rotation{};
    d3dx::Api::rotY(&yaw, app->CameraYaw());
    d3dx::Api::rotX(&pitch, app->CameraPitch());
    d3dx::Api::multiply(&rotation, &pitch, &yaw);
    d3dx::Api::rotZ(&roll, -app->CameraRoll());
    d3dx::Api::multiply(&rotation, &roll, &rotation);

    const ViewportDragScalar horizontal = -dx;
    const ViewportDragScalar vertical = dy;
    const auto displacement = [&](int axis) {
        return horizontal * rotation.m[0][axis] * scale +
               vertical * rotation.m[1][axis] * scale + rotation.m[3][axis];
    };
    app->CameraPositionX() = static_cast<float>(app->CameraPositionX() + displacement(0));
    app->CameraPositionY() = static_cast<float>(app->CameraPositionY() + displacement(1));
    app->CameraPositionZ() = static_cast<float>(app->CameraPositionZ() - displacement(2));
}

void PanParentedCamera(MMDApp* app, int dx, int dy) {
    const ViewportDragScalar pixelScale = app->ShiftModifierActive() ? 2e-4f
                                        : app->CtrlModifierActive() ? 2e-6f : 2e-5f;
    const float depth = std::fabs(app->CameraPositionZ());
    const float depthFactor = depth <= 0.3f ? 10.0f : std::max(depth, 1.0f);
    const float fov = app->CameraFov();
    app->CameraPositionX() = static_cast<float>(app->CameraPositionX() - dx * pixelScale * depthFactor * fov);
    app->CameraPositionY() = static_cast<float>(app->CameraPositionY() + dy * pixelScale * depthFactor * fov);
}

} // namespace

ViewportDragScalar PositionDragStep(const MMDApp& app) {
    if (app.ShiftModifierActive())
        return 0.5f;
    return app.CtrlModifierActive() ? 0.005f : 0.05f;
}

void PanViewport(MMDApp* app, PanSource source) {
    const int dx = app->MouseX() - app->PreviousMouseX();
    const int dy = app->MouseY() - app->PreviousMouseY();
    if (!app->CameraMode()) {
        const auto scale = PositionDragStep(*app);
        app->ViewOffsetY() = static_cast<float>(app->ViewOffsetY() + dy * scale);
        app->ViewOffsetX() = static_cast<float>(app->ViewOffsetX() - dx * scale);
        if (source == PanSource::MiddleButton && IsEditingCameraFollowTarget(*app))
            SetCameraFollowHintHighlighted(app, true);
    } else if (app->CameraParentModel() >= 0) {
        PanParentedCamera(app, dx, dy);
    } else {
        const auto step = PositionDragStep(*app);
        PanFreeCamera(app, dx, dy, source == PanSource::Toolbar ? 2 * step : step);
    }
    PostViewRefresh(app);
}

bool ViewportInputEnabled(const MMDApp& app) {
    return (app.state.viewportInputActive & 1) != 0;
}

bool KeyboardInputContext::AllowsMainWindowCommands(const MMDApp& app) const {
    return focus == app.state.hwnd && focusNotInPanelEdit;
}

bool KeyboardInputContext::HasFocus(const MMDApp& app) const {
    return focus == app.state.hwnd || ViewportInputEnabled(app);
}

bool KeyboardInputContext::AllowsShortcuts(const MMDApp& app) const {
    return focusNotInPanelEdit && HasFocus(app);
}

bool IsEditingCameraFollowTarget(const MMDApp& app) {
    return app.CameraMode() == 0 && app.PlaybackActive() == 0 && CameraFollowsParent(app) &&
           app.state.cameraParentModel == app.SelectedModelSlot();
}

void SetCameraFollowHintHighlighted(MMDApp* app, bool highlighted) {
    app->state.viewDirty = highlighted;
    app->WindowLayoutReady() = 0;
    InvalidateSelectionReadouts(app);
    app->WindowLayoutReady() = 1;
}

void ConsumeArrowKeyNavigation(MMDApp* app, const KeyboardInputContext& input) {
    if (!input.AllowsShortcuts(*app) || app->PlaybackActive())
        return;
    auto& state = app->state;
    // All directions share the initial delay. After it expires the action
    // repeats on every frame until a new direction is pressed.
    const auto repeatDue = [&](int button) {
        if (button != key::Held)
            return false;
        state.keyRepeatTimer += state.deltaTime;
        return state.keyRepeatTimer > 0.4f;
    };
    const auto step = [&](int button, bool forward) {
        if (app->CtrlModifierActive()) {
            if (button == key::Pressed) {
                if (forward)
                    JumpNextKeyframe(app);
                else
                    JumpPrevKeyframe(app);
            }
        } else if (button == key::Pressed) {
            StepFrame(app, forward);
            state.keyRepeatTimer = 0;
        } else if (repeatDue(button)) {
            if (forward)
                app->WindowLayoutReady() = 0;
            StepFrame(app, forward);
        }
    };
    step(state.rightKeyState, true);
    if (state.rightKeyState == key::Released)
        app->WindowLayoutReady() = 1;
    step(state.leftKeyState, false);

    const auto cycle = [&](int button, auto camera, auto bone) {
        if (button != key::Pressed && !repeatDue(button))
            return;
        if (app->CameraMode())
            camera(app);
        else
            bone(app);
        if (button == key::Pressed)
            state.keyRepeatTimer = 0;
    };
    cycle(state.upKeyState, SelectPrevEditTarget, SelectPreviousDisplayBone);
    cycle(state.downKeyState, SelectNextEditTarget, SelectNextDisplayBone);
}

static void DragCamera(MMDApp* app) {
    const int dx = app->MouseX() - app->PreviousMouseX();
    const int dy = app->MouseY() - app->PreviousMouseY();
    constexpr ViewportDragScalar pan = 0.1f;
    constexpr ViewportDragScalar orbit = 0.01f;
    if (!app->CameraMode() && app->ShiftModifierActive()) {
        app->ViewOffsetY() = static_cast<float>(app->ViewOffsetY() + dy * pan);
        app->ViewOffsetX() = static_cast<float>(app->ViewOffsetX() - dx * pan);
    } else if (app->CtrlModifierActive()) {
        app->CameraDistance() = static_cast<float>(app->CameraDistance() - dy * pan);
    } else {
        app->CameraYaw() = static_cast<float>(app->CameraYaw() - dx * orbit);
        app->CameraPitch() = static_cast<float>(app->CameraPitch() - dy * orbit);
    }
    if (app->CameraMode() && app->state.coordinateSystem != ViewportCoordinates::Accessory)
        SelectTimelineTrack(GlobalTimelineTrack::Camera);
    PostViewRefresh(app);
}

void ConsumeRightButtonDrag(MMDApp* app) {
    if (app->RightMouseButtonHeld() && ViewportInputEnabled(*app)) {
        if (IsEditingCameraFollowTarget(*app))
            SetCameraFollowHintHighlighted(app, true);
        else
            DragCamera(app);
    }
    if (app->RightMouseButtonState() == 2 && ViewportInputEnabled(*app) &&
        IsEditingCameraFollowTarget(*app))
        SetCameraFollowHintHighlighted(app, false);
}

void ConsumeMiddleButtonPan(MMDApp* app) {
    if (app->MiddleMouseButtonHeld() && ViewportInputEnabled(*app))
        PanViewport(app, PanSource::MiddleButton);
    // Updating the readouts can synchronously deliver a button release.
    if (app->MiddleMouseButtonState() == 2 && ViewportInputEnabled(*app) &&
        IsEditingCameraFollowTarget(*app))
        SetCameraFollowHintHighlighted(app, false);
}

void ConsumeNumpadViewPresets(MMDApp* app, const KeyboardInputContext& input) {
    if (!ViewportInputEnabled(*app) || app->PlaybackActive() || !input.focusNotInPanelEdit)
        return;

    // Multiple keys can be pressed in one frame. Process the reload before the close-up.
    static constexpr NumpadViewPreset presets[] = {
        {2, 0.0f, 0.0f},
        {4, 0.0f, kViewQuarterTurn},
        {6, 0.0f, -kViewQuarterTurn},
        {8, 0.0f, kViewHalfTurn},
        {5, -kViewQuarterTurn, 0.0f},
        {0, kViewQuarterTurn, 0.0f},
        {1, kViewQuarterTurn, 0.0f},
    };
    for (const auto& preset : presets) {
        if (app->state.numpadKeyState[preset.key] != key::Pressed)
            continue;
        if (app->CameraMode() != 0)
            ApplyNumpadCameraPreset(app, preset.pitch, preset.yaw);
        else
            ApplyNumpadModelPreset(app, preset);
        PostViewRefresh(app);
    }
}

} // namespace mikudancestudio
