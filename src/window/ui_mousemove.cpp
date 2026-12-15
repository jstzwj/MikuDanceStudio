#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "timeline_selection.hpp"

namespace mikudancestudio {

void HandleMouseMove(std::uint32_t lParam, int mouseY) {
    MMDApp* app = g_Block;
    const int x = LOWORD(lParam);

    if (app->state.ignoreMouseMovesOverViewControls != 0) {
        D3DRenderer* sub = app->Renderer();
        const int ratio = static_cast<int>(sub->viewScale * 200.0);
        if (x > app->ViewportRect().right - ratio)
            return;
        app->state.ignoreMouseMovesOverViewControls = 0;
    }
    if (app->state.ignoreMouseMovesBelowViewport != 0) {
        if (mouseY > app->ViewportRect().bottom)
            return;
        app->state.ignoreMouseMovesBelowViewport = 0;
    }
    if (app->state.ignoreMouseMovesOutsideViewportWidth != 0) {
        if (x > app->ViewportRect().right || x < app->ViewportRect().left)
            return;
        app->state.ignoreMouseMovesOutsideViewportWidth = 0;
    }

    if (app->MouseY() != mouseY || app->MouseX() != x) {
        app->MouseX() = x;
        app->MouseY() = mouseY;
        if (x > 60000)
            app->MouseX() = x - 0x10000;
        if (mouseY > 60000)
            app->MouseY() = mouseY - 0x10000;
        if (app->state.separateWindowMouseSeen != 0) {
            const int x0 = app->MouseX();
            const int y0 = app->MouseY();
            if (std::abs(app->PreviousMouseX() - x0) > 50 ||
                std::abs(app->PreviousMouseY() - y0) > 50)
                app->state.mouseJumped = 1;
            app->PreviousMouseX() = x0;
            app->PreviousMouseY() = y0;
            app->state.separateWindowMouseSeen = 0;
        }
        RECT rc{};
        GetClientRect(static_cast<HWND>(app->Hwnd()), &rc);
        if (!app->FloatingWindow() && app->MouseY() <= rc.bottom - 158 &&
            app->MouseX() >= app->SidebarWidth() && app->MouseX() <= app->SidebarWidth() + 6)
            SetCursor(LoadCursor(nullptr, IDC_SIZEWE));

        if (app->SidebarResizeDragging()) {
            app->SidebarWidth() = std::min<int>(rc.right - 5, std::max(250, app->MouseX()));
            app->SidebarRatio() = static_cast<float>(app->SidebarWidth()) / rc.right;
            RelayoutSidebarControls(app);
            PanelPaint(app);
            const int sidebar = app->SidebarWidth();
            HWND hwnd = static_cast<HWND>(app->Hwnd());
            rc.bottom -= 158;
            rc.left = sidebar - 19;
            InvalidateRect(hwnd, &rc, FALSE);
            rc.right = sidebar;
            rc.left = 0;
            rc.top = rc.bottom - 90;
            InvalidateRect(hwnd, &rc, FALSE);
            rc.left = 0;
            rc.top = 0;
            rc.right = sidebar;
            rc.bottom = 145;
            InvalidateRect(hwnd, &rc, FALSE);
        }
        if (app->ViewportToolHovered() == 1)
            SetCursor(LoadCursor(nullptr, IDC_HAND));

        UpdateTimelineDrag(*app);
    }

    if (app->DraggedInterpolationPoint() != InterpolationControlPoint::None)
        DragInterpolationControlPoint(app);
}

} // namespace mikudancestudio
