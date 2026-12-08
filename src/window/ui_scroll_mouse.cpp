// ===========================================================================
// VA 0x0044BB30 - HandleVScroll  (original: sub_44BB30)
// ===========================================================================
// WM_VSCROLL handler, dispatched from WndProc 0x4C3A10 with lParam = control
// HWND (a2) and wParam = scroll code (a3).  Two controls are recognized:
//
//   control 427 (timeline strip) - wParam low 16 bits (zero-extended,
//   movzx) is the SB_ code; codes 4 and 6+ are ignored (default):
//     0 = SB_LINEUP / 1 = SB_LINEDOWN : delta = -/+ 1
//     2 = SB_PAGEUP / 3 = SB_PAGEDOWN : delta = -/+ this+2388 (page step)
//     5 = SB_THUMBTRACK               : delta = HIWORD(wParam) - this+2392
//   The adjusted field depends on this+760 (0x2F8, kByteOptflag0):
//     set   -> this+645704 (0x9DA48), clamped to [0, this+645708-2]
//     clear -> current model (slot ptr this+1920[this+2320]) +12716,
//              clamped to [0, model+12712-2]
//   Every path ends with RebuildTimelineTrackPanel (0x42F1E0) exactly once.
//
//   control 534 (alpha slider) - TBM_GETPOS (0x400) read; 100-pos stored to
//   this+672804 (0xA4424) and passed to SetFrameNormalized (0x4C2B80).
//
// Reference: ../translated/MikuMikuDance/fcn_0044bb30.cpp
// =========================================================================//
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <commctrl.h>

#include <cstdint>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/panel_controls.hpp"

namespace mikudancestudio {

// Forward declaration for a function ported in this wave whose body lives
// in ui_timeline_gfx.cpp (not yet added to ported_funcs.hpp; declared here
// with its original VA).
void SetFrameNormalized(int frame); // VA 0x004C2B80

void HandleVScroll(LPARAM lParam, WPARAM wParam) {
    MMDApp* app = g_Block;
    HWND hwnd = static_cast<HWND>(app->Hwnd());
    const HWND ctrl = reinterpret_cast<HWND>(lParam); // a2: control HWND
    const std::uint32_t code = LOWORD(wParam);        // a3: SB_ code

    if (ctrl == GetDlgItem(hwnd, panel::kTimelineVScroll)) {
        if (app->CameraMode() != 0) {
            // mode 0x2F8 set: operate on the app timeline frame counter
            switch (code) {
            case SB_LINEUP:
                --app->DisplayObjectListScrollPosition();
                break;
            case SB_LINEDOWN:
                ++app->DisplayObjectListScrollPosition();
                break;
            case SB_PAGEUP:
                app->DisplayObjectListScrollPosition() -= app->state.scrollNPage;
                break;
            case SB_PAGEDOWN:
                app->DisplayObjectListScrollPosition() += app->state.scrollNPage;
                break;
            case SB_THUMBTRACK:
                app->DisplayObjectListScrollPosition() +=
                    static_cast<std::int32_t>(HIWORD(wParam)) - app->state.scrollNPos;
                break;
            default:
                break;
            }
            if (app->DisplayObjectListScrollPosition() < 0)
                app->DisplayObjectListScrollPosition() = 0;
            const int upper = app->DisplayObjectListMatchCount() - 2;
            if (app->DisplayObjectListScrollPosition() > upper)
                app->DisplayObjectListScrollPosition() = upper;
        } else {
            mdl::ModelRecord* model = app->SelectedModel();
            mikudancestudio::mdl::ModelRecord& record = *model;
            switch (code) {
            case SB_LINEUP:
                --record.boneListPos;
                break;
            case SB_LINEDOWN:
                ++record.boneListPos;
                break;
            case SB_PAGEUP:
                record.boneListPos -= app->state.scrollNPage;
                break;
            case SB_PAGEDOWN:
                record.boneListPos += app->state.scrollNPage;
                break;
            case SB_THUMBTRACK:
                record.boneListPos +=
                    static_cast<std::int32_t>(HIWORD(wParam)) - app->state.scrollNPos;
                break;
            default:
                break;
            }
            if (record.boneListPos < 0)
                record.boneListPos = 0;
            if (record.boneListPos > record.boneListRows - 2)
                record.boneListPos = record.boneListRows - 2;
        }
        RebuildTimelineTrackPanel(app); // 0x42F1E0
        return;
    }

    if (ctrl == GetDlgItem(hwnd, panel::kFrameVolumeSlider)) {
        HWND slider = GetDlgItem(hwnd, panel::kFrameVolumeSlider);
        LRESULT pos = SendMessageA(slider, TBM_GETPOS, 0, 0);
        app->FrameNormalization() = 100 - static_cast<int>(pos);
        SetFrameNormalized(100 - static_cast<int>(pos)); // 0x4C2B80
    }
}

// Main-window mouse wheel (original VA 0x0044BD70).
void HandleMouseWheel(int delta) {
    MMDApp* app = g_Block;
    HWND hwnd = static_cast<HWND>(app->Hwnd());
    const std::int16_t wheel = static_cast<std::int16_t>(delta); // original __int16

    if (app->MouseX() <= app->SidebarWidth()) {
        // Scroll the timeline three lines per wheel message.
        if (wheel <= 0) {
            HandleVScroll(reinterpret_cast<LPARAM>(GetDlgItem(hwnd, panel::kTimelineVScroll)), 1);
            HandleVScroll(reinterpret_cast<LPARAM>(GetDlgItem(hwnd, panel::kTimelineVScroll)), 1);
            HandleVScroll(reinterpret_cast<LPARAM>(GetDlgItem(hwnd, panel::kTimelineVScroll)), 1);
        } else {
            HandleVScroll(reinterpret_cast<LPARAM>(GetDlgItem(hwnd, panel::kTimelineVScroll)), 0);
            HandleVScroll(reinterpret_cast<LPARAM>(GetDlgItem(hwnd, panel::kTimelineVScroll)), 0);
            HandleVScroll(reinterpret_cast<LPARAM>(GetDlgItem(hwnd, panel::kTimelineVScroll)), 0);
        }
        return;
    }

    const int parentModel = app->CameraParentModel();
    const auto cameraMode = app->CameraMode();
    if ((cameraMode & 1) != 0 && parentModel >= 0) {
        app->CameraPositionZ() = wheel * 0.05f + app->CameraPositionZ();
    } else if (cameraMode == 0 && (app->state.followCameraEnabled & 1) != 0 &&
               app->PlaybackActive() == 0 && parentModel >= 0 &&
               parentModel == app->SelectedModelSlot()) {
        app->state.viewDirty = 1;
        app->WindowLayoutReady() = 0;
        InvalidateSelectionReadouts(app);
        app->WindowLayoutReady() = 1;
        app->state.b6568482 = 1;
        PostViewRefresh(app);
        return;
    } else {
        app->CameraDistance() = wheel * 0.05f + app->CameraDistance();
    }

    SelectTimelineTrack(GlobalTimelineTrack::Camera);
    PostViewRefresh(app);
}

} // namespace mikudancestudio
