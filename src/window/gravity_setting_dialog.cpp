// Gravity dialog: initialization, edit subclass, channel updates and registration.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <commctrl.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "../physics/gravity.hpp"
#include "mikudancestudio/physics_scene.hpp"
#include "btBulletDynamicsCommon.h"
#include "dialog_scaffold.hpp"
#include "frame_key_selection.hpp"
#include "slider_position.hpp"
#include "panel_input.hpp"
#include "panel_number.hpp"

namespace mikudancestudio {
void RefreshGravityControls(MMDApp& app, HWND dialog, bool initialize) {
    char text[64];
    const auto writeValue = [&](int id, float value) {
        sprintf_s(text, "%3.2f", PanelDecimal(value));
        SetDlgItemTextA(dialog, id, text);
    };
    writeValue(panel::kGravityAccelEdit, app.GravityMagnitude());
    for (int axis = 0; axis < 3; ++axis)
        writeValue(panel::kGravityDirXEdit + axis, app.GravityDirection()[axis]);

    for (int axis = 0; axis < 3; ++axis) {
        const HWND slider = GetDlgItem(dialog, panel::kGravityDirXSlider + axis);
        if (initialize) {
            SendMessageA(slider, TBM_SETRANGEMIN, FALSE, -100);
            SendMessageA(slider, TBM_SETRANGEMAX, FALSE, 100);
            SendMessageA(slider, TBM_SETTICFREQ, 1000, 0);
        }
        SendMessageA(slider, TBM_SETPOS, TRUE,
                     SliderPositionInHundredths(app.GravityDirection()[axis]));
    }

    sprintf_s(text, "%d", app.GravityNoise());
    SetDlgItemTextA(dialog, panel::kGravityNoiseEdit, text);
    const bool enabled = app.GravityNoiseEnabled() != 0;
    CheckDlgButton(dialog, panel::kGravityNoiseCheckbox, enabled ? BST_CHECKED : BST_UNCHECKED);
    EnableWindow(GetDlgItem(dialog, panel::kGravityNoiseEdit), enabled);
}

namespace {

void SetGravityChannel(MMDApp& app, int channel, float value) {
    if (channel == panel::kGravityNoiseEdit) {
        app.GravityNoise() = static_cast<int>(value);
    } else {
        if (channel == panel::kGravityAccelEdit)
            app.GravityMagnitude() = value;
        else
            app.GravityDirection()[channel - panel::kGravityDirXEdit] = value;
        EnsureGravityDirection(app);
        if (auto* physics = app.Physics(); physics && physics->world)
            physics->world->setGravity(GravityVector(app.state));
    }
    SelectTimelineTrack(GlobalTimelineTrack::Gravity);
}

void ApplyGravityEdit(MMDApp* app, HWND edit) {
    const HWND dialog = app->GravitySettingDialog();
    const int id = GetDlgCtrlID(edit);
    if (id < panel::kGravityAccelEdit || id > panel::kGravityNoiseEdit ||
        edit != GetDlgItem(dialog, id))
        return;

    char text[256];
    GetWindowTextA(edit, text, sizeof text);
    const float value = static_cast<float>(std::atof(text));
    if (id >= panel::kGravityDirXEdit && id <= panel::kGravityDirZEdit) {
        const int axis = id - panel::kGravityDirXEdit;
        SendDlgItemMessageA(dialog, panel::kGravityDirXSlider + axis, TBM_SETPOS, TRUE,
                            SliderPositionInHundredths(value));
    }
    SetGravityChannel(*app, id, value);
}

LRESULT CALLBACK GravitySettingEditSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    MMDApp* app = g_Block;
    if (msg == WM_KEYDOWN && wParam == VK_RETURN) {
        ApplyGravityEdit(app, hwnd);
    }
    return CallWindowProcA(app->GravitySettingEditProc(), hwnd, msg, wParam, lParam);
}

void ApplyGravitySettingDialog(MMDApp* app) {
    app->SceneModified() = 1;
    editor::ClearGlobalKeySelection(*app);
    RegisterGravityKeyCurrent(app, app->CurrentFrame());
    SelectTimelineTrack(GlobalTimelineTrack::Gravity);
    PanelPaint(app);
}

} // namespace

INT_PTR CALLBACK GravitySettingDlgProc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam) {
    MMDApp* app = g_Block;
    const HWND hCtrl = reinterpret_cast<HWND>(lParam);
    if (msg == WM_INITDIALOG) {
        MakeDialogTopmostIfRequested(app, hDlg);
        app->GravitySettingEditProc() = reinterpret_cast<WNDPROC>(
            GetWindowLongPtrA(GetDlgItem(hDlg, panel::kGravityAccelEdit), GWLP_WNDPROC));
        for (int i = panel::kGravityAccelEdit; i <= panel::kGravityNoiseEdit; ++i) {
            SetWindowLongPtrA(GetDlgItem(hDlg, i), GWLP_WNDPROC,
                              reinterpret_cast<LONG_PTR>(GravitySettingEditSubclassProc));
        }
        RefreshGravityControls(*app, hDlg, true);
        return 0;
    }
    if (msg == WM_COMMAND) {
        const WORD id = LOWORD(wParam);
        if (id == panel::kGravityNoiseCheckbox) {
            const bool enabled = IsDlgButtonChecked(hDlg, id) == BST_CHECKED;
            app->GravityNoiseEnabled() = enabled;
            EnableWindow(GetDlgItem(hDlg, panel::kGravityNoiseEdit), enabled);
        } else if (HIWORD(wParam) == EN_UPDATE) {
            ApplyGravityEdit(app, hCtrl);
        } else if (id == IDOK) {
            ApplyGravitySettingDialog(app);
        } else if (id == IDCANCEL) {
            DestroyWindow(hDlg);
            app->GravitySettingDialog() = nullptr;
            ApplyGravityTrack(app);
            return 1;
        }
        return 0;
    }
    if (msg != WM_HSCROLL)
        return 0;
    for (int axis = 0; axis < 3; ++axis) {
        if (hCtrl != GetDlgItem(hDlg, panel::kGravityDirXSlider + axis))
            continue;
        const double value = SendMessageA(hCtrl, TBM_GETPOS, 0, 0) / 100.0;
        char text[32];
        sprintf_s(text, "%3.2f", value);
        const int edit = panel::kGravityDirXEdit + axis;
        SetDlgItemTextA(hDlg, edit, text);
        SetGravityChannel(*app, edit, static_cast<float>(value));
        break;
    }
    return 1;
}

} // namespace mikudancestudio
