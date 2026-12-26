#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikudancestudio/menu_commands.h"
#include <Windows.h>
#include <stdio.h>
#include <cstdlib>

#include "file_dialog.hpp"
#include "window_timers.hpp"

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/panel_controls.hpp"

namespace mikudancestudio {
namespace {

void SaveWindowSettings(MMDApp& app, HWND hwnd) {
    WINDOWPLACEMENT placement{};
    placement.length = sizeof(placement);
    GetWindowPlacement(hwnd, &placement);
    SetCurrentDirectoryW(app.ExeDir());
    FILE* f = nullptr;
    if (fopen_s(&f, "Data\\mmconfig.ini", "wt") != 0)
        return;

    const RECT& rect = placement.rcNormalPosition;
    fprintf(f, "%ld\n%ld\n%ld\n%ld\n", rect.left, rect.top, rect.right - rect.left,
            rect.bottom - rect.top);
    fprintf(f, "%d\n", placement.showCmd == SW_SHOWMAXIMIZED);
    fprintf(f, "%d\n%d\n", app.RenderWidth(), app.RenderHeight());
    const bool separate = app.FloatingWindow() != nullptr;
    fprintf(f, "%d\n", separate ? app.SeparateWindowSidebarWidth() : app.SidebarWidth());
    fprintf(f, "%d\n%d\n", app.EnglishUI() != 0, separate);
    if (separate)
        CloseSeparateWindow(&app);

    fprintf(f, "%d\n", app.SeparateWindowMaximized());
    fprintf(f, "%d\n%d\n", app.SeparateWindowX(), app.SeparateWindowY());
    fprintf(f, "%d\n%d\n", app.SeparateWindowWidth(), app.SeparateWindowHeight());
    fprintf(f, "%d\n", IsDlgButtonChecked(hwnd, panel::kAutoInterpolationCheckbox) == BST_CHECKED);
    fprintf(f, "1\n");
    fwprintf(f, L"%s\n", app.DirModel());
    fwprintf(f, L"%s\n", app.DirAccs());
    fwprintf(f, L"%s\n", app.DirWave());
    fwprintf(f, L"%s\n", app.DirPose());
    fwprintf(f, L"%s\n", app.DirMotion());
    fwprintf(f, L"%s\n", app.DirUser());
    fprintf(f, "1\n%d\n%d\n", app.FrameVolumeControlEnabled() != 0, app.FrameNormalization());
    fprintf(f, "1\n%f\n", app.SidebarRatio());
    fprintf(f, "1\n");
    fwprintf(f, L"%s\n", app.DirBg());
    const HMENU menu = GetMenu(hwnd);
    for (int command : {MDS_CMD_TOGGLE_ALWAYS_ON_TOP, MDS_CMD_TOGGLE_PREVIOUS_FOLDER})
        fprintf(f, "1\n%d\n", (GetMenuState(menu, command, MF_BYCOMMAND) & MF_CHECKED) != 0);
    fclose(f);
}

void HandleWindowTimer(MMDApp& app, HWND window, UINT_PTR id) {
    switch (id) {
    case timer::kAudioSeek:
        KillTimer(window, id);
        CloseDataFile(app.Audio());
        app.AudioSeekReady() = 1;
        break;
    case timer::kMotionCapture:
        KillTimer(window, id);
        ++app.AutoRepeatCount();
        if (app.AutoRepeatCount() > 0 && app.AutoRepeatCount() < 4)
            SetTimer(window, id, timer::kMotionCaptureIntervalMs, nullptr);
        break;
    }
}

} // namespace

LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* app = g_Block;
    app->MessageSeen() = 1;
    switch (msg) {
    case WM_CREATE: {
        if (CreateUIControls(app, hwnd))
            return 0;
        auto* create = reinterpret_cast<CREATESTRUCTA*>(lParam);
        if (create && create->lpCreateParams)
            *static_cast<WindowStartup*>(create->lpCreateParams) = WindowStartup::ControlsFailed;
        return -1;
    }
    case WM_CLOSE:
        if (!files::ConfirmClose(*app))
            return 0;
        break;
    case WM_DESTROY:
        if (!app->MainWindow())
            return 0;
        SaveWindowSettings(*app, hwnd);
        PostQuitMessage(0);
        return 0;
    case WM_SIZE:
        app->WindowLayoutReady() = 0;
        HandleWindowSize(app);
        app->WindowLayoutReady() = 1;
        return 0;
    case WM_ERASEBKGND:
        return 0;
    case WM_PAINT:
        HandleWindowPaint(app);
        return 0;
    case WM_PRINTCLIENT:
        PaintTimelinePanelBackground(reinterpret_cast<HDC>(wParam));
        PaintViewportStatus(reinterpret_cast<HDC>(wParam));
        return 0;
    case WM_CTLCOLORSTATIC:
        return reinterpret_cast<LRESULT>(ControlBackgroundBrush(reinterpret_cast<HWND>(lParam)));
    case WM_COMMAND:
        CommandDispatch(reinterpret_cast<HWND>(lParam), wParam);
        return 0;
    case WM_NOTIFY:
        return HandleNotify(hwnd, msg, wParam, lParam);
    case WM_TIMER:
        HandleWindowTimer(*app, hwnd, wParam);
        return 0;
    case WM_DROPFILES:
        HandleDropFiles(reinterpret_cast<HDROP>(wParam));
        return 0;
    case WM_HSCROLL:
        HandleHScroll(reinterpret_cast<HWND>(lParam), wParam);
        return 0;
    case WM_VSCROLL:
        HandleVScroll(reinterpret_cast<HWND>(lParam), wParam);
        return 0;
    case WM_MOUSEMOVE:
        HandleMouseMove(LOWORD(lParam), HIWORD(lParam));
        return 0;
    case WM_MOUSEWHEEL:
        HandleMouseWheel(GET_WHEEL_DELTA_WPARAM(wParam));
        return 0;
    case WM_LBUTTONDOWN:
        SetCapture(app->MainWindow());
        HandleLButtonDown(app);
        return 0;
    case WM_LBUTTONUP:
        ReleaseCapture();
        HandleLButtonUp(app);
        return 0;
    case WM_LBUTTONDBLCLK:
        HandleLButtonDblClk(app);
        return 0;
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
        SetCapture(app->MainWindow());
        return 0;
    case WM_RBUTTONUP:
    case WM_MBUTTONUP:
        ReleaseCapture();
        return 0;
    case WM_RBUTTONDBLCLK:
        HandleRButtonDblClk(app);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

} // namespace mikudancestudio
