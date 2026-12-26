#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikudancestudio/panel_controls.hpp"
#include "panel_layout.hpp"
#include <Windows.h>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"

namespace mikudancestudio {

void LayoutViewportPanels(MMDApp* app) {
    const HWND window = app->ViewportWindow();
    RECT client{};
    GetClientRect(window, &client);
    const int left = app->FloatingWindow() ? 0 : app->SidebarWidth() + 9;
    const auto& viewport = app->ViewportRect();
    const auto move = [&](int id, int x, int y, int width, int height) {
        const HWND control = GetDlgItem(window, id);
        if (x < left || x > client.right)
            MoveWindow(control, -9000, -9000, 1, 1, TRUE);
        else
            MoveWindow(control, x, y, width, height, TRUE);
    };
    const auto moveLeft = [&](int id, int x, int y, int width, int height) {
        move(id, left + x, viewport.bottom + y, width, height);
    };
    const auto moveRight = [&](int id, int x, int y, int width, int height) {
        move(id, client.right - x, viewport.top + y, width, height);
    };

    moveLeft(panel::kModelEditToggle, 5, 3, 55, 27);
    moveLeft(panel::kResetPositionXButton, 140, 9, 16, 17);
    moveLeft(panel::kReadoutPosXEdit, 157, 11, 53, 14);
    moveLeft(panel::kResetPositionYButton, 213, 9, 16, 17);
    moveLeft(panel::kReadoutPosYEdit, 230, 11, 53, 14);
    moveLeft(panel::kResetPositionZButton, 286, 9, 16, 17);
    moveLeft(panel::kReadoutPosZEdit, 303, 11, 53, 14);
    moveLeft(panel::kResetRotationXButton, 400, 9, 16, 17);
    moveLeft(panel::kReadoutRotXEdit, 417, 11, 38, 14);
    moveLeft(panel::kResetRotationYButton, 458, 9, 16, 17);
    moveLeft(panel::kReadoutRotYEdit, 475, 11, 38, 14);
    moveLeft(panel::kResetRotationZButton, 516, 9, 16, 17);
    moveLeft(panel::kReadoutRotZEdit, 533, 11, 38, 14);
    moveLeft(panel::kCameraDistanceButton, 579, 8, 36, 21);
    moveLeft(panel::kReadoutDistEdit, 616, 11, 53, 14);

    moveRight(panel::kCoordAxisCheckbox, 140, -22, 50, 20);
    moveRight(panel::kFrameVolumeCheckbox, 195, -22, 50, 20);
    moveRight(panel::kInfoCheckbox, 250, -22, 50, 20);
    moveRight(panel::kSelfShadowCheckbox, 305, -22, 50, 20);
    moveRight(panel::kGoToFrameButton, 360, -22, 40, 20);
    moveRight(panel::kGotoFrameEdit, 398, -19, 35, 14);
    moveRight(panel::kSetGoToFrameButton, 441, -22, 40, 20);

    RefreshVisibleControls(window, panel::kModelEditToggle, panel::kCoordAxisCheckbox);
}

} // namespace mikudancestudio
