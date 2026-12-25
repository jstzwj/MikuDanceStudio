#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <d3d9.h>
#include <mmsystem.h>

#include <fcntl.h>
#include <io.h>
#include <share.h>

#include <cstdint>

#include "mikudancestudio/dshow_recorder.hpp"
#include "mikudancestudio/globals.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/panel_controls.hpp"

namespace mikudancestudio {

void DisablePlaybackMenus(HWND hwnd);
void RestorePlaybackMenus(MMDApp* app);

namespace {

const char kRecTitleJp[] = "\x98\x5E\x89\xE6\x92\x86\x81\x63";
const char kRecTitleEn[] = "Recording...";

const char kCaptionRecWndJp[] =
    "\x98\x5E\x89\xE6\x83\x45\x83\x42\x83\x93\x83\x68\x83\x45\x8D\xEC\x90\xAC";

const char kMsgSaveFailJp[] =
    "\x8F\x6F\x97\xCD\x83\x74\x83\x40\x83\x43\x83\x8B\x82\xF0\x8D\xEC\x90\xAC"
    "\x82\xC5\x82\xAB\x82\xDC\x82\xB9\x82\xF1\x81\x42\x0A\x91\xBC\x82\xCC\x83"
    "\x41\x83\x76\x83\x8A\x83\x50\x81\x5B\x83\x56\x83\x87\x83\x93\x93\x99\x82"
    "\xC5\x8A\x4A\x82\xA2\x82\xC4\x82\xA2\x82\xC8\x82\xA2\x82\xA9\x8A\x6D\x94"
    "\x46\x82\xB5\x82\xC4\x89\xBA\x82\xB3\x82\xA2\x81\x42";
const char kCaptionAviOutJp[] = "\x41\x56\x49\x8F\x6F\x97\xCD";

const char kMsgSaveFailEn[] =
    "Cannot make save file.\nPlease check whether other application open it.";
const char kCaptionAviOutEn[] = "AVI save failed";

const char kMsg3dVisionJp[] =
    "\x33\x44\x20\x56\x69\x73\x69\x6F\x6E\x8F\x6F\x97\xCD\x8E\x9E\x82\xCD\x81"
    "\x41\x89\x66\x96\xCA\x89\xF0\x91\xFC\x93\x78\x88\xC8\x8F\xE3\x82\xCC\x83"
    "\x54\x83\x43\x83\x59\x82\xCC\x41\x56\x49\x82\xCD\x8F\x6F\x97\xCD\x82\xC5"
    "\x82\xAB\x82\xDC\x82\xB9\x82\xF1";

bool ProbeWritable(const wchar_t* path) {
    int fd = -1;
    if (_wsopen_s(&fd, path, _O_BINARY | _O_CREAT | _O_TRUNC | _O_WRONLY, _SH_DENYNO, _S_IWRITE))
        return false;
    _close(fd);
    return true;
}

void GrowRenderTarget(MMDApp* app, std::int32_t w, std::int32_t h) {
    auto& s = *app;
    D3DRenderer* r = s.Renderer();
    if (r == nullptr)
        return;
    s.state.recRTW = r->screenWidth;
    s.state.recRTH = r->screenHeight;
    if (w > s.state.recRTW || h > s.state.recRTH) {
        r->presentParameters.BackBufferWidth = w;
        r->presentParameters.BackBufferHeight = h;
        r->screenWidth = w;
        r->screenHeight = h;
        PostDeviceReset(app);
    }
}

void BindRecordingRenderTarget(D3DRenderer* renderer) {
    if (!renderer || renderer->multisampleAvailable || !renderer->device)
        return;
    auto* device = renderer->device;
    if (!renderer->captureSurface) {
        const HRESULT hr = device->CreateRenderTarget(
            renderer->screenWidth, renderer->screenHeight, renderer->backbufferFormat,
            D3DMULTISAMPLE_NONE, 0, TRUE, &renderer->captureSurface, nullptr);
        if (hr != D3D_OK) {
            renderer->multisampleAvailable = 1;
            return;
        }
    }
    device->SetRenderTarget(0, renderer->captureSurface);
}

void RestoreRecordingViewport(MMDApp& app) {
    auto* renderer = app.Renderer();
    if (renderer && renderer->device) {
        if (!renderer->backbufferSurface)
            renderer->device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO,
                                            &renderer->backbufferSurface);
        if (!renderer->multisampleAvailable && renderer->backbufferSurface)
            renderer->device->SetRenderTarget(0, renderer->backbufferSurface);
    }

