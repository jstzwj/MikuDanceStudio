#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikudancestudio/panel_controls.hpp"
#include "mikudancestudio/menu_commands.h"
#include <Windows.h>

#include <cstdint>
#include <cstdlib>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "../app/pump_input.hpp"

namespace mikudancestudio {

void LayoutViewportPanels(MMDApp* app);
void DisablePlaybackMenus(HWND hwnd);
void RestorePlaybackMenus(MMDApp* app);

int FilterSeparateWindowMouseMove(MMDApp* app, unsigned short x, unsigned short y) {
    auto& s = *app;
    if (s.state.ignoreMouseMovesOverViewControls != 0) {
        const int edgeBand = static_cast<int>(s.Renderer()->viewScale * 200.0f);
        if (x > s.ViewportRect().right - edgeBand)
            return edgeBand;
        s.state.ignoreMouseMovesOverViewControls = 0;
    }
    int result = y;
    if (s.state.ignoreMouseMovesBelowViewport != 0) {
        if (y > s.ViewportRect().bottom)
            return result;
        s.state.ignoreMouseMovesBelowViewport = 0;
    }
    if (s.MouseX() != x || s.MouseY() != y) {
        const bool first = s.state.separateWindowMouseSeen == 0;
        s.MouseX() = x;
        s.MouseY() = y;
        if (!first) {
            const int dy = std::abs(s.PreviousMouseY() - static_cast<int>(y));
            const int dx = std::abs(s.PreviousMouseX() - static_cast<int>(x));
            if (dx > 50 || dy > 50)
                s.state.mouseJumped = 1;
            s.PreviousMouseX() = x;
            s.PreviousMouseY() = y;
            s.state.separateWindowMouseSeen = 0;
        }
        if (s.ViewportToolHovered() == 1) {
            SetCursor(LoadCursorA(nullptr, IDC_HAND));
            result = 1;
        }
    }
    return result;
}

LRESULT CALLBACK MicWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    MMDApp* app = g_Block;
    switch (msg) {
    case WM_MOUSEMOVE:
        app->MessageSeen() = 1;
        FilterSeparateWindowMouseMove(app, LOWORD(lParam), HIWORD(lParam));
        return 0;
    case WM_CLOSE:
        CloseSeparateWindow(app);
        return 0;
    case WM_COMMAND:
        DispatchSeparateWindowCommand(app, LOWORD(wParam));
        return 0;
    case WM_PAINT: {
        RECT rc;
        GetClientRect(hwnd, &rc);
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        const RECT& viewport = app->ViewportRect();
        BitBlt(hdc, 0, 0, rc.right, viewport.top, 0, 0, 0, BLACKNESS);
        BitBlt(hdc, 0, 0, viewport.left, rc.bottom, 0, 0, 0, BLACKNESS);
        BitBlt(hdc, viewport.right, 0, rc.right, rc.bottom, 0, 0, 0, BLACKNESS);
        BitBlt(hdc, 0, viewport.bottom, rc.right, rc.bottom, 0, 0, 0, BLACKNESS);
        PaintViewportStatus(hdc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MOVE:
        RefreshSeparateWindowViewport(app);
        return 0;
    case WM_SIZE:
        app->MessageSeen() = 1;
        RefreshSeparateWindowViewport(app);
        LayoutViewportPanels(app);
        return 0;
    case WM_RBUTTONDBLCLK:
        HandleMouseActivate(app);
        return 0;
    case WM_LBUTTONDOWN:
        SetCapture(app->FloatingWindow());
        return 0;
    case WM_LBUTTONUP:
        ReleaseCapture();
        return 0;
    case WM_MOUSEWHEEL: {
        constexpr ViewportDragScalar distancePerUnit = 0.05f;
        const short delta = GET_WHEEL_DELTA_WPARAM(wParam);
        app->CameraDistance() = static_cast<float>(delta * distancePerUnit + app->CameraDistance());
        PostViewRefresh(app);
        return 0;
    }
    case WM_PRINTCLIENT:
        PaintViewportStatus(reinterpret_cast<HDC>(wParam));
        return 0;
    default:
        return DefWindowProcA(hwnd, msg, wParam, lParam);
    }
}

namespace {

void MoveViewportControls(HWND from, HWND to) {
    for (int id = panel::kModelEditToggle; id <= panel::kCoordAxisCheckbox; ++id)
        if (HWND control = GetDlgItem(from, id))
            SetParent(control, to);
}

} // namespace

void OpenSeparateWindow(MMDApp* app) {
    auto& s = *app;
    if (s.FloatingWindow())
        return;
    HWND main = s.MainWindow();
    HWND mic = CreateWindowExA(WS_EX_TOPMOST, "MicWindow", "MMD", WS_POPUP | WS_OVERLAPPEDWINDOW,
                               s.SeparateWindowX(), s.SeparateWindowY(), s.SeparateWindowWidth(),
                               s.SeparateWindowHeight(), nullptr, nullptr,
                               static_cast<HINSTANCE>(s.HInstance()), nullptr);
    if (!mic) {
        MessageBoxA(main, "CreateWindow failed",
                    s.EnglishUI() ? "create separate window" : "\x95\xca\x91\x8b\x8d\xec\x90\xac",
                    MB_OK);
        return;
    }
    s.FloatingWindow() = mic;
    ShowWindow(mic, s.SeparateWindowMaximized() ? SW_MAXIMIZE : SW_SHOW);
    UpdateWindow(mic);
    const auto menu = s.state.savedMenu ? s.state.savedMenu : GetMenu(main);
    CheckMenuItem(menu, MDS_CMD_TOGGLE_SEPARATE_WINDOW, MF_CHECKED);
    s.SeparateWindowSidebarWidth() = s.SidebarWidth();
    RECT rc{};
    GetClientRect(main, &rc);
    s.SidebarWidth() = rc.right - 3;
    if (!(GetMenuState(menu, MDS_CMD_TOGGLE_ALWAYS_ON_TOP, MF_BYCOMMAND) & MF_CHECKED))
        SetWindowPos(mic, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_SHOWWINDOW);
    MoveViewportControls(main, mic);
    RelayoutSidebarControls(app);
    PanelPaint(app);
    InvalidateRect(main, nullptr, FALSE);
    InvalidateRect(mic, nullptr, FALSE);
}

void CloseSeparateWindow(MMDApp* app) {
    auto& s = *app;
    HWND mic = s.FloatingWindow();
    if (!mic)
        return;
    HWND main = s.MainWindow();
    MoveViewportControls(mic, main);
    WINDOWPLACEMENT placement{sizeof(WINDOWPLACEMENT)};
    if (GetWindowPlacement(mic, &placement)) {
        const auto& rect = placement.rcNormalPosition;
        s.SeparateWindowX() = rect.left;
        s.SeparateWindowY() = rect.top;
        s.SeparateWindowWidth() = rect.right - rect.left;
        s.SeparateWindowHeight() = rect.bottom - rect.top;
        s.SeparateWindowMaximized() = placement.showCmd == SW_SHOWMAXIMIZED;
    }
    DestroyWindow(mic);
    s.FloatingWindow() = nullptr;
    CheckMenuItem(GetMenu(main), MDS_CMD_TOGGLE_SEPARATE_WINDOW, MF_UNCHECKED);
    s.SidebarWidth() = s.SeparateWindowSidebarWidth();
    PanelPaint(app);
    InvalidateRect(main, nullptr, FALSE);
    RelayoutSidebarControls(app);
}

void ApplyFullscreenWindowState(MMDApp* app) {
    auto& s = *app;
    const HWND main = s.MainWindow();
    if (main == nullptr)
        return;

    if (s.FullscreenMode() != 0) {
        if (s.FloatingWindow() == nullptr) {
            s.SeparateWindowSidebarWidth() = s.SidebarWidth();
        } else {
            CloseSeparateWindow(app);
            s.state.fullscreenFlagsSaved = 1;
        }
        s.SavedPlacement().length = sizeof(WINDOWPLACEMENT);
        GetWindowPlacement(main, &s.SavedPlacement());
        s.state.savedMenu = GetMenu(main);
        SetWindowLongA(main, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        const int screenWidth = GetSystemMetrics(SM_CXSCREEN);
        const int screenHeight = GetSystemMetrics(SM_CYSCREEN);
        SetWindowPos(main, HWND_NOTOPMOST, 0, 0, screenWidth, screenHeight, SWP_SHOWWINDOW);
        SetMenu(main, nullptr);
        for (int id = panel::kUndoButton; id <= panel::kCameraRefBoneCheckbox; ++id) {
            ShowWindow(GetDlgItem(main, id), SW_HIDE);
        }
        ValidateRect(main, nullptr);
        GetClientRect(main, &s.ViewportRect());
        if (D3DRenderer* r = s.Renderer()) {
            r->presentParameters.BackBufferWidth = screenWidth;
            r->presentParameters.BackBufferHeight = screenHeight;
            r->presentParameters.Windowed = 0;
        }
        s.state.recordFullscreenActive = 1;
        return;
    }

    if (s.state.fullscreenFlagsSaved != 0) {
        s.state.fullscreenFlagsSaved = 0;
        OpenSeparateWindow(app);
    }
    s.SidebarWidth() = s.SeparateWindowSidebarWidth();
    SetWindowLongA(main, GWL_STYLE, WS_VISIBLE | WS_CLIPCHILDREN | WS_OVERLAPPEDWINDOW);
    SetWindowPlacement(main, &s.SavedPlacement());
    SetWindowPos(main, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_SHOWWINDOW);
    SetMenu(main, s.state.savedMenu);
    s.state.savedMenu = nullptr;
    for (int id = panel::kUndoButton; id <= panel::kCameraRefBoneCheckbox; ++id) {
        ShowWindow(GetDlgItem(main, id), SW_SHOW);
    }
    PostModelReload2(app);
    if (s.PlaybackActive() == 0) {
        RestorePlaybackMenus(app);
    } else {
        DisablePlaybackMenus(main);
    }
    InvalidateRect(main, nullptr, FALSE);
    if (D3DRenderer* r = s.Renderer()) {
        r->presentParameters.BackBufferWidth = r->screenWidth;
        r->presentParameters.BackBufferHeight = r->screenHeight;
        r->presentParameters.Windowed = 1;
        r->presentParameters.FullScreen_RefreshRateInHz = 0;
    }
    s.state.stereoActivated = 0;
    s.state.recordFullscreenActive = 0;
}

bool SetFullscreenMode(MMDApp& app, bool enabled) {
    if (app.ResetState() == DeviceResetState::Resetting)
        return false;
    if (enabled == (app.FullscreenMode() != 0))
        return app.ResetState() == DeviceResetState::Ready;

    app.FullscreenMode() = enabled;
    ApplyFullscreenWindowState(&app);
    if (PostDeviceReset(&app))
        return true;

    // Keep the editor accessible if the driver refused the requested display mode.
    if (enabled) {
        app.FullscreenMode() = 0;
        ApplyFullscreenWindowState(&app);
        PostDeviceReset(&app);
    }
    return false;
}

} // namespace mikudancestudio
