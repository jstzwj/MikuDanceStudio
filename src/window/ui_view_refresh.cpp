#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <cmath>
#include <cstdint>
#include <cstdio>

#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "panel_number.hpp"
#include "../app/pump_input.hpp"

namespace mikudancestudio {

void InvalidateSelectionReadouts(MMDApp* app) {
    const HWND window = app->ViewportWindow();
    RECT client{};
    GetClientRect(window, &client);
    const int left = app->FloatingWindow() ? 0 : app->SidebarWidth() + 9;
    const auto& view = app->ViewportRect();
    const RECT heading{left + 10, view.top - 22, client.right - 450, view.top - 1};
    const RECT selection{left + 68, view.bottom, left + 139, view.bottom + 30};
    InvalidateRect(window, &heading, FALSE);
    InvalidateRect(window, &selection, FALSE);
}

namespace {

void DisplayNumber(HWND window, int id, double value, int decimals) {
    char text[256];
    sprintf_s(text, "%.*f", decimals, PanelDecimal(value));
    SetDlgItemTextA(window, id, text);
}

ViewportDragScalar Degrees(ViewportDragScalar radians) {
    return radians / 3.141592f * 180;
}

float CleanAngle(float angle) {
    return std::fabs(angle) < 1e-6f ? 0.0f : angle;
}

float ReadoutValue(float value) {
    return std::fabs(value) < 1e-7f ? 0.0f : value;
}

void ShowCameraReadouts(MMDApp& app, HWND window) {
    const bool parented = app.CameraParentModel() >= 0;
    DisplayNumber(window, panel::kReadoutPosXEdit, app.CameraPositionX(), 2);
    DisplayNumber(window, panel::kReadoutPosYEdit, app.CameraPositionY(), 2);
    DisplayNumber(window, panel::kReadoutPosZEdit,
                  parented ? -app.CameraPositionZ() : app.CameraPositionZ(), 2);
    const float pitch = static_cast<float>(Degrees(-app.CameraPitch()));
    DisplayNumber(window, panel::kReadoutRotXEdit, ReadoutValue(pitch), 1);
    DisplayNumber(window, panel::kReadoutRotYEdit, Degrees(app.CameraYaw()), 1);
    DisplayNumber(window, panel::kReadoutRotZEdit, Degrees(app.CameraRoll()), 1);
    const float distance = parented ? 0.0f : ReadoutValue(-app.CameraDistance());
    DisplayNumber(window, panel::kReadoutDistEdit, distance, 2);
}

void UpdateBoneAngles(MMDApp& app, const float* rotation) {
    d3dx::D3DXMATRIXF matrix;
    d3dx::Api::matrixRotationQuaternion(&matrix, rotation);
    const auto& m = matrix.m;
    // x86 evaluates trig functions and degree conversion in double precision.
    const ViewportDragScalar xy = m[0][1];
    const ViewportDragScalar zx = m[2][0];
    float roll = static_cast<float>(std::atan2(xy, static_cast<ViewportDragScalar>(m[1][1])));
    const float pitch = static_cast<float>(std::asin(-static_cast<ViewportDragScalar>(m[2][1])));
    float yaw = static_cast<float>(std::atan2(zx, static_cast<ViewportDragScalar>(m[2][2])));
    const float cosine = static_cast<float>(std::cos(static_cast<ViewportDragScalar>(pitch)));
    if (std::fabs(cosine) < 1e-6f) {
        roll += xy > 0 ? 3.141592f : -3.141592f;
        yaw += zx > 0 ? 3.141592f : -3.141592f;
    }
    app.BoneRotationEditDegreesX() = static_cast<float>(Degrees(CleanAngle(pitch)));
    app.BoneRotationEditDegreesY() = static_cast<float>(Degrees(-CleanAngle(yaw)));
    app.BoneRotationEditDegreesZ() = static_cast<float>(Degrees(-CleanAngle(roll)));
}

} // namespace

void PostViewRefresh(MMDApp* app) {
    const HWND window = app->ViewportWindow();
    if (app->CameraMode()) {
        ShowCameraReadouts(*app, window);
        return;
    }

    const auto* model = app->SelectedModel();
    const int index = model ? model->selectedBone : -1;
    if (index < 0 || !model->boneTable || static_cast<unsigned>(index) >= model->boneCount) {
        for (int id = panel::kReadoutPosXEdit; id <= panel::kReadoutDistEdit; ++id)
            SetDlgItemTextA(window, id, "-----");
        return;
    }
    const auto& bone = model->boneTable[index];
    const bool useBackup = app->PlaybackPhysicsMode() == 3 && (bone.hasRigidBody & 1);
    const auto* position = useBackup ? bone.ikBackup : bone.trans;
    for (int axis = 0; axis < 3; ++axis)
        DisplayNumber(window, panel::kReadoutPosXEdit + axis, position[axis], 2);

    UpdateBoneAngles(*app, useBackup ? bone.ikBackup + 3 : bone.rotQuat);
    DisplayNumber(window, panel::kReadoutRotXEdit, ReadoutValue(app->BoneRotationEditDegreesX()),
                  1);
    DisplayNumber(window, panel::kReadoutRotYEdit, ReadoutValue(app->BoneRotationEditDegreesY()),
                  1);
    DisplayNumber(window, panel::kReadoutRotZEdit, ReadoutValue(app->BoneRotationEditDegreesZ()),
                  1);
}

} // namespace mikudancestudio