    if (app.AviStereoOutput()) {
        app.FullscreenMode() = 0;
        ApplyFullscreenWindowState(&app);
        PostDeviceReset(&app);
        app.AviStereoOutput() = 0;
    } else {
        const auto width = app.state.recRTW;
        const auto height = app.state.recRTH;
        if (renderer && (renderer->screenWidth > width || renderer->screenHeight > height)) {
            renderer->screenWidth = width;
            renderer->screenHeight = height;
            renderer->presentParameters.BackBufferWidth = width;
            renderer->presentParameters.BackBufferHeight = height;
            PostDeviceReset(&app);
        }
        if (app.RecordingWindow())
            DestroyWindow(app.RecordingWindow());
    }
    app.RecordingWindow() = nullptr;
}

bool StartRecordGraph(MMDApp& app, int width, int height) {
    BITMAPINFOHEADER format{};
    format.biSize = sizeof format;
    format.biWidth = width;
    format.biHeight = height;
    format.biPlanes = 1;
    format.biBitCount = 32;
    format.biSizeImage = static_cast<DWORD>(width) * height * 4;

    const auto first = static_cast<std::uint32_t>(app.AviRecordStartFrame());
    const auto frames = static_cast<std::uint32_t>(app.AviRecordEndFrame()) - first + 1;
    // The audio interval follows the inclusive 30 Hz timeline, even at a different output FPS.
#if defined(_M_X64)
    const float seconds = static_cast<float>(frames) / g_FrameScale;
#else
    const float seconds = static_cast<float>(static_cast<double>(frames) / g_FrameScale);
#endif
    const auto* wave = app.AviIncludeWave() && !first ? app.WavePath() : nullptr;
    if (app.Recorder() && BuildRecordingGraph(app.Recorder(), app.MainWindow(), app.EnglishUI(),
                                             app.AviOutputPath(), format, app.AviRecordFps(),
                                             wave, seconds))
        return true;

    RestoreRecordingViewport(app);
    RefreshMainWindowViewport(&app);
    return false;
}

void PrepareAviPlayback(MMDApp& app) {
    app.state.recordSavedFrame = app.CurrentFrame();
    if (app.CurrentFrame() != app.AviRecordStartFrame()) {
        app.CurrentFrame() = app.AviRecordStartFrame();
        RefreshAfterFrameApply(&app);
        PostViewRefresh(&app);
    }
    app.state.recordPlaybackStartPending = 1;
    timeBeginPeriod(1);
}

} // namespace

void FinishAviRecord(MMDApp* app) {
    // The graph drains Windows messages, including further close requests.
    if (!app->state.recordPlaybackStartPending && !app->FrameStepPlayback())
        return;
    timeEndPeriod(1);
    if (app->state.recordPlaybackStartPending) {
        app->state.recordPlaybackStartPending = 0;
        app->CurrentFrame() = app->state.recordSavedFrame;
    } else {
        app->FrameStepPlayback() = 0;
        app->PlaybackActive() = 0;
        StopPlayback(app);
    }
    if (auto* complete = app->RecordingCompletionFlag())
        *complete = 1;
    if (auto* recorder = app->Recorder())
        TeardownDShowGraph(recorder);

    RestoreRecordingViewport(*app);
    EnableWindow(GetDlgItem(app->MainWindow(), panel::kPlayButton), TRUE);
    RefreshMainWindowViewport(app);
    RefreshAfterFrameApply(app);
    PostViewRefresh(app);
    for (auto** slot : {&app->CaptureRenderTarget(), &app->CaptureSystemSurface()}) {
        if (*slot) {
            (*slot)->Release();
            *slot = nullptr;
        }
    }
    app->ReleaseCaptureReadbackPixels();
    ShowWindow(app->MainWindow(), SW_SHOW);
    if (app->FloatingWindow())
        ShowWindow(app->FloatingWindow(), SW_SHOW);
}

void StartAviRecordWindow(MMDApp* app) {
    auto& s = *app;
    if (!ValidRecordingRate(s.AviRecordFps())) {
        TeardownDShowGraph(s.Recorder());
        return;
    }
    if (!ProbeWritable(s.AviOutputPath())) {
        TeardownDShowGraph(s.Recorder());
        const HWND main = static_cast<HWND>(s.state.hwnd);
        MessageBoxA(main, s.EnglishUI() != 0 ? kMsgSaveFailEn : kMsgSaveFailJp,
                    s.EnglishUI() != 0 ? kCaptionAviOutEn : kCaptionAviOutJp,
                    0);
        return;
    }

    GrowRenderTarget(app, s.RenderWidth(), s.RenderHeight());

    RECT rc{0, 0, s.RenderWidth(), s.RenderHeight()};
    AdjustWindowRect(&rc, WS_POPUP | WS_CAPTION, FALSE);
    const char* title = s.EnglishUI() ? kRecTitleEn : kRecTitleJp;
    HINSTANCE hInst = static_cast<HINSTANCE>(s.HInstance());
    HWND recWnd = CreateWindowExA(
        0, "RecWindow", title, WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, 100, 100,
        rc.right - rc.left, rc.bottom - rc.top, nullptr, nullptr, hInst, nullptr);
    s.RecordingWindow() = recWnd;
    if (recWnd == nullptr) {
        TeardownDShowGraph(s.Recorder());
        RestoreRecordingViewport(s);
        const HWND main = s.MainWindow();
        MessageBoxA(main, "CreateWindow failed",
                    s.EnglishUI() != 0 ? "create main window" : kCaptionRecWndJp,
                    0);
        return;
    }
    ShowWindow(recWnd, SW_SHOW);
    UpdateWindow(recWnd);

    BindRecordingRenderTarget(s.Renderer());
    RefreshMainWindowViewport(app);
    InvalidateRect(s.MainWindow(), &s.ViewportRect(), FALSE);

    if (!StartRecordGraph(s, s.RenderWidth(), s.RenderHeight()))
        return;
    if (s.state.pictureBackgroundEnabled)
        PicBgOverlayRefresh(app);
    HWND main = s.MainWindow();
    EnableWindow(GetDlgItem(main, panel::kPlayButton), FALSE);
    ShowWindow(main, SW_HIDE);
    if (s.FloatingWindow())
        ShowWindow(s.FloatingWindow(), SW_HIDE);
    PrepareAviPlayback(s);
}

