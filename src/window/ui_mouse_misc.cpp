#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include "../app/pump_input.hpp"
#include "window_commands.hpp"

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "mikudancestudio/timeline_selection_grid.hpp"

namespace mikudancestudio {

void HandleLButtonDblClk(MMDApp* app) {
    if (app->FullscreenMode())
        return;
    app->CameraAttachmentTransformSuppressed() = 0;
    if (OnTimelineRuler(app->MouseX(), app->MouseY(), app->SidebarWidth()) &&
        !app->PlaybackActive()) {
        SeekTimelineAtX(app, app->MouseX());
    }
}

void HandleRButtonDblClk(MMDApp* app) {
    const HWND window = app->MainWindow();
    RECT client{};
    GetClientRect(window, &client);
    if (app->PlaybackActive())
        return;

    const bool bottomPanel =
        GetForegroundWindow() != app->FloatingWindow() && app->MouseY() > client.bottom - 158;
    if (app->CameraMode() || bottomPanel) {
        if (app->CameraMode() && bottomPanel)
            return;
        const int index = bottomPanel ? 0 : app->MainModelComboSelection();
        SendDlgItemMessageA(window, panel::kMainComboModel, CB_SETCURSEL, index, 0);
        ApplyModelComboSelection(app);
        return;
    }

    const bool select = app->EditMode() != ViewportEditMode::Bone;
    SetBoneSelectionMode(*app, select);

    const auto& view = app->ViewportRect();
    const ViewportDragScalar scale = app->Renderer()->viewScale;
    if (select) {
        const int left = static_cast<int>(view.right - scale * 127);
        const int top = static_cast<int>(view.bottom - scale * 80);
        if (app->MouseX() <= left || app->MouseX() >= view.right || app->MouseY() <= top ||
            app->MouseY() >= view.bottom)
            return;
        POINT point{40, 150};
        ClientToScreen(window, &point);
        SetCursorPos(point.x, point.y);
        app->state.separateWindowMouseSeen = 1;
        SetForegroundWindow(window);
    } else {
        POINT point{view.right - static_cast<int>(scale * 110),
                    view.bottom - static_cast<int>(scale * 65)};
        ClientToScreen(app->ViewportWindow(), &point);
        if (app->FloatingWindow())
            SetForegroundWindow(app->FloatingWindow());
        SetCursorPos(point.x, point.y);
        app->state.separateWindowMouseSeen = 1;
    }
}

} // namespace mikudancestudio
