#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikudancestudio/panel_controls.hpp"
#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>

#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "bone_selection.hpp"
#include "pump_input.hpp"

namespace mikudancestudio {

namespace {

void PollKey(MMDApp* app, std::int32_t& keyState, int virtualKey) {
    const std::int32_t oldState = keyState;
    const bool down = (GetKeyState(virtualKey) & 0x8000) != 0;
    std::int32_t state = 0;
    if (down)
        state = oldState == 0 ? 1 : 3;
    else if (oldState == 1 || oldState == 3)
        state = 2;
    keyState = state;
    if (state == 1 || state == 2)
        app->state.messageSeen = 1;
}

float DragScale(MMDApp* app) {
    if (app->ShiftModifierActive())
        return 0.5f; // flt_52960C / dbl_52B8F0
    if (app->CtrlModifierActive())
        return 0.005f; // flt_529604 / dbl_52E9C0
    return 0.05f;      // flt_52E9A4 / dbl_52D738
}

bool InsideButtonSpan(int pixel, int edge, int inset, int size, ViewportDragScalar scale) {
    const int start = static_cast<int>(edge - inset * scale);
    const int end = static_cast<int>(start + size * scale);
    return pixel > start && pixel < end;
}

ViewportToolAction ViewportToolAtPoint(MMDApp* app, int clientWidth) {
    app->ViewportToolHovered() = 0;
    app->ViewportToolOperation() = ViewportToolAction::None;
    if (!ViewportInputEnabled(*app))
        return ViewportToolAction::None;

    const int x = app->MouseX();
    const int y = app->MouseY();
    const RECT view = app->ViewportRect();

    ViewportToolAction operation = ViewportToolAction::None;
    if (y > view.top - 25 && y < view.top) {
        if (x > clientWidth - 60 && x < clientWidth - 36)
            operation = ViewportToolAction::CameraZoom;
        else if (x > clientWidth - 30 && x < clientWidth - 6)
            operation = ViewportToolAction::CameraPan;
    }

    const D3DRenderer* renderer = app->Renderer();
    const float viewScale = renderer ? renderer->viewScale : 1.0f;
    const bool playing = app->PlaybackActive() != 0;

    if (!playing) {
        const float scale = viewScale > 0.0f ? viewScale : 1.0f;
        constexpr int insets[] = {127, 86, 48};
        for (const auto& button : kViewportAxisButtons) {
            if (!InsideButtonSpan(x, view.right, insets[button.column], 35, scale) ||
                !InsideButtonSpan(y, view.bottom, button.rotation ? 80 : 40, 30, scale))
                continue;
            const auto rows = app->state.boneAxisRows;
            if (app->CameraMode())
                operation = button.cameraTool;
            else if (button.rotation ? RotationEnabled(rows) : TranslationEnabled(rows))
                operation = button.modelTool;
            break;
        }

        if (app->EditMode() == ViewportEditMode::Rotate) {
            const int cx = app->ViewportToolCenterX();
            const int cy = app->ViewportToolCenterY();
            const auto px = std::int64_t{x} - cx;
            const auto py = std::int64_t{y} - cy;
            const bool horizontal =
                ((px > 7 && px < 35) || (px > -35 && px < -7)) && py > -7 && py < 7;
            const bool vertical =
                ((py > 7 && py < 35) || (py > -35 && py < -7)) && px > -7 && px < 7;
            if (horizontal)
                operation = ViewportToolAction::BoneRotateHorizontal;
            else if (vertical)
                operation = ViewportToolAction::BoneRotateVertical;
            else if (std::abs(px) < 45 && std::abs(py) < 45) {
                const auto radius2 = px * px + py * py;
                if (radius2 > 1225 && radius2 < 2025)
                    operation = ViewportToolAction::BoneRotateRing;
            }
        } else if (app->EditMode() == ViewportEditMode::Move) {
            const auto px = std::int64_t{x} - app->ViewportToolCenterX();
            const auto py = std::int64_t{y} - app->ViewportToolCenterY();
            if (px > 41 && px < 61 && py > -8 && py < 8)
                operation = ViewportToolAction::BoneMoveHorizontalHandle;
            else if (px > -8 && px < 8 && py > -61 && py < -42)
                operation = ViewportToolAction::BoneMoveVerticalHandle;
            else if (px > -13 && px < 11 && py > -16 && py < 8)
                operation = ViewportToolAction::BoneMovePlaneHandle;
        }
    }

    if (!playing && app->InteractionDragMode() == ViewportDragMode::None && viewScale > 0.0f &&
        InsideButtonSpan(x, view.right, 120, 105, viewScale) &&
        InsideButtonSpan(y, view.bottom, 115, 25, viewScale))
        operation = ViewportToolAction::CycleCoordinateSystem;

    if (operation != ViewportToolAction::None) {
        app->ViewportToolHovered() = 1;
        app->ViewportToolOperation() = operation;
    }
    return operation;
}

HWND ViewportWindow(MMDApp* app) {
    HWND window = app->FloatingWindow();
    if (window == nullptr)
        window = app->state.hwnd;
    return window;
}

float ViewportScale(MMDApp* app) {
    D3DRenderer* r = app->Renderer();
    const float scale = r != nullptr ? r->viewScale : 1.0f; // +120048
    return scale > 0.0f ? scale : 1.0f;
}

void WarpCursor(MMDApp* app, POINT point) {
    HWND window = ViewportWindow(app);
    if (window == nullptr)
        return;
    SetClientCursorPosition(window, point);
    app->state.separateWindowMouseSeen = 1;
}

bool DragViewportBackground(MMDApp* app, ViewportToolAction tool) {
    constexpr ViewportDragScalar panRate = 5;
    const int dx = app->MouseX() - app->PreviousMouseX();
    const int dy = app->MouseY() - app->PreviousMouseY();
    if (app->ShiftModifierActive() && app->AviStream()) {
        if (tool == ViewportToolAction::CameraPan) {
            app->AviOffsetX() += static_cast<int>(dx * panRate);
            app->AviOffsetY() += static_cast<int>(dy * panRate);
        } else {
            constexpr ViewportDragScalar scalePerPixel = 0.01f;
            constexpr ViewportDragScalar offsetPerPixel = 0.005f;
            app->AviScale() = static_cast<float>(app->AviScale() - dy * scalePerPixel);
            app->AviOffsetX() += static_cast<int>((dy * app->AviFrameWidth()) * offsetPerPixel);
            app->AviOffsetY() += static_cast<int>((dy * app->AviFrameHeight()) * offsetPerPixel);
        }
        if (app->AviBackgroundEnabled() == 1)
            AviBgOverlayRefresh(app);
    } else if (app->CtrlModifierActive() && app->PictureBackgroundTexture()) {
        const ViewportDragScalar viewScale = app->Renderer()->viewScale;
        if (tool == ViewportToolAction::CameraPan) {
            app->PictureOffsetX() += static_cast<int>(dx * panRate * viewScale);
            app->PictureOffsetY() += static_cast<int>(dy * panRate * viewScale);
        } else {
            const int width = app->PictureWidth();
            const ViewportDragScalar scaleDelta = dy * ViewportDragScalar{10} / width * viewScale;
            const ViewportDragScalar offset = dy * panRate;
            app->PictureScale() = static_cast<float>(app->PictureScale() - scaleDelta);
            app->PictureOffsetX() += static_cast<int>(offset * viewScale);
            app->PictureOffsetY() +=
                static_cast<int>(offset / width * app->PictureHeight() * viewScale);
        }
        if (app->PictureBackgroundEnabled())
            PicBgOverlayRefresh(app);
    } else {
        return false;
    }
    PostViewRefresh(app);
    return true;
}

void DragViewportZoom(MMDApp* app) {
    const bool shift = app->ShiftModifierActive();
    const bool ctrl = app->CtrlModifierActive();
    const bool parentedCamera = (app->CameraMode() & 1) && app->CameraParentModel() >= 0;
    float& zoom = parentedCamera ? app->CameraPositionZ() : app->CameraDistance();
    ViewportDragScalar rate = 0.1f;
    if (shift)
        rate = 1;
    else if (ctrl && parentedCamera)
        rate = 0.01f;
    zoom = static_cast<float>(zoom - (app->MouseY() - app->PreviousMouseY()) * rate);
    PostViewRefresh(app);
}

void RecenterViewportDragCursor(MMDApp* app, ViewportToolAction tool) {
    const RECT& view = app->ViewportRect();
    const bool pan = tool == ViewportToolAction::CameraPan;
    const int top = pan ? view.top : 0;
    const auto syncCursor = [&] {
        SetClientCursorPosition(ViewportWindow(app), {app->MouseX(), app->MouseY()});
        app->PreviousMouseX() = app->MouseX();
        app->PreviousMouseY() = app->MouseY();
    };
    if ((app->MouseY() < top || app->MouseY() > view.bottom) && !app->state.mouseJumped) {
        app->PreviousMouseY() = app->MouseY() = (view.top + view.bottom) / 2;
        syncCursor();
        app->state.ignoreMouseMovesBelowViewport = 1;
    }
    if (pan && (app->MouseX() < view.left || app->MouseX() > view.right) &&
        !app->state.mouseJumped) {
        app->PreviousMouseX() = app->MouseX() = (view.left + view.right) / 2;
        syncCursor();
        app->state.ignoreMouseMovesOutsideViewportWidth = 1;
    }
}

void DragViewportPan(MMDApp* app) {
    const int dx = app->MouseX() - app->PreviousMouseX();
    const int dy = app->MouseY() - app->PreviousMouseY();
    if (app->CameraMode() == 0) {
        const float scale = DragScale(app);
        app->ViewOffsetX() -= static_cast<float>(dx) * scale;
        app->ViewOffsetY() += static_cast<float>(dy) * scale;
    } else if (app->CameraParentModel() >= 0) {
        PanParentedCamera(app, dx, dy);
    } else {
        const float scale = app->ShiftModifierActive()  ? 1.0f
                            : app->CtrlModifierActive() ? 0.01f
                                                        : 0.1f;
        PanFreeCamera(app, dx, dy, scale);
    }
    PostViewRefresh(app);
}

void CenterViewportDrag(MMDApp* app, ViewportToolAction operation) {
    const RECT view = app->ViewportRect();
    POINT point{(view.left + view.right) / 2, (view.top + view.bottom) / 2};
    app->MouseX() = point.x;
    app->MouseY() = point.y;
    app->PreviousMouseX() = point.x;
    app->PreviousMouseY() = point.y;
    WarpCursor(app, point);
    app->state.mouseJumped = 0;
    app->ViewToolDragOperation() = operation;
}

void HideViewportCursor() {
    while (ShowCursor(FALSE) >= 0) {}
}

void ShowViewportCursor() {
    while (ShowCursor(TRUE) < 0) {}
}

void RestoreViewportToolCursorPosition(MMDApp* app, ViewportToolAction operation, int clientWidth) {
    const RECT view = app->ViewportRect();
    POINT point{};
    if (operation == ViewportToolAction::CameraZoom || operation == ViewportToolAction::CameraPan) {
        point.x = clientWidth - (operation == ViewportToolAction::CameraZoom ? 50 : 17);
        point.y = view.top - 12;
    } else {
        const float scale = ViewportScale(app);
        constexpr int centerX[] = {110, 70, 30};
        for (const auto& button : kViewportAxisButtons) {
            if (!button.Matches(operation))
                continue;
            point.x = view.right - static_cast<int>(centerX[button.column] * scale);
            point.y = view.bottom - static_cast<int>((button.rotation ? 65 : 25) * scale);
            break;
        }
    }
    WarpCursor(app, point);
    app->PreviousMouseX() = app->MouseX();
    app->PreviousMouseY() = app->MouseY();
    app->ViewToolDragOperation() = ViewportToolAction::None;
}

void PickBoneAtCursor(MMDApp* app) {
    auto* model = app->SelectedModel();
    if (model) {
        PickBoneAtPoint(*model, app->MouseX(), app->MouseY(), app->PlaybackPhysicsMode(),
                        app->ShiftModifierActive());
        // The original refreshes the panel even when the click misses.
        RebuildTimelineTrackPanel(app);
        InvalidateSelectionReadouts(app);
    }
}

void UpdateBoneBoxSelection(MMDApp* app) {
    if (app->BoneBoxSelectionActive() == 0)
        return;
    mdl::ModelRecord* model = app->SelectedModel();
    if (model == nullptr)
        return;
    const int left = std::min(app->BoneBoxStartX(), app->MouseX());
    const int right = std::max(app->BoneBoxStartX(), app->MouseX());
    const int top = std::min(app->BoneBoxStartY(), app->MouseY());
    const int bottom = std::max(app->BoneBoxStartY(), app->MouseY());
    SelectBonesInScreenRect(*model, left, top, right, bottom, app->ShiftModifierActive());
    // Selection bytes update while held; the panel refresh belongs to release.
}

void BeginViewportToolDrag(MMDApp* app, ViewportToolAction operation) {
    if (operation == ViewportToolAction::CameraZoom || operation == ViewportToolAction::CameraPan) {
        if (IsEditingCameraFollowTarget(*app)) {
            SetCameraFollowHintHighlighted(app, true);
            return;
        }
        CenterViewportDrag(app, operation);
        app->state.ignoreMouseMovesOverViewControls = 1;
        HideViewportCursor();
        if (app->CameraMode() != 0)
            SelectTimelineTrack(GlobalTimelineTrack::Camera);
        return;
    }
    if (operation >= ViewportToolAction::BoneRotateHorizontal &&
        operation <= ViewportToolAction::BoneMovePlaneHandle) {
        constexpr ViewportDragMode handles[] = {
            ViewportDragMode::ViewAxisRotateX,  ViewportDragMode::ViewAxisRotateY,
            ViewportDragMode::ViewAxisRotateZ,  ViewportDragMode::BoneMoveHorizontal,
            ViewportDragMode::BoneMoveVertical, ViewportDragMode::BoneMoveScreenPlane};
        app->InteractionDragMode() =
            handles[int(operation) - int(ViewportToolAction::BoneRotateHorizontal)];
        if (operation == ViewportToolAction::BoneRotateRing) {
            app->ViewportToolDragOriginX() = app->ViewportToolCenterX();
            app->ViewportToolDragOriginY() = app->ViewportToolCenterY();
        }
        app->EditMode() = ViewportEditMode::ToolDrag;
        PushBoneEditUndo(app);
    } else if (operation >= ViewportToolAction::AxisRotateX &&
               operation <= ViewportToolAction::AngleAdjustZ) {
        for (const auto& button : kViewportAxisButtons) {
            if (!button.Matches(operation))
                continue;
            CenterViewportDrag(app, operation);
            HideViewportCursor();
            if (operation == button.modelTool) {
                app->InteractionDragMode() = button.modelDrag;
                PushBoneEditUndo(app);
            } else {
                app->InteractionDragMode() = button.cameraDrag;
                if (app->state.coordinateSystem == 2)
                    SelectAccessoryTimelineTrack(app->state.selectedAccessorySlot);
                else
                    SelectTimelineTrack(GlobalTimelineTrack::Camera);
            }
            app->state.ignoreMouseMovesOverViewControls = 1;
            break;
        }
    } else if (operation == ViewportToolAction::CycleCoordinateSystem) {
        int& target = app->state.coordinateSystem;
        const int limit = app->CameraMode() != 0 ? 3 : 2;
        if (++target >= limit)
            target = 0;
    } else if (operation == ViewportToolAction::None && app->PlaybackActive() == 0) {
        const RECT view = app->ViewportRect();
        const int x = app->MouseX();
        const int y = app->MouseY();
        // The original tests the sidebar and both vertical edges only.
        if (x > view.left && y > view.top && y < view.bottom) {
            const ViewportEditMode panelMode = app->EditMode();
            if (panelMode == ViewportEditMode::Bone)
                PickBoneAtCursor(app);
            else if (panelMode == ViewportEditMode::BoneBox) {
                app->BoneBoxStartX() = x;
                app->BoneBoxStartY() = y;
                app->BoneBoxSelectionActive() = 1;
            }
        }
    }
}

void EndViewportToolDrag(MMDApp* app, int clientWidth) {
    if (IsEditingCameraFollowTarget(*app))
        SetCameraFollowHintHighlighted(app, false);
    app->DraggedInterpolationPoint() = InterpolationControlPoint::None;
    const ViewportToolAction viewOperation = app->ViewToolDragOperation();
    const ViewportDragMode mode = app->InteractionDragMode();
    if (viewOperation == ViewportToolAction::CameraZoom ||
        viewOperation == ViewportToolAction::CameraPan) {
        RestoreViewportToolCursorPosition(app, viewOperation, clientWidth);
        ShowViewportCursor();
    } else if (mode != ViewportDragMode::None) {
        if (mode >= ViewportDragMode::ViewAxisRotateX && mode <= ViewportDragMode::ViewAxisRotateZ)
            app->EditMode() = ViewportEditMode::Rotate;
        else if (mode >= ViewportDragMode::BoneMoveHorizontal &&
                 mode <= ViewportDragMode::BoneMoveScreenPlane)
            app->EditMode() = ViewportEditMode::Move;
        app->InteractionDragMode() = ViewportDragMode::None;
        if (viewOperation >= ViewportToolAction::AxisRotateX &&
            viewOperation <= ViewportToolAction::AngleAdjustZ) {
            RestoreViewportToolCursorPosition(app, viewOperation, clientWidth);
        }
        ShowViewportCursor();
    } else if (app->BoneBoxSelectionActive() != 0) {
        app->BoneBoxSelectionActive() = 0;
        if (auto* model = app->SelectedModel()) {
            FinishBoneBoxSelection(*model, app->ShiftModifierActive());
            RebuildTimelineTrackPanel(app);
            InvalidateSelectionReadouts(app);
        }
    }
}

} // namespace

void PollFrameInput(MMDApp* app) {
    // 0x46FF02 -> 0x42D3A0 -> 0x40E3D0.  State values are exactly
    // 0 idle, 1 pressed, 2 released, 3 held.
    struct KeySlot {
        int key;
        std::int32_t MMDAppState::* state;
    };
    static constexpr KeySlot kKeySlots[] = {
        {VK_UP, &MMDAppState::upKeyState},        {VK_DOWN, &MMDAppState::downKeyState},
        {VK_LEFT, &MMDAppState::leftKeyState},    {VK_RIGHT, &MMDAppState::rightKeyState},
        {VK_SPACE, &MMDAppState::spaceKeyState},  {VK_DELETE, &MMDAppState::deleteKeyState},
        {VK_ESCAPE, &MMDAppState::escKeyState},   {VK_TAB, &MMDAppState::tabKeyState},
        {VK_RETURN, &MMDAppState::enterKeyState}, {VK_MENU, &MMDAppState::menuKeyState},
        {221, &MMDAppState::keyState221},         {226, &MMDAppState::keyState226},
    };
    for (const KeySlot& slot : kKeySlots)
        PollKey(app, app->state.*slot.state, slot.key);

    // Letter hotkeys share the dialog re-entry guard ints (see
    // MMDAppState::letterKeyState): lowercase and uppercase VK pairs fold
    // onto the same slot.
    static constexpr struct {
        int key;
        LetterKey letterKey;
    } kLetterKeys[] = {
        {'x', LetterKey::X}, {'X', LetterKey::X}, {'z', LetterKey::Z}, {'Z', LetterKey::Z},
        {'c', LetterKey::C}, {'C', LetterKey::C}, {'v', LetterKey::V}, {'V', LetterKey::V},
        {'d', LetterKey::D}, {'D', LetterKey::D}, {'a', LetterKey::A}, {'A', LetterKey::A},
        {'b', LetterKey::B}, {'B', LetterKey::B}, {'g', LetterKey::G}, {'G', LetterKey::G},
        {'s', LetterKey::S}, {'S', LetterKey::S}, {'i', LetterKey::I}, {'I', LetterKey::I},
        {'h', LetterKey::H}, {'H', LetterKey::H}, {'k', LetterKey::K}, {'K', LetterKey::K},
        {'p', LetterKey::P}, {'P', LetterKey::P}, {'u', LetterKey::U}, {'U', LetterKey::U},
        {'j', LetterKey::J}, {'J', LetterKey::J}, {'f', LetterKey::F}, {'F', LetterKey::F},
        {'r', LetterKey::R}, {'R', LetterKey::R}, {'l', LetterKey::L}, {'L', LetterKey::L},
    };
    for (const auto& slot : kLetterKeys)
        PollKey(app, app->LetterKeyState(slot.letterKey), slot.key);

    for (int i = 0; i < 10; ++i)
        PollKey(app, app->state.numpadKeyState[i], VK_NUMPAD0 + i);

    PollKey(app, app->ShiftModifierState(), VK_SHIFT);
    PollKey(app, app->CtrlModifierState(), VK_CONTROL);
    PollKey(app, app->LeftMouseButtonState(), VK_LBUTTON);
    PollKey(app, app->RightMouseButtonState(), VK_RBUTTON);
    PollKey(app, app->MiddleMouseButtonState(), VK_MBUTTON);

    // 0x46FF07..0x46FF32 immediately follows the 0x42D3A0 call: input is
    // active when the foreground HWND is A0D38, or the main HWND when A0D38
    // is null.
    HWND active = app->FloatingWindow();
    if (active == nullptr)
        active = app->state.hwnd;
    app->ViewportInputActive() = static_cast<std::uint8_t>(GetForegroundWindow() == active);
}

void ConsumeFrameInput(MMDApp* app) {
    RECT client{};
    GetClientRect(ViewportWindow(app), &client);
    const ViewportToolAction operation = ViewportToolAtPoint(app, client.right);
    ConsumeRightButtonDrag(app);
    ConsumeMiddleButtonPan(app);
    ConsumeKeyboardInput(app);

    if (app->LeftMouseButtonState() == 1 && ViewportInputEnabled(*app))
        BeginViewportToolDrag(app, operation);

    if (app->state.cameraFollowWheelRefreshPending) {
        if (IsEditingCameraFollowTarget(*app))
            SetCameraFollowHintHighlighted(app, false);
        app->state.cameraFollowWheelRefreshPending = 0;
    }

    if (app->LeftMouseButtonState() == 2 && ViewportInputEnabled(*app))
        EndViewportToolDrag(app, client.right);

    const auto tool = app->ViewToolDragOperation();
    if (tool == ViewportToolAction::CameraZoom || tool == ViewportToolAction::CameraPan) {
        if (!DragViewportBackground(app, tool)) {
            RecenterViewportDragCursor(app, tool);
            if (tool == ViewportToolAction::CameraZoom)
                DragViewportZoom(app);
            else
                DragViewportPan(app);
        }
    }
    if (ViewportInputEnabled(*app) && app->LeftMouseButtonHeld())
        UpdateBoneBoxSelection(app);
}

void UpdateViewportDrag(MMDApp* app) {
    if (!ViewportInputEnabled(*app) || !app->LeftMouseButtonHeld())
        return;
    const auto mode = app->InteractionDragMode();
    if (mode <= ViewportDragMode::None || mode > ViewportDragMode::AngleAdjustZ)
        return;

    if (mode <= ViewportDragMode::AxisMoveZ)
        BoneEditModes(app);
    else if (mode <= ViewportDragMode::CameraAdjustZ)
        ModeCameraAdjust(app, int(mode) - int(ViewportDragMode::CameraAdjustX));
    else
        ModeAngleAdjust(app, int(mode) - int(ViewportDragMode::AngleAdjustX));

    // Consume the full delta before recentering for the next axis drag step.
    const bool axis =
        (mode >= ViewportDragMode::AxisRotateX && mode <= ViewportDragMode::AxisRotateZ) ||
        mode >= ViewportDragMode::AxisMoveX;
    const RECT& view = app->ViewportRect();
    if (axis && !app->state.mouseJumped && (app->MouseY() < 0 || app->MouseY() > view.bottom)) {
        app->PreviousMouseX() = app->MouseX() = (view.left + view.right) / 2;
        app->PreviousMouseY() = app->MouseY() = (view.top + view.bottom) / 2;
        if (HWND window = ViewportWindow(app))
            SetClientCursorPosition(window, {app->MouseX(), app->MouseY()});
        app->state.ignoreMouseMovesBelowViewport = 1;
    }
    PostViewRefresh(app);
}

namespace {
using PanelDragScalar = ViewportDragScalar;
constexpr PanelDragScalar kPositionDragCoarse = 0.5f;
constexpr PanelDragScalar kPositionDragFine = 0.005f;
constexpr PanelDragScalar kPositionDragNormal = 0.05f;
constexpr PanelDragScalar kAngleDragCoarse = 0.2f;
constexpr PanelDragScalar kAngleDragFine = 0.002f;
constexpr PanelDragScalar kAngleDragNormal = 0.02f;
constexpr PanelDragScalar kDisplayPi = 3.141592025756836f;
constexpr PanelDragScalar kHalfTurnDegrees = 180.0f;

void EchoEdit(MMDApp* s, int dlgItem, const char* text) {
    HWND window = static_cast<HWND>(s->Hwnd());
    SetWindowTextA(GetDlgItem(window, dlgItem), text);
}

} // namespace

void ModeCameraAdjust(MMDApp* app, int axis) {
    // 0x4786FB..0x4790DF, modes 13..15.  The same operation widgets edit
    // either the camera target or the selected accessory position.
    static const int kEdit[3] = {panel::kAccPosXEdit, panel::kAccPosYEdit, panel::kAccPosZEdit};
    if (axis < 0 || axis > 2)
        return;
    const int target = app->state.coordinateSystem;
    const int dy = app->MouseY() - app->PreviousMouseY();
    PanelDragScalar scale;
    if (app->ShiftModifierActive())
        scale = kPositionDragCoarse;
    else if (app->CtrlModifierActive())
        scale = kPositionDragFine;
    else
        scale = kPositionDragNormal;
    if (target == 2 && app->CameraMode() != 0) {
        auto* accessory = app->AccessorySlot(app->state.selectedAccessorySlot);
        if (accessory != nullptr) {
            float& value = accessory->position[axis];
            value = static_cast<float>(static_cast<PanelDragScalar>(value) -
                                       static_cast<PanelDragScalar>(dy) * scale);
            char buf[0x100];
            sprintf_s(buf, 0x100, "%3.4f", value);
            EchoEdit(app, kEdit[axis], buf);
        }
    } else if (app->state.cameraParentModel >= 0 || target == 1) {
        app->CameraPosition()[axis] =
            static_cast<float>(static_cast<PanelDragScalar>(app->CameraPosition()[axis]) +
                               static_cast<PanelDragScalar>(dy) * scale);
    } else {
        d3dx::D3DXMATRIXF rx{}, ry{}, rz{}, rotation{};
        d3dx::Api::rotZ(&rz, -app->CameraRoll());
        d3dx::Api::rotX(&rx, -app->CameraPitch());
        d3dx::Api::multiply(&rotation, &rz, &rx);
        d3dx::Api::rotY(&ry, -app->CameraYaw());
        d3dx::Api::multiply(&rotation, &rotation, &ry);
        float local[3]{};
        local[axis] = static_cast<float>(static_cast<PanelDragScalar>(dy) * scale);
        float world[4]{};
        d3dx::Api::vec3Transform(world, local, &rotation);
        app->CameraPositionX() += world[0];
        app->CameraPositionY() += world[1];
        app->CameraPositionZ() += world[2];
    }
}

void ModeAngleAdjust(MMDApp* app, int axis) {
    // 0x4790E0..0x4798xx, modes 16..18.  Stored angles are radians;
    // accessory edit controls display degrees.
    static const int kEdit[3] = {panel::kAccRotXEdit, panel::kAccRotYEdit, panel::kAccRotZEdit};
    if (axis < 0 || axis > 2)
        return;
    const int target = app->state.coordinateSystem;
    const int dy = app->MouseY() - app->PreviousMouseY();
    PanelDragScalar scale;
    if (app->ShiftModifierActive())
        scale = kAngleDragCoarse;
    else if (app->CtrlModifierActive())
        scale = kAngleDragFine;
    else
        scale = kAngleDragNormal;
    // Unlike position dragging, the angle target does not depend on the
    // camera radio flag (x64 456788/456933/456A78; x86 479153).
    if (target == 2) {
        auto* accessory = app->AccessorySlot(app->state.selectedAccessorySlot);
        if (accessory != nullptr) {
            float& value = accessory->rotation[axis];
            value = static_cast<float>(static_cast<PanelDragScalar>(value) +
                                       static_cast<PanelDragScalar>(dy) * scale);
            char buf[0x100];
            sprintf_s(buf, 0x100, "%3.4f", value / kDisplayPi * kHalfTurnDegrees);
            EchoEdit(app, kEdit[axis], buf);
        }
    } else {
        app->CameraRotation()[axis] =
            static_cast<float>(static_cast<PanelDragScalar>(app->CameraRotation()[axis]) +
                               static_cast<PanelDragScalar>(dy) * scale);
    }
}

void ApplyCameraReferenceModeChange(MMDApp* app, int oldMode) {
    // R = RotY * RotX * RotZ  (0x41ACEB..0x41AD5D)
    d3dx::D3DXMATRIXF ry{}, rot{}, rz{};
    d3dx::Api::rotY(&ry, app->CameraYaw());
    d3dx::Api::rotX(&rot, app->CameraPitch());
    d3dx::Api::multiply(&rot, &ry, &rot);
    d3dx::Api::rotZ(&rz, app->CameraRoll());
    d3dx::Api::multiply(&rot, &rot, &rz);
    if (app->CameraParentModel() >= 0)
        d3dx::Api::multiply(
            &rot, reinterpret_cast<d3dx::D3DXMATRIXF*>(&app->CameraAttachmentBasis()), &rot);

    mdl::ModelRecord* model = app->SelectedModel();
    auto* bones = model->boneTable;

    auto modeOrigin = [&](int modeValue, d3dx::D3DXMATRIXF* out) {
        if (modeValue == 1) { // 0x41AD79
            const mdl::BoneRecord& rec = bones[model->centerBone];
            const float tx = -rec.matInit[12];
            const float ty = -rec.matInit[13];
            const float tz = -rec.matInit[14];
            d3dx::Api::translation(out, tx, ty, tz);
        } else if (modeValue == 2) { // 0x41ADC6
            std::int32_t idx = model->selectedBone;
            if (idx < 0)
                idx = 0;
            const mdl::BoneRecord& rec = bones[idx];
            const float z = rec.matInit[2] * rec.position[0] + rec.matInit[6] * rec.position[1] +
                            rec.matInit[10] * rec.position[2] + rec.matInit[14];
            const float y = rec.matInit[1] * rec.position[0] + rec.matInit[5] * rec.position[1] +
                            rec.matInit[9] * rec.position[2] + rec.matInit[13];
            const float x = rec.matInit[0] * rec.position[0] + rec.matInit[4] * rec.position[1] +
                            rec.matInit[8] * rec.position[2] + rec.matInit[12];
            d3dx::Api::translation(out, -x, -y, -z);
        } else {
            d3dx::Api::translation(out, 0.0f, 0.0f, 0.0f);
        }
    };

    d3dx::D3DXMATRIXF tOld{}, tNew{};
    modeOrigin(oldMode, &tOld); // a2 (old mode)
    modeOrigin(static_cast<int>(app->CameraReferenceMode()), &tNew);
    d3dx::Api::multiply(&tOld, &tOld, &rot); // 0x41B005
    d3dx::Api::multiply(&tNew, &tNew, &rot); // 0x41B01A
    app->ViewOffsetX() -= tOld.m[3][0] - tNew.m[3][0];
    app->ViewOffsetY() -= tOld.m[3][1] - tNew.m[3][1];
    app->CameraDistance() -= tOld.m[3][2] - tNew.m[3][2];
}

} // namespace mikudancestudio
