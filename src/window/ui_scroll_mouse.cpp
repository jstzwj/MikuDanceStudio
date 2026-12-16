#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <commctrl.h>

#include <cstdint>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "../app/pump_input.hpp"

namespace mikudancestudio {

void HandleVScroll(HWND control, WPARAM scroll) {
    auto* app = g_Block;
    const HWND window = app->MainWindow();
    if (!control)
        return;
    if (control == GetDlgItem(window, panel::kFrameVolumeSlider)) {
        const auto value = SendMessageA(control, TBM_GETPOS, 0, 0);
        app->FrameNormalization() = 100 - static_cast<int>(value);
        SetFrameNormalized(app->FrameNormalization());
        return;
    }
    if (control != GetDlgItem(window, panel::kTimelineVScroll))
        return;

    const bool camera = app->CameraMode() != 0;
    auto* model = camera ? nullptr : app->SelectedModel();
    if (!camera && !model)
        return;
    auto& position = camera ? app->DisplayObjectListScrollPosition() : model->boneListPos;
    const int rows = camera ? app->DisplayObjectListMatchCount() : model->boneListRows;
    switch (LOWORD(scroll)) {
    case SB_LINEUP:
        --position;
        break;
    case SB_LINEDOWN:
        ++position;
        break;
    case SB_PAGEUP:
        position -= app->state.scrollNPage;
        break;
    case SB_PAGEDOWN:
        position += app->state.scrollNPage;
        break;
    case SB_THUMBTRACK:
        position += static_cast<int>(HIWORD(scroll)) - app->state.scrollNPos;
        break;
    }
    if (position < 0)
        position = 0;
    if (position > rows - 2)
        position = rows - 2;
    RebuildTimelineTrackPanel(app);
}

void HandleMouseWheel(short wheel) {
    auto* app = g_Block;
    if (app->MouseX() <= app->SidebarWidth()) {
        const auto bar = GetDlgItem(app->MainWindow(), panel::kTimelineVScroll);
        for (int line = 0; line < 3; ++line)
            HandleVScroll(bar, wheel > 0 ? SB_LINEUP : SB_LINEDOWN);
        return;
    }

    const int parentModel = app->CameraParentModel();
    const auto cameraMode = app->CameraMode();
    constexpr ViewportDragScalar step = 0.05f;
    if ((cameraMode & 1) != 0 && parentModel >= 0) {
        app->CameraPositionZ() = static_cast<float>(wheel * step + app->CameraPositionZ());
    } else if (IsEditingCameraFollowTarget(*app)) {
        SetCameraFollowHintHighlighted(app, true);
        app->state.cameraFollowWheelRefreshPending = 1;
        PostViewRefresh(app);
        return;
    } else {
        app->CameraDistance() = static_cast<float>(wheel * step + app->CameraDistance());
    }

    SelectTimelineTrack(GlobalTimelineTrack::Camera);
    PostViewRefresh(app);
}

} // namespace mikudancestudio
