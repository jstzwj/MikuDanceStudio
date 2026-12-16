#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <commctrl.h>

#include <cstring>

#include "mikudancestudio/accessory_layout.hpp"
#include "mikudancestudio/font_names.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "panel_input.hpp"

namespace mikudancestudio {
namespace {

bool IsControlActive(MMDApp& app, UINT_PTR id) {
    switch (id) {
    case panel::kPlayButton:
        return app.PlaybackActive() & 1;
    case panel::kPerspectiveCheckbox:
        return !app.CameraPerspective();
    case panel::kFollowCameraCheckbox:
        return app.state.followCameraEnabled & 1;
    case panel::kInfoCheckbox:
        return app.FpsOverlayEnabled() & 1;
    case panel::kCoordAxisCheckbox:
        return app.GroundGridEnabled() & 1;
    case panel::kFrameVolumeCheckbox:
        return app.FrameVolumeControlEnabled() & 1;
    case panel::kBoneSelectRadio:
        return app.EditMode() == ViewportEditMode::Bone;
    case panel::kBoxSelectRadio:
        return app.EditMode() == ViewportEditMode::BoneBox;
    case panel::kBoneMoveRadio:
        return app.EditMode() == ViewportEditMode::Move;
    case panel::kBoneRotateRadio:
        return app.EditMode() == ViewportEditMode::Rotate;
    case panel::kEditOffCheckbox:
    case panel::kEditMode1Checkbox:
    case panel::kEditMode2Checkbox:
        return app.SelfShadowMode() == static_cast<int>(id) - panel::kEditOffCheckbox;
    case panel::kSelfShadowCheckbox:
        return IsDlgButtonChecked(app.MainWindow(), panel::kSelfShadowCheckbox) == BST_CHECKED ||
               IsDlgButtonChecked(app.FloatingWindow(), panel::kSelfShadowCheckbox) == BST_CHECKED;
    case panel::kPhysicsCheckbox:
        return IsDlgButtonChecked(app.MainWindow(), panel::kPhysicsCheckbox) == BST_CHECKED;
    case panel::kShadowCheckbox:
    case panel::kAddBlendCheckbox: {
        const auto* model = app.CameraMode() ? nullptr : app.SelectedModel();
        return model &&
               (id == panel::kShadowCheckbox ? model->shadowEnabled : model->additiveBlend);
    }
    case panel::kAccessoryAddBlendCheckbox: {
        const auto* accessory = app.AccessorySlot(app.SelectedAccessorySlot());
        return accessory && accessory->additiveBlend;
    }
    default:
        return false;
    }
}

COLORREF ControlTextColor(MMDApp& app, UINT_PTR id) {
    if (IsControlActive(app, id))
        return RGB(0, 100, 200);
    if (id == panel::kCameraDistanceButton)
        return RGB(0, 0, 0);
    if (app.PlaybackActive())
        return CLR_INVALID;

    switch (id) {
    case panel::kResetPositionXButton:
    case panel::kResetRotationXButton:
        return RGB(150, 0, 0);
    case panel::kResetPositionYButton:
    case panel::kResetRotationYButton:
        return RGB(0, 100, 0);
    case panel::kResetPositionZButton:
    case panel::kResetRotationZButton:
        return RGB(0, 0, 150);
    default:
        return CLR_INVALID;
    }
}

void DrawControlText(MMDApp& app, const NMCUSTOMDRAW& draw, COLORREF color) {
    SetTextColor(draw.hdc, color);
    char text[256]{};
    GetWindowTextA(draw.hdr.hwndFrom, text, sizeof text);
    SetBkMode(draw.hdc, TRANSPARENT);

    LOGFONTA description{};
    description.lfHeight = app.EnglishUI() ? 13 : 12;
    description.lfWeight = FW_BOLD;
    description.lfCharSet = SHIFTJIS_CHARSET;
    strcpy_s(description.lfFaceName, app.EnglishUI() ? "Tahoma" : kMsPGothicSjis);
    const HFONT font = CreateFontIndirectA(&description);
    const auto previous = SelectObject(draw.hdc, font);
    RECT bounds = draw.rc;
    DrawTextA(draw.hdc, text, -1, &bounds, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(draw.hdc, previous);
    DeleteObject(font);
}

} // namespace

HBRUSH ControlBackgroundBrush(HWND control) {
    if (!control)
        return nullptr;
    const int id = GetDlgCtrlID(control);
    const auto* binding = panel::FindSlider(id);
    if (!binding || binding->slider != id || GetDlgItem(g_Block->MainWindow(), id) != control)
        return nullptr;
    return g_Block->UiBrush(binding->brush);
}

LRESULT HandleNotify(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    const auto* header = reinterpret_cast<const NMHDR*>(lParam);
    if (header && header->code == NM_CUSTOMDRAW) {
        const auto& draw = *reinterpret_cast<const NMCUSTOMDRAW*>(lParam);
        if (draw.dwDrawStage == CDDS_PREPAINT) {
            const COLORREF color = ControlTextColor(*g_Block, header->idFrom);
            if (color != CLR_INVALID) {
                DrawControlText(*g_Block, draw, color);
                return CDRF_SKIPDEFAULT;
            }
        }
    }
    return DefWindowProcA(hwnd, message, wParam, lParam);
}

} // namespace mikudancestudio
