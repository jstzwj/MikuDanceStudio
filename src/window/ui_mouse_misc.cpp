#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <cstdint>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/panel_controls.hpp"

namespace mikudancestudio {

void HandleLButtonDblClk(MMDApp* app) {
    if (app->FullscreenMode() != 0) // 655988 (0xA0274)
        return;

    const HWND hwnd = static_cast<HWND>(app->state.hwnd); // 657080
    app->CameraAttachmentTransformSuppressed() = 0;
    RECT rect;
    GetClientRect(hwnd, &rect); // output never read in the original

    // compact-panel geometry gate (asm order: width < sidebar-18, height
    // < 160, height > 144, width > 100, then byte 0x330 clear)
    if (app->MouseY() > 144 && app->MouseY() < 160 && app->MouseX() < app->SidebarWidth() - 18 &&
        app->MouseX() > 100 && app->PlaybackActive() == 0) {
        SeekTimelineAtX(app, app->MouseX());
    }
}

// ===========================================================================
// VA 0x004632F0 - HandleMouseActivate  (original: sub_4632F0)
// ===========================================================================
// Panel-activation on right-button double click.  x64 ground truth: both
// window procedures dispatch it from WM_RBUTTONDBLCLK (case 518), NOT
// WM_MOUSEACTIVATE - main WndProc sub_7FF7CB4FBBF0 @0x7FF7CB4FC2C9 and
// the separate-window RecWndProc twin sub_7FF7CB4C48A0 @0x7FF7CB4C4B29;
// 0x21 falls through to DefWindowProc in both.  (The historical
// "WM_MOUSEACTIVATE @ 0x4C41A6/0x466C6E" reading was a misclassification.)
// The original returns an HWND/BOOL
// (sub_44D940's / SetForegroundWindow's / SetCursorPos's result, or
// GetClientRect's BOOL when byte 0x330 is set); the project's void
// signature drops it (both callers return 0).
//
// Guard: byte this+0x330 (816) set -> no-op.
//
// Body (this+4 / this+8 are the window width / height fields):
//   fg = GetForegroundWindow();  cached = this+0xA0D38 (658744)
//   byte this+0x2F8 (kByteOptflag0) set:
//     if fg == cached OR this+8 <= clientBottom - 158:
//       CB_SETCURSEL (0x14E) on combo 0x1B4 (436) with wParam =
//       this+0xA042C (656428), then sub_44D940 (0x44D940, panel mode
//       rebuild) and return
//   byte 0x2F8 clear:
//     if this+8 > clientBottom - 158 AND fg != cached:
//       CB_SETCURSEL(436, 0), sub_44D940, return
//     else if this+0x914 (2324) != 0:
//       checkboxes 0x1EB (491), 0x1EC (492), 0x1ED (493) -> BM_SETCHECK 0,
//       0x1EA (490) -> BM_SETCHECK 1; this+0x914 = 0; cursor re-target
//       when this+8 > (int)((double)this+0xA0D4C - f*80.0) &&
//       this+4 > (int)((double)this+0xA0D48 - f*127.0) &&
//       this+4 < this+0xA0D48 && this+8 < this+0xA0D4C, where f =
//       float at locale-sub + 0x1D4F0 (120048): Point = (40,150) ->
//       ClientToScreen -> SetCursorPos; byte this+0x9F12C (651564) = 1;
//       SetForegroundWindow(hwnd)
//     else (this+0x914 == 0):
//       all four checkboxes -> BM_SETCHECK 0; this+0x914 = 2;
//       Point = (this+0xA0D48 - (int)(f*110.0),
//                this+0xA0D4C - (int)(f*65.0)); ClientToScreen against
//       cached window (also SetForegroundWindow(cached)) when non-null,
//       else against the main hwnd; SetCursorPos; byte 0x9F12C = 1.
//
// Reference: ../translated/MikuMikuDance/fcn_004632f0.cpp
//   NOTE: the translated file is a register-tracking re-render whose
//   control flow does not match the binary (it invents tick-count paths
//   and merges the branches); this port follows the IDA decompilation of
//   MikuMikuDance.exe 0x4632F0.
// =========================================================================//
void HandleMouseActivate(MMDApp* app) {
    const HWND hwnd = static_cast<HWND>(app->state.hwnd); // 657080
    RECT rect;
    GetClientRect(hwnd, &rect);
    if (app->PlaybackActive() != 0)
        return;

    const HWND fg = GetForegroundWindow();
    const HWND cached = app->FloatingWindow(); // 658744 (0xA0D38)

    if (app->CameraMode() != 0) { // 760 (0x2F8)
        // mode row: keep the combo selection in sync with the panel state
        if (fg == cached || app->MouseY() <= rect.bottom - 158) {
            SendMessageA(GetDlgItem(hwnd, panel::kMainComboModel), CB_SETCURSEL,
                         app->MainModelComboSelection(), 0); // 656428 (0xA042C)
            ApplyModelComboSelection(app);                   // 0x44D940 (ui_model_reload.cpp)
            return;
        }
    } else if (app->MouseY() > rect.bottom - 158 && fg != cached) {
        SendMessageA(GetDlgItem(hwnd, panel::kMainComboModel), CB_SETCURSEL, 0, 0);
        ApplyModelComboSelection(app); // 0x44D940 (ui_model_reload.cpp)
        return;
    } else if (app->EditMode() != ViewportEditMode::Bone) {
        // panel already active: checkboxes 491/492/493 off, 490 on
        SendMessageA(GetDlgItem(hwnd, panel::kBoxSelectRadio), BM_SETCHECK, 0, 0);
        SendMessageA(GetDlgItem(hwnd, panel::kBoneMoveRadio), BM_SETCHECK, 0, 0);
        SendMessageA(GetDlgItem(hwnd, panel::kBoneRotateRadio), BM_SETCHECK, 0, 0);
        SendMessageA(GetDlgItem(hwnd, panel::kBoneSelectRadio), BM_SETCHECK, 1, 0);
        app->EditMode() = ViewportEditMode::Bone;

        const float scale = app->Renderer()->viewScale;        // locale-sub + 0x1D4F0
        const std::int32_t hideLeft = app->state.hideLeft;     // 658760 (0xA0D48)
        const std::int32_t hideBottom = app->state.hideBottom; // 658764 (0xA0D4C)
        const std::int32_t winW = app->MouseX();
        const std::int32_t winH = app->MouseY();

        // fild/fmul/fsubp/ftol2_sse: truncation of the double expression
        const bool inside = winH > static_cast<std::int32_t>(static_cast<double>(hideBottom) -
                                                             static_cast<double>(scale) * 80.0) &&
                            winW > static_cast<std::int32_t>(static_cast<double>(hideLeft) -
                                                             static_cast<double>(scale) * 127.0);
        if ((inside && winW < hideLeft) && winH < hideBottom) {
            POINT pt;
            pt.x = 40;  // 0x28
            pt.y = 150; // 0x96
            ClientToScreen(hwnd, &pt);
            SetCursorPos(pt.x, pt.y);
            app->state.separateWindowMouseSeen = 1; // 651564 (0x9F12C)
            SetForegroundWindow(hwnd);
        }
    } else {
        // panel inactive: all four checkboxes off, cursor parked at the
        // scaled panel corner
        SendMessageA(GetDlgItem(hwnd, panel::kBoxSelectRadio), BM_SETCHECK, 0, 0);
        SendMessageA(GetDlgItem(hwnd, panel::kBoneMoveRadio), BM_SETCHECK, 0, 0);
        SendMessageA(GetDlgItem(hwnd, panel::kBoneRotateRadio), BM_SETCHECK, 0, 0);
        SendMessageA(GetDlgItem(hwnd, panel::kBoneSelectRadio), BM_SETCHECK, 0, 0);
        app->EditMode() = ViewportEditMode::None;

        const float scale = app->Renderer()->viewScale; // locale-sub + 0x1D4F0
        POINT pt;
        pt.x = app->state.hideLeft - static_cast<std::int32_t>(static_cast<double>(scale) * 110.0);
        pt.y = app->state.hideBottom - static_cast<std::int32_t>(static_cast<double>(scale) * 65.0);
        if (cached != nullptr) {
            ClientToScreen(cached, &pt);
            SetForegroundWindow(cached);
        } else {
            ClientToScreen(hwnd, &pt);
        }
        SetCursorPos(pt.x, pt.y);
        app->state.separateWindowMouseSeen = 1; // 651564 (0x9F12C)
    }
}

} // namespace mikudancestudio