void StartAviRecordFullscreen(MMDApp* app) {
    auto& s = *app;
    if (!ValidRecordingRate(s.AviRecordFps())) {
        TeardownDShowGraph(s.Recorder());
        return;
    }
    const std::int32_t screenW = GetSystemMetrics(SM_CXSCREEN);
    const std::int32_t screenH = GetSystemMetrics(SM_CYSCREEN);
    const std::int32_t w = s.RenderWidth();
    const std::int32_t h = s.RenderHeight();
    const HWND main = static_cast<HWND>(s.state.hwnd);
    if (h > screenH || w > screenW) {
        TeardownDShowGraph(s.Recorder());
        MessageBoxA(main,
                    s.EnglishUI() != 0 ? "output size must less than screen "
                                         "resolution in 3D Vision."
                                       : kMsg3dVisionJp,
                    s.EnglishUI() != 0 ? "over size" : "3D Vision",
                    0);
        return;
    }

    s.FullscreenMode() = 1;
    ApplyFullscreenWindowState(app);
    PostDeviceReset(app);
    s.RecordingWindow() = main;

    BindRecordingRenderTarget(s.Renderer());
    RefreshMainWindowViewport(app);

    const auto scaledW = w * s.AviStereoWidthMultiplier();
    if (!StartRecordGraph(s, scaledW, h))
        return;

    ProbeWritable(s.AviOutputPath());
    if (s.state.pictureBackgroundEnabled)
        PicBgOverlayRefresh(app);
    PrepareAviPlayback(s);
}

// VA 0x004629D0 - fullscreen enter/restore window manager (app method).
// Enter (app+0xA0274 != 0): remembers the window placement/menu, strips the
// frame, sizes the window and back buffer to the screen, hides the control
// band and stores the client rectangle as the viewport. Restore: reapplies
// the saved style, placement and menu, shows the control band and restores
// the RT dimensions.
void ApplyFullscreenWindowState(MMDApp* app) {
    auto& s = *app;
    const HWND main = static_cast<HWND>(s.state.hwnd);
    if (main == nullptr)
        return;

    if (s.FullscreenMode() != 0) {
        // Enter fullscreen (0x4629F0..0x462AD8).
        if (s.FloatingWindow() == nullptr) {
            s.SeparateWindowSidebarWidth() = s.SidebarWidth();
        } else {
            SaveFlagSubsystem(app); // 0x461FA0
            s.state.fullscreenFlagsSaved = 1;
        }
        GetWindowPlacement(main, &s.SavedPlacement());
        s.state.savedMenu = GetMenu(main);
        SetWindowLongA(main, GWL_STYLE, WS_POPUP | WS_VISIBLE); // 0x462A44
        const int screenWidth = GetSystemMetrics(SM_CXSCREEN);
        const int screenHeight = GetSystemMetrics(SM_CYSCREEN);
        SetWindowPos(main, HWND_NOTOPMOST, 0, 0, screenWidth, screenHeight, SWP_SHOWWINDOW);
        SetMenu(main, nullptr);
        for (int id = panel::kUndoButton; id <= panel::kCameraRefBoneCheckbox; ++id) { // 0x462A9F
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

    // Restore (0x462AF5..0x462BDF).
    if (s.state.fullscreenFlagsSaved != 0) {
        s.state.fullscreenFlagsSaved = 0;
        InitFlagSubsystem(app); // 0x461E00
    }
    s.SidebarWidth() = s.SeparateWindowSidebarWidth();
    SetWindowLongA(main, GWL_STYLE,
                   WS_VISIBLE | WS_CLIPCHILDREN | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME |
                       WS_MINIMIZEBOX | WS_MAXIMIZEBOX); // 0x462B44
    SetWindowPlacement(main, &s.SavedPlacement());
    SetWindowPos(main, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_SHOWWINDOW);
    SetMenu(main, s.state.savedMenu);
    for (int id = panel::kUndoButton; id <= panel::kCameraRefBoneCheckbox; ++id) { // 0x462BA2
        ShowWindow(GetDlgItem(main, id), SW_SHOW);
    }
    PostModelReload2(app); // 0x40D940
    if (s.PlaybackActive() == 0) {
        RestorePlaybackMenus(app); // 0x4298E0
    } else {
        DisablePlaybackMenus(main); // 0x429790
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

} // namespace mikudancestudio
