#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikudancestudio/menu_commands.h"
#include <Windows.h>
#include <commctrl.h>
#include <d3d9.h>
#include <mmsystem.h>
#include <vfw.h>
#include <dsound.h>
#include <shellapi.h> // DragAcceptFiles
#include <objbase.h>  // CoInitialize (0x408EF0 DirectShowInit)

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <new>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/screen_vertex.hpp"
#include "mikudancestudio/timeline_selection_grid.hpp"
#include "mikudancestudio/scene_ownership.hpp"
#include "mikudancestudio/image_resources.hpp"
#include <cstdio>
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "model_selectors.hpp"
#include "interpolation_panel.hpp"
#include "menu_state.hpp"
#include "panel_input.hpp"
#include "ui_controls.hpp"

namespace mikudancestudio {

HWND ui::ControlSpec::Create(HWND parent, HINSTANCE instance, int sidebarWidth) const {
    const auto menu = reinterpret_cast<HMENU>(static_cast<INT_PTR>(id));
    const int left = x.Resolve(sidebarWidth);
    if (wideButtonText)
        return CreateWindowExW(extendedStyle, L"BUTTON", wideButtonText, style, left, y, width,
                               height, parent, menu, instance, nullptr);
    return CreateWindowExA(extendedStyle, ansiClass, ansiText, style, left, y, width, height,
                           parent, menu, instance, nullptr);
}

// Porting-era trace under MIKUDANCESTUDIO_PMM_TRACE_DIR (CMake option
// MIKUDANCESTUDIO_DIAG, default OFF); the OFF stub keeps the call site
// valid and inlines away to nothing.
#ifdef MIKUDANCESTUDIO_DIAG
static void TraceInitialAccessoryTrack(const MMDApp& app) {
    const char* directory = std::getenv("MIKUDANCESTUDIO_PMM_TRACE_DIR");
    if (directory == nullptr || directory[0] == '\0')
        return;
    char path[MAX_PATH];
    sprintf_s(path, "%s\\pmm_model_load.log", directory);
    FILE* stream = nullptr;
    if (fopen_s(&stream, path, "ab") != 0 || stream == nullptr)
        return;
    fprintf(stream, "stage=ui-initial-accessory-track-174 image=%p track=%p\r\n",
            GetModuleHandleW(nullptr), app.AccessoryKeyTracks()[174]);
    fclose(stream);
}
#else
static inline void TraceInitialAccessoryTrack(const MMDApp&) {
}
#endif

static bool InitTimelineAudio(MMDApp* app, HWND hwnd, HDC timeline, bool english) {
    WaveAudioContext* audio = app->Audio();
    audio->englishUI = english ? 1 : 0;
    audio->mainWindow = hwnd;

#ifdef MIKUDANCESTUDIO_DIAG
    // Debug escape hatch: MSVC ASAN's CreateThread wrapper crashes the
    // DSOUND worker thread that DirectSoundCreate spawns (null read inside
    // GetDeviceID), so sanitizer builds can run without timeline audio.
    if (std::getenv("MIKUDANCESTUDIO_SKIP_DSOUND") != nullptr)
        return false;
#endif

    IDirectSound*& directSound = audio->directSound;
    if (FAILED(DirectSoundCreate(nullptr, &directSound, nullptr))) {
        static const char kJpCannotMakeDirectSound[] =
            "DirectSound\x82\xAA\x90\xB6\x90\xAC\x82\xC5\x82\xAB\x82\xDC"
            "\x82\xB9\x82\xF1\nDirectSound\x82\xCC\x8E\x67\x97\x70\x82\xAA"
            "\x95\x73\x89\xC2\x94\x5C\x82\xC5\x82\xB7";
        MessageBoxA(hwnd, english ? "Cannot make DirectSound!!" : kJpCannotMakeDirectSound, "",
                    MB_OK);
        return false;
    }
    if (FAILED(directSound->SetCooperativeLevel(hwnd, DSSCL_PRIORITY))) {
        static const char kJpFailedCooperateDirectSound[] =
            "DirectSound\x82\xCC\x8B\xA2\x92\xB2\x82\xC9\x8E\xB8\x94\x73\x82\xB5\x82\xDC\x82\xB5\x82\xBD";
        MessageBoxA(hwnd,
                    english ? "Failed cooperate DirectSound!!" : kJpFailedCooperateDirectSound, "",
                    MB_OK);
        return false;
    }

    WAVEFORMATEX format{};
    format.wFormatTag = WAVE_FORMAT_PCM;
    format.nChannels = 2;
    format.nSamplesPerSec = 44100;
    format.nAvgBytesPerSec = 176400;
    format.nBlockAlign = 4;
    format.wBitsPerSample = 16;

    DSBUFFERDESC desc{};
    desc.dwSize = sizeof(desc);
    desc.dwFlags = DSBCAPS_CTRLFREQUENCY | DSBCAPS_CTRLPAN | DSBCAPS_CTRLVOLUME |
                   DSBCAPS_CTRLPOSITIONNOTIFY | DSBCAPS_GLOBALFOCUS;
    desc.dwBufferBytes = format.nAvgBytesPerSec * 2;
    desc.lpwfxFormat = &format;
    audio->bufferBytes = static_cast<std::int32_t>(desc.dwBufferBytes);

    IDirectSoundBuffer*& buffer = audio->streamingBuffer;
    if (FAILED(directSound->CreateSoundBuffer(&desc, &buffer, nullptr)))
        buffer = nullptr;
    if (buffer != nullptr) {
        buffer->SetCurrentPosition(0);
        buffer->Play(0, 0, DSBPLAY_LOOPING);
        Sleep(1);
        buffer->Stop();
        buffer->Release();
        buffer = nullptr;
    }

    audio->timelineDC = timeline;
    return true;
}

static constexpr int kRulerHeight = 50;

void ClearTimelineAndCurveDCs(MMDApp* app) {
    HDC timeline = app->TimelineDC();
    HDC curve = app->CurveDC();
    const int backbufferWidth = app->Renderer()->screenWidth;

    HPEN whitePen = CreatePen(PS_SOLID, 1, 0xFFFFFF);
    HBRUSH whiteBrush = CreateSolidBrush(0xFFFFFF);
    HGDIOBJ oldPen = SelectObject(timeline, whitePen);
    HGDIOBJ oldBrush = SelectObject(timeline, whiteBrush);
    SelectObject(curve, whitePen);
    SelectObject(curve, whiteBrush);
    Rectangle(timeline, 0, 0, backbufferWidth, kRulerHeight - 1);
    Rectangle(curve, 0, 0, kCurvePanelSize - 1, kCurvePanelSize - 1);
    SelectObject(timeline, oldPen);
    SelectObject(curve, oldPen);
    DeleteObject(whitePen);
    SelectObject(timeline, oldBrush);
    SelectObject(curve, oldBrush);
    DeleteObject(whiteBrush);

    HPEN blackPen = CreatePen(PS_SOLID, 1, 0);
    SelectObject(timeline, blackPen);
    MoveToEx(timeline, 0, kRulerHeight / 2, nullptr);
    LineTo(timeline, backbufferWidth, kRulerHeight / 2);
    SelectObject(timeline, oldPen);
    DeleteObject(blackPen);
}

static bool CreateOverlayResources(MMDApp& app, HWND hwnd) {
    auto& renderer = *app.Renderer();
    const auto createBuffer = [&](IDirect3DVertexBuffer9*& buffer, UINT bytes, DWORD format) {
        return renderer.device->CreateVertexBuffer(bytes, D3DUSAGE_WRITEONLY, format,
                                                    D3DPOOL_MANAGED, &buffer, nullptr);
    };
    if (FAILED(createBuffer(app.OverlayVertices(),
                            kTextOverlayVertexCapacity * sizeof(TexturedScreenVertex),
                            kTexturedScreenVertexFvf)))
        return false;

    createBuffer(app.LeftViewportVertices(), kBackgroundQuadBytes, kTexturedScreenVertexFvf);
    createBuffer(app.RightViewportVertices(), kBackgroundQuadBytes, kTexturedScreenVertexFvf);
    app.AviDrawDib() = DrawDibOpen();
    createBuffer(app.AviOverlayVertices(), kBackgroundQuadBytes, kTexturedScreenVertexFvf);
    createBuffer(app.PictureOverlayVertices(), kBackgroundQuadBytes, kTexturedScreenVertexFvf);
    createBuffer(app.SpriteOverlayVertices(),
                 kSpriteOverlayVertexCapacity * sizeof(TexturedScreenVertex),
                 kTexturedScreenVertexFvf);
    createBuffer(renderer.lineVertexBuffer, kLineOverlayVertexCapacity * sizeof(ColoredScreenVertex),
                 kColoredScreenVertexFvf);

    const auto module = static_cast<HMODULE>(app.HInstance());
    if (!renderer.LoadPngResource(module, image::kHudSprites, app.OverlayTexture())) {
        static const char kJpHudSheetLoadFailed[] = "splite.tga\x93\xC7\x8D\x9E\x8E\xB8\x94\x73";
        MessageBoxA(hwnd, app.EnglishUI() ? "cannot load splite.tga" : kJpHudSheetLoadFailed,
                    "InitFont", MB_OK);
    }
    renderer.LoadPngResource(module, image::kAccessoryHelper, app.ProjectedShadowRestoreTexture());
    return true;
}

static void InitializePanelSurfaces(MMDApp& app, HWND hwnd) {
    HDC hdc = GetDC(hwnd);
    const auto& renderer = *app.Renderer();
    const int width = renderer.screenWidth;
    const int height = renderer.screenHeight;

    app.TimelineDC() = CreateCompatibleDC(hdc);
    HBITMAP ruler = CreateCompatibleBitmap(hdc, width, kRulerHeight);
    app.TimelineBitmap() = ruler;
    SelectObject(app.TimelineDC(), ruler);

    app.PanelDC() = CreateCompatibleDC(hdc);
    HBITMAP panel = CreateCompatibleBitmap(hdc, width, height);
    app.PanelBitmap() = panel;
    HBITMAP spare = CreateCompatibleBitmap(hdc, width, height);
    app.PanelSpareBitmap() = spare;
    SelectObject(app.PanelDC(), panel);

    app.CurveDC() = CreateCompatibleDC(hdc);
    HBITMAP curve = CreateCompatibleBitmap(hdc, kCurvePanelSize, kCurvePanelSize);
    app.CurveBitmap() = curve;
    SelectObject(app.CurveDC(), curve);

    HDC scratch = CreateCompatibleDC(hdc);
    SelectObject(scratch, spare);

    constexpr int labelEdge = 90;
    constexpr int bandHeight = kTimelineTrackRowHeight + 1;
    auto fill = [&](COLORREF color, auto draw) {
        HPEN pen = CreatePen(PS_SOLID, 1, color);
        HBRUSH brush = CreateSolidBrush(color);
        HGDIOBJ oldPen = SelectObject(scratch, pen);
        HGDIOBJ oldBrush = SelectObject(scratch, brush);
        draw(scratch, width, height);
        SelectObject(scratch, oldBrush);
        SelectObject(scratch, oldPen);
        DeleteObject(pen);
        DeleteObject(brush);
    };
    fill(app.ThemeColor(UiThemeColor::TimelineBase),
         [](HDC dc, int w, int h) { Rectangle(dc, 0, 0, w, h); });
    fill(app.ThemeColor(UiThemeColor::HeaderBand),
         [](HDC dc, int w, int h) {
             Rectangle(dc, 1, bandHeight, labelEdge, h);
             Rectangle(dc, labelEdge, 1, w, bandHeight);
         });
    fill(app.ThemeColor(UiThemeColor::RowBand),
         [](HDC dc, int w, int h) {
             for (int y = bandHeight; y + bandHeight < h; y += 2 * kTimelineTrackRowHeight)
                 Rectangle(dc, 1, y, labelEdge, y + bandHeight);
         });

    fill(ColorLerp(app.ThemeColor(UiThemeColor::ControlLight),
                   app.ThemeColor(UiThemeColor::ControlDark), 0.08281938f),
         [](HDC dc, int, int) { Rectangle(dc, 0, 0, labelEdge - 1, bandHeight); });
    fill(app.ThemeColor(UiThemeColor::TimelineRows), [](HDC dc, int w, int h) {
        for (int y = bandHeight; y < h; y += 2 * kTimelineTrackRowHeight)
            Rectangle(dc, labelEdge + 1, y, w, y + bandHeight);
    });

    auto drawRows = [&](COLORREF color, int x0, int x1) {
        HPEN rowPen = CreatePen(PS_SOLID, 1, color);
        HGDIOBJ previous = SelectObject(scratch, rowPen);
        for (int y = bandHeight; y < height; y += kTimelineTrackRowHeight) {
            MoveToEx(scratch, x0, y, nullptr);
            LineTo(scratch, x1, y);
        }
        SelectObject(scratch, previous);
        DeleteObject(rowPen);
    };
    drawRows(app.ThemeColor(UiThemeColor::LabelGrid), 1, labelEdge);
    drawRows(app.ThemeColor(UiThemeColor::TimelineGrid), labelEdge + 1, width);

    ReleaseDC(hwnd, hdc);
    DeleteDC(scratch);
    HDC copyDc = CreateCompatibleDC(nullptr);
    SelectObject(copyDc, spare);
    BitBlt(app.PanelDC(), 0, 0, width, height, copyDc, 0, 0, SRCCOPY);
    DeleteDC(copyDc);

    ClearTimelineAndCurveDCs(&app);
}

bool CreateUIControls(MMDApp* app, HWND hwnd) {
    auto& s = *app;
    if (!InitD3D(app, hwnd, app->EnglishUI() != 0, static_cast<HMODULE>(app->HInstance())))
        return false;
    if (!SceneConstruct(app->Physics(), app->Renderer()))
        return false;

    DragAcceptFiles(hwnd, TRUE);
    InitializePanelSurfaces(s, hwnd);
    s.DirectSoundAvailable() = static_cast<std::uint8_t>(
        InitTimelineAudio(app, hwnd, s.TimelineDC(), app->EnglishUI() != 0));

    SetCurrentDirectoryW(app->ExeDir());
    s.state.bmpRes101 =
        LoadBitmapA(static_cast<HMODULE>(s.HInstance()), MAKEINTRESOURCEA(101));
    s.state.bmpRes119 =
        LoadBitmapA(static_cast<HMODULE>(s.HInstance()), MAKEINTRESOURCEA(119));

    if (CoInitialize(nullptr) < 0) {
        MessageBoxA(hwnd, "Failed CoInitialize!", "DirectShowInit", 0);
        return false;
    }

    s.ComInitialized() = true;
    s.RecordingCompletionFlag() = new unsigned char(0);

    s.SetProjectedShadowAmbient(1.0f);
    s.ProjectedShadowDiffuseAlpha() = 0.5f;
    s.ProjectedShadowSpecularAlpha() = 1.0f;

    if (!MakeLineGeometry(app) || !CreateOverlayResources(s, hwnd))
        return false;

    HMENU menu = GetMenu(hwnd);
    CheckMenuItem(menu, MDS_CMD_TOGGLE_COORDINATE_AXIS, MF_CHECKED);
    CheckMenuItem(menu, MDS_CMD_TOGGLE_GROUND_SHADOW, MF_CHECKED);
    CheckMenuItem(menu, MDS_CMD_FPS_60, MF_CHECKED);
    CheckMenuItem(menu, MDS_CMD_SCREEN_CAPTURE_OFF, MF_CHECKED);
    CheckMenuItem(menu, MDS_CMD_TOGGLE_GROUND_SHADOW_TRANSPARENCY, MF_CHECKED);

    AllocateGlobalTimelineTracks(s);
    AllocateAccessoryTracks(s);
    TraceInitialAccessoryTrack(s);
#ifdef MIKUDANCESTUDIO_DIAG
    if (std::getenv("MIKUDANCESTUDIO_PMM_GUARD_ACCESSORY_TRACKS") != nullptr) {
        SYSTEM_INFO systemInfo{};
        GetSystemInfo(&systemInfo);
        const std::uintptr_t address =
            reinterpret_cast<std::uintptr_t>(&s.AccessoryKeyTracks()[174]);
        const std::uintptr_t page =
            address & ~(static_cast<std::uintptr_t>(systemInfo.dwPageSize) - 1);
        DWORD previousProtection = 0;
        VirtualProtect(reinterpret_cast<void*>(page), systemInfo.dwPageSize, PAGE_READONLY,
                       &previousProtection);
    }
#endif

    InitializeDefaultTracks(s);
    const float* direction = s.LightDirection();
    const auto& renderer = *app->Renderer();
    const int sidebar = app->SidebarWidth();
    HINSTANCE hInst = static_cast<HINSTANCE>(app->HInstance());

    AVIFileInit();
    s.AviInitialized() = true;
    CreateUiFont(app, hwnd);

    for (const ui::ControlSpec& c : ui::kControls) {
        HWND control = c.Create(hwnd, hInst, sidebar);
        if (control == nullptr)
            return false;
        ApplyUiFontToControl(app, control, c.id);
        if (auto* binding = panel::FindSlider(c.id); binding && binding->slider == c.id) {
            SendMessageA(control, TBM_SETRANGEMIN, FALSE, binding->minimum);
            SendMessageA(control, TBM_SETRANGEMAX, FALSE, binding->maximum);
            if (binding->tickInterval)
                SendMessageA(control, TBM_SETTICFREQ, binding->tickInterval, 0);
        }
        InstallControlSubclass(app, control, c.id);
    }

    panel::ResetModelSelectors(hwnd, s.EnglishUI() != 0);
    SendDlgItemMessageA(hwnd, panel::kMainComboModel, CB_SETCURSEL, 0, 0);
    SendDlgItemMessageA(hwnd, panel::kMainComboNormal, CB_SETCURSEL, 0, 0);

    // Set the frame only after the numeric edit subclass is installed.
    SetWindowTextA(GetDlgItem(hwnd, panel::kGotoFrameEdit), "0");

    InitToonTextures(app);
    InitSceneFontTexture(app);
    if (!InitAxisMesh(app))
        return false;

    char text[0x100];
    auto setEdit = [&](int id, const char* t) {
        SendMessageA(GetDlgItem(hwnd, id), EM_REPLACESEL, 0, reinterpret_cast<LPARAM>(t));
    };
    auto setTrack = [&](int id, int pos) {
        SendMessageA(GetDlgItem(hwnd, id), TBM_SETPOS, 1, pos);
    };
    sprintf_s(text, 0x100, "%3d", static_cast<int>(static_cast<double>(s.LightColor()[0]) * 256.0));
    setEdit(panel::kLightColorEditR, text);
    sprintf_s(text, 0x100, "%3d", static_cast<int>(static_cast<double>(s.LightColor()[1]) * 256.0));
    setEdit(panel::kLightColorEditG, text);
    sprintf_s(text, 0x100, "%3d", static_cast<int>(static_cast<double>(s.LightColor()[2]) * 256.0));
    setEdit(panel::kLightColorEditB, text);
    sprintf_s(text, 0x100, "%+3.1f", direction[0]);
    setEdit(panel::kLightDirEditX, text);
    sprintf_s(text, 0x100, "%+3.1f", direction[1]);
    setEdit(panel::kLightDirEditY, text);
    sprintf_s(text, 0x100, "%+3.1f", direction[2]);
    setEdit(panel::kLightDirEditZ, text);
    sprintf_s(text, 0x100, "%3d", static_cast<int>(s.CameraFov()));
    setEdit(panel::kFovEdit, text);
    setTrack(panel::kFovSlider, static_cast<int>(s.CameraFov()));
    CheckDlgButton(hwnd, panel::kPerspectiveCheckbox,
                   s.CameraPerspective() ? BST_UNCHECKED : BST_CHECKED);
    setEdit(panel::kCurrentFrameEdit, "0");
    setTrack(panel::kLightColorSliderR,
             static_cast<int>(static_cast<double>(s.LightColor()[0]) * 256.0));
    setTrack(panel::kLightColorSliderG,
             static_cast<int>(static_cast<double>(s.LightColor()[1]) * 256.0));
    setTrack(panel::kLightColorSliderB,
             static_cast<int>(static_cast<double>(s.LightColor()[2]) * 256.0));
    setTrack(panel::kLightDirSliderX, static_cast<int>(static_cast<double>(direction[0]) * 100.0));
    setTrack(panel::kLightDirSliderY, static_cast<int>(static_cast<double>(direction[1]) * 100.0));
    setTrack(panel::kLightDirSliderZ, static_cast<int>(static_cast<double>(direction[2]) * 100.0));

    // MF_GRAYED is passed by command ID in the original.  These commands
    // become available later when a model, accessory, motion or media file
    // establishes the corresponding editing context.
    menu::EnableModelEditing(menu, false);
    for (UINT id : {MDS_CMD_ACCESSORY_SETTINGS, MDS_CMD_PASTE_AT_DIFFERENT_FRAME,
                    MDS_CMD_MODEL_DRAW_ORDER, MDS_CMD_MODEL_CALCULATION_ORDER,
                    MDS_CMD_TOGGLE_MOTION_CAPTURE})
        EnableMenuItem(menu, id, MF_GRAYED);

    if (renderer.multisampleAvailable == 0)
        EnableMenuItem(menu, MDS_CMD_TOGGLE_ANTIALIASING, MF_BYCOMMAND | MF_GRAYED);
    else
        CheckMenuItem(menu, MDS_CMD_TOGGLE_ANTIALIASING, MF_BYCOMMAND | MF_CHECKED);

    if (renderer.standardEffectAvailable == 0) {
        EnableMenuItem(menu, MDS_CMD_TOGGLE_SELF_SHADOW, MF_BYCOMMAND | MF_GRAYED);
        s.SelfShadowMode() = 0;
        s.state.selfShadowEnabled = 0;
    } else {
        CheckMenuItem(menu, MDS_CMD_TOGGLE_SELF_SHADOW, MF_BYCOMMAND | MF_CHECKED);
        s.SelfShadowMode() = 1;
        s.state.selfShadowEnabled = 1;
    }

    if (s.FrameVolumeControlEnabled() != 0) {
        CheckMenuItem(menu, MDS_CMD_TOGGLE_LOW_POWER, MF_BYCOMMAND | MF_CHECKED);
        SendMessageA(GetDlgItem(hwnd, panel::kFrameVolumeCheckbox), BM_SETCHECK, BST_CHECKED, 0);
    }
    static constexpr UINT kInitiallyChecked[] = {
        MDS_CMD_TOGGLE_PHYSICS_FLOOR,    MDS_CMD_TOGGLE_CAPTURE_MIRROR,
        MDS_CMD_TOGGLE_CAPTURE_SKELETON, MDS_CMD_TOGGLE_MIPMAP,
        MDS_CMD_PHYSICS_ON_OFF,
    };
    for (UINT id : kInitiallyChecked)
        CheckMenuItem(menu, id, MF_BYCOMMAND | MF_CHECKED);

    setTrack(panel::kFrameVolumeSlider, 100 - s.FrameNormalization());
    SendMessageA(GetDlgItem(hwnd, panel::kCoordAxisCheckbox), BM_SETCHECK, BST_CHECKED, 0);
    SendMessageA(GetDlgItem(hwnd, panel::kPhysicsCheckbox), BM_SETCHECK, BST_CHECKED, 0);

    MENUITEMINFOA mii{};
    mii.cbSize = sizeof(mii);
    mii.fMask = MIIM_STATE;
    mii.fState = MFS_DISABLED | MFS_GRAYED;
    SetMenuItemInfoA(GetSubMenu(menu, 7), 2, TRUE, &mii);
    DrawMenuBar(hwnd);

    static const char kJpFullScreen[] = "\x83\x74\x83\x8B\x83\x58\x83\x4E\x83\x8A\x81\x5B"
                                        "\x83\x93\x95\x5C\x8E\xA6(Alt+Enter)";
    static const char kJpNvidia3D[] = "NVIDIA 3D Vision\x95\x5C\x8E\xA6(Alt+Enter)";
    const bool stereoCapable = renderer.stereoEnabled != 0;
    const char* fullScreenText;
    if (app->EnglishUI() != 0)
        fullScreenText = stereoCapable ? "NDIVIA 3D Vision(Alt+Enter)" : "full screen(Alt+Enter)";
    else
        fullScreenText = stereoCapable ? kJpNvidia3D : kJpFullScreen;
    mii = {};
    mii.cbSize = sizeof(mii);
    mii.fMask = MIIM_STRING;
    mii.dwTypeData = const_cast<char*>(fullScreenText);
    SetMenuItemInfoA(GetSubMenu(menu, 2), 0x1D, TRUE, &mii);

    SendMessageA(GetDlgItem(hwnd, panel::kEditMode1Checkbox), BM_SETCHECK, BST_CHECKED, 0);
    SetSelfShadowDistanceControls(hwnd, s.ShadowDistance());
    return true;
}

} // namespace mikudancestudio
