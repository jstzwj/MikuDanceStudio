#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <commctrl.h>
#include <d3d9.h>

#include <algorithm>
#include <iterator>
#include <cstdio>
#include <cstdlib>

#include "mikudancestudio/accessory_layout.hpp"
#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "../app/pump_input.hpp"
#include "panel_input.hpp"
#include "panel_number.hpp"
#include "slider_position.hpp"

namespace mikudancestudio {
namespace {

constexpr ViewportDragScalar kPanelPi = 3.141592f;

float Radians(float degrees) {
    return static_cast<float>(degrees * kPanelPi / 180);
}

void SetBoneRotation(MMDApp& app, mdl::BoneRecord& bone, int field, float degrees) {
    auto& x = app.BoneRotationEditDegreesX();
    auto& y = app.BoneRotationEditDegreesY();
    auto& z = app.BoneRotationEditDegreesZ();
    x = Radians(field == panel::kReadoutRotXEdit ? degrees : x);
    y = Radians(-(field == panel::kReadoutRotYEdit ? degrees : y));
    z = Radians(-(field == panel::kReadoutRotZEdit ? degrees : z));

    d3dx::D3DXMATRIXF rotation{}, axis{};
    d3dx::Api::rotZ(&rotation, z);
    d3dx::Api::rotX(&axis, x);
    d3dx::Api::multiply(&rotation, &rotation, &axis);
    d3dx::Api::rotY(&axis, y);
    d3dx::Api::multiply(&rotation, &rotation, &axis);
    d3dx::Api::quatFromMatrix(bone.rotQuat, &rotation);
}

void CommitReadout(MMDApp& app, int field, float value) {
    if (app.CameraMode()) {
        switch (field) {
        case panel::kReadoutPosXEdit:
            app.CameraPositionX() = value;
            break;
        case panel::kReadoutPosYEdit:
            app.CameraPositionY() = value;
            break;
        case panel::kReadoutPosZEdit:
            app.CameraPositionZ() = app.CameraParentModel() >= 0 ? -value : value;
            break;
        case panel::kReadoutRotXEdit:
            app.CameraPitch() = Radians(-value);
            break;
        case panel::kReadoutRotYEdit:
            app.CameraYaw() = Radians(value);
            break;
        case panel::kReadoutRotZEdit:
            app.CameraRoll() = Radians(value);
            break;
        case panel::kReadoutDistEdit:
            app.CameraDistance() = -value;
            break;
        }
        SelectTimelineTrack(GlobalTimelineTrack::Camera);
        return;
    }

    auto* model = app.SelectedModel();
    if (!model || field == panel::kReadoutDistEdit || model->selectedBone < 0)
        return;
    const int index = model->selectedBone;
    PushBoneEditUndo(&app);
    auto& bone = model->boneTable[index];
    if (field <= panel::kReadoutPosZEdit)
        bone.trans[field - panel::kReadoutPosXEdit] = value;
    else
        SetBoneRotation(app, bone, field, value);
    model->bonePhysicsState[index] = 1;
}

void CommitAccessory(MMDApp& app, int field, float value) {
    const int slot = app.SelectedAccessorySlot();
    if (auto* accessory = app.AccessorySlot(slot)) {
        if (field <= panel::kAccPosZEdit) {
            accessory->position[field - panel::kAccPosXEdit] = value;
        } else if (field <= panel::kAccRotZEdit) {
            // Accessory angles divide before multiplying, unlike the viewport readouts.
            accessory->rotation[field - panel::kAccRotXEdit] =
                static_cast<float>(static_cast<ViewportDragScalar>(value) / 180 * kPanelPi);
        } else if (field == panel::kAccScaleEdit) {
            accessory->scale = value;
        } else {
            accessory->opacity = std::clamp(value, 0.0f, 1.0f);
            char text[32];
            sprintf_s(text, "%3.2f", PanelDecimal(accessory->opacity));
            panel::ReplaceEditText(app.MainWindow(), field, text);
        }
    }
    SelectAccessoryTimelineTrack(slot);
}

void CommitSliderEdit(MMDApp& app, const panel::SliderBinding& binding, const char* text) {
    const HWND slider = GetDlgItem(app.MainWindow(), binding.slider);
    const int field = binding.edit;
    if (field == panel::kFovEdit) {
        app.CameraFov() = static_cast<float>(std::atoi(text));
        SendMessageA(slider, TBM_SETPOS, TRUE, static_cast<int>(app.CameraFov()));
        ApplyPanelFov(app);
    } else if (field >= panel::kLightColorEditR && field <= panel::kLightDirEditZ) {
        int position;
        if (field <= panel::kLightColorEditB) {
            position = std::atoi(text);
            app.LightColor()[field - panel::kLightColorEditR] = position / 256.0f;
        } else {
            const float value = static_cast<float>(std::atof(text));
            app.LightDirection()[field - panel::kLightDirEditX] = value;
            position = SliderPositionInHundredths(value);
        }
        SendMessageA(slider, TBM_SETPOS, TRUE, position);
        SelectTimelineTrack(GlobalTimelineTrack::Light);
    } else if (binding.morphLane >= 0) {
        const float weight = static_cast<float>(std::atof(text));
        if (auto* model = app.SelectedModel()) {
            const int index = model->selectedMorphs[binding.morphLane];
            if (model->morphs && index >= 0)
                model->morphs[index].value = weight;
        }
        SendMessageA(slider, TBM_SETPOS, TRUE, SliderPositionInHundredths(weight));
    }
}

} // namespace

void CommitEditControlTail(MMDApp* app, HWND edit) {
    const HWND owner = app->FloatingWindow() ? app->FloatingWindow() : app->MainWindow();
    const int field = GetDlgCtrlID(edit);
    if (field >= panel::kReadoutPosXEdit && field <= panel::kReadoutDistEdit &&
        edit == GetDlgItem(owner, field)) {
        char text[100]{};
        GetWindowTextA(edit, text, sizeof text);
        CommitReadout(*app, field, static_cast<float>(std::atof(text)));
    }
    PostViewRefresh(app);
}

void CommitEditControl(MMDApp* app, HWND edit) {
    app->state.enterKeyState = 1;
    const HWND window = app->MainWindow();
    const int field = GetDlgCtrlID(edit);
    if (edit && edit == GetDlgItem(window, field)) {
        char text[8]{};
        if (field == panel::kCurrentFrameEdit) {
            GetWindowTextA(edit, text, sizeof text);
            app->CurrentFrame() = std::atoi(text);
            if (app->CurrentFrame() < 0) {
                app->CurrentFrame() = 0;
                SetWindowTextA(edit, "0");
            }
            RefreshAfterFrameApply(app);
            PostViewRefresh(app);
        } else if (field == panel::kSelfShadowRangeEdit) {
            CommitSelfShadowRange(*app, window);
            SelectTimelineTrack(GlobalTimelineTrack::SelfShadow);
        } else if (field >= panel::kAccPosXEdit && field <= panel::kAccOpacityEdit) {
            GetWindowTextA(edit, text, sizeof text);
            CommitAccessory(*app, field, static_cast<float>(std::atof(text)));
        } else if (auto* binding = panel::FindSlider(field); binding && field == binding->edit) {
            GetWindowTextA(edit, text, sizeof text);
            CommitSliderEdit(*app, *binding, text);
        }
    }
    CommitEditControlTail(app, edit);
}

LRESULT CALLBACK EditSubclassProc(HWND edit, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* app = g_Block;
    if (message == WM_KEYDOWN && wParam == VK_RETURN) {
        CommitEditControl(app, edit);
        SetFocus(app->MainWindow());
        return 0;
    }
    // The receiving edit commits the control that previously had focus.
    if (message == WM_SETFOCUS)
        CommitEditControl(app, reinterpret_cast<HWND>(wParam));
    return CallWindowProcA(app->OriginalEditProc(), edit, message, wParam, lParam);
}

LRESULT CALLBACK TrackbarSubclassProc(HWND slider, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* app = g_Block;
    if (message == WM_LBUTTONUP)
        SetFocus(app->MainWindow());
    return CallWindowProcA(app->OriginalTrackbarProc(), slider, message, wParam, lParam);
}

namespace {

constexpr int kStandaloneEdits[] = {
    panel::kCurrentFrameEdit, panel::kAccPosXEdit,     panel::kAccPosYEdit,
    panel::kAccPosZEdit,      panel::kAccRotXEdit,     panel::kAccRotYEdit,
    panel::kAccRotZEdit,      panel::kAccScaleEdit,    panel::kAccOpacityEdit,
    panel::kReadoutPosXEdit,  panel::kReadoutPosYEdit, panel::kReadoutPosZEdit,
    panel::kReadoutRotXEdit,  panel::kReadoutRotYEdit, panel::kReadoutRotZEdit,
    panel::kReadoutDistEdit,  panel::kGotoFrameEdit,
};

void Subclass(HWND control, WNDPROC proc, WNDPROC& original) {
    const auto current = reinterpret_cast<WNDPROC>(GetWindowLongPtrA(control, GWLP_WNDPROC));
    if (!current || current == proc)
        return;
    if (!original)
        original = current;
    SetWindowLongPtrA(control, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(proc));
}

} // namespace

void InstallControlSubclass(MMDApp* app, HWND control, int id) {
    if (!control)
        return;
    const auto* binding = panel::FindSlider(id);
    if (binding && binding->slider == id)
        Subclass(control, TrackbarSubclassProc, app->OriginalTrackbarProc());
    else if (binding || std::find(std::begin(kStandaloneEdits), std::end(kStandaloneEdits), id) !=
                            std::end(kStandaloneEdits))
        Subclass(control, EditSubclassProc, app->OriginalEditProc());
}

void InstallControlSubclasses(MMDApp* app, HWND window) {
    for (int id : kStandaloneEdits)
        InstallControlSubclass(app, GetDlgItem(window, id), id);
    for (const auto& binding : panel::kSliders) {
        InstallControlSubclass(app, GetDlgItem(window, binding.slider), binding.slider);
        if (binding.edit)
            InstallControlSubclass(app, GetDlgItem(window, binding.edit), binding.edit);
    }
}

} // namespace mikudancestudio
