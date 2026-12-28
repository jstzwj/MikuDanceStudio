#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikudancestudio/menu_commands.h"
#include <Windows.h>
#include <d3d9.h>

#include <cstdint>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "mikudancestudio/accessory_layout.hpp"
#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "../window/window_timers.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "../model/model_pose.hpp"
#include "../window/edit_history.hpp"
#include "../window/editor_state.hpp"
#include "keyframe_time.hpp"
#include "playback_state.hpp"

namespace mikudancestudio {

void ApplyAccessoryTrack(MMDApp* app, int index);
void ApplyGravityTrack(MMDApp* app);
void InitializeSceneTracks(MMDApp& app);

namespace {

void EnableRange(HWND parent, int first, int last, BOOL enabled) {
    for (int id = first; id <= last; ++id)
        EnableWindow(GetDlgItem(parent, id), enabled);
}

void SetMenuRange(HMENU menu, int first, int last, UINT state) {
    for (int id = first; id <= last; ++id)
        EnableMenuItem(menu, id, state);
}

void SetPhysicsMenuState(HWND hwnd, UINT state) {
    HMENU submenu = GetSubMenu(GetMenu(hwnd), 7);
    MENUITEMINFOA item{};
    item.cbSize = sizeof item;
    item.fMask = MIIM_STATE;
    item.fState = state;
    SetMenuItemInfoA(submenu, 2, TRUE, &item);
}

}

void DisablePlaybackMenus(HWND hwnd) {
    HMENU menu = GetMenu(hwnd);
    SetMenuRange(menu, MDS_CMD_LOAD_POSE, MDS_CMD_SAVE_MOTION, MF_GRAYED);
    SetMenuRange(menu, MDS_CMD_SCREEN_SIZE, MDS_CMD_LOAD_BACKGROUND_VIDEO, MF_GRAYED);
    SetMenuRange(menu, MDS_CMD_SELECT_ALL_BONE_FRAMES, MDS_CMD_SELECT_ALL_MORPH_FRAMES, MF_GRAYED);
    SetMenuRange(menu, MDS_CMD_DELETE_UNUSED_FRAMES, MDS_CMD_LOAD_BACKGROUND_IMAGE, MF_GRAYED);
    SetMenuRange(menu, MDS_CMD_SELECT_ALL_CAMERA_FRAMES, MDS_CMD_MULTIPLY_CAMERA_FRAMES, MF_GRAYED);
    EnableMenuItem(menu, MDS_CMD_MULTIPLY_BONE_FRAMES, MF_GRAYED);
    EnableMenuItem(menu, MDS_CMD_MULTIPLY_MORPH_FRAMES, MF_GRAYED);
    EnableMenuItem(menu, MDS_CMD_RENDER_IMAGE, MF_GRAYED);
    SetPhysicsMenuState(hwnd, MFS_DISABLED | MFS_GRAYED);
    DrawMenuBar(hwnd);
}

void RestorePlaybackMenus(MMDApp* app) {
    HWND hwnd = static_cast<HWND>(app->Hwnd());
    HMENU menu = GetMenu(hwnd);
    SetMenuRange(menu, MDS_CMD_LOAD_POSE, MDS_CMD_SAVE_MOTION, MF_ENABLED);
    SetMenuRange(menu, MDS_CMD_SCREEN_SIZE, MDS_CMD_LOAD_BACKGROUND_VIDEO, MF_ENABLED);
    SetMenuRange(menu, MDS_CMD_SELECT_ALL_BONE_FRAMES, MDS_CMD_SELECT_ALL_MORPH_FRAMES, MF_ENABLED);
    SetMenuRange(menu, MDS_CMD_DELETE_UNUSED_FRAMES, MDS_CMD_LOAD_BACKGROUND_IMAGE, MF_ENABLED);
    SetMenuRange(menu, MDS_CMD_SELECT_ALL_CAMERA_FRAMES, MDS_CMD_MULTIPLY_CAMERA_FRAMES,
                 MF_ENABLED);
    EnableMenuItem(menu, MDS_CMD_RENDER_IMAGE, MF_ENABLED);

    if (app->CameraMode() != 0) {
        const int disabled[] = {MDS_CMD_SELECT_ALL_BONE_FRAMES,
                                MDS_CMD_SELECT_ALL_MORPH_FRAMES,
                                MDS_CMD_SELECT_ALL_DISPLAY_FRAMES,
                                MDS_CMD_LOAD_POSE,
                                MDS_CMD_SAVE_POSE,
                                MDS_CMD_CENTER_POSITION_BIAS,
                                MDS_CMD_DELETE_UNUSED_FRAMES,
                                MDS_CMD_MULTIPLY_BONE_FRAMES,
                                MDS_CMD_MULTIPLY_MORPH_FRAMES};
        for (int id : disabled)
            EnableMenuItem(menu, id, MF_GRAYED);
        SetMenuRange(menu, MDS_CMD_LOAD_LIP_SYNC, MDS_CMD_DELETE_EYEBROW_FRAMES, MF_GRAYED);
        SetMenuRange(menu, MDS_CMD_SELECT_PHYSICS_BONES, MDS_CMD_TOGGLE_FRAME_PHYSICS, MF_GRAYED);
        EnableWindow(GetDlgItem(hwnd, panel::kExpandShrinkButton), FALSE);
        EnableRange(hwnd, panel::kDeleteModelButton, panel::kIkOffRadio, FALSE);
    } else {
        SetMenuRange(menu, MDS_CMD_SELECT_ALL_CAMERA_FRAMES, MDS_CMD_MULTIPLY_CAMERA_FRAMES,
                     MF_GRAYED);
        const int enabled[] = {MDS_CMD_LOAD_POSE,
                               MDS_CMD_SAVE_POSE,
                               MDS_CMD_CENTER_POSITION_BIAS,
                               MDS_CMD_DELETE_UNUSED_FRAMES,
                               MDS_CMD_MULTIPLY_BONE_FRAMES,
                               MDS_CMD_MULTIPLY_MORPH_FRAMES};
        for (int id : enabled)
            EnableMenuItem(menu, id, MF_ENABLED);
        SetMenuRange(menu, MDS_CMD_LOAD_LIP_SYNC, MDS_CMD_DELETE_EYEBROW_FRAMES, MF_ENABLED);
        SetMenuRange(menu, MDS_CMD_SELECT_PHYSICS_BONES, MDS_CMD_TOGGLE_FRAME_PHYSICS, MF_ENABLED);
        EnableWindow(GetDlgItem(hwnd, panel::kExpandShrinkButton), TRUE);

        mdl::ModelRecord* model = app->SelectedModel();
        const UINT state =
            model != nullptr && model->physicsMode == 2 ? MFS_DISABLED | MFS_GRAYED : MFS_ENABLED;
        SetPhysicsMenuState(hwnd, state);
    }
    DrawMenuBar(hwnd);
}

namespace {

void SetPlaybackControls(MMDApp* app, BOOL enabled) {
    HWND hwnd = static_cast<HWND>(app->Hwnd());
    EnableRange(hwnd, panel::kUndoButton, panel::kRedoButton, enabled);
    EnableRange(hwnd, panel::kPlayStartFrameEdit, panel::kPlayStopFrameEdit, enabled);
    EnableRange(hwnd, panel::kSelectRangeButton, panel::kRegisterLightButton, enabled);
    EnableRange(hwnd, panel::kAccessoryCombo, panel::kRegisterAccessoryButton, enabled);
    EnableRange(hwnd, panel::kBoneSelectRadio, panel::kSelectUnregisteredBonesButton, enabled);
    EnableRange(hwnd, panel::kMorphCombo0, panel::kRegisterMorphButton2, enabled);
    HWND overlay = app->FloatingWindow();
    EnableRange(overlay != nullptr ? overlay : hwnd, panel::kModelEditToggle,
                panel::kReadoutDistEdit, enabled);
}

// The snapshot order is part of the project state layout. Curve paste is
// visited before the two frame paste buttons but occupies slot four.
constexpr struct {
    int control;
    int slot;
} kPlaybackButtons[] = {
    {panel::kBonePasteButton, 0}, {panel::kBoneReversePasteButton, 1},
    {panel::kCurvePasteButton, 4}, {panel::kPasteButton, 2},
    {panel::kReversePasteButton, 3}, {panel::kUndoButton, 5}, {panel::kRedoButton, 6},
};

float FrameToSeconds(std::int32_t frame) {
    const auto value = static_cast<timeline::FrameTime>(static_cast<std::uint32_t>(frame));
    return static_cast<float>(value / 30);
}

void StartPlaybackClock(MMDApp& app) {
    if (app.WaveEnabled() && !app.AutomaticFrameAdvanceEnabled()) {
        SetFrameNormalized(app.FrameNormalization());
        WaveSeekAndFeed(app.Audio(), app.PlaybackStartSeconds());
    }
    app.PlaybackClockAnchorLow() = app.TimeNowLow();
    app.PlaybackClockAnchorHigh() = app.TimeNowHigh();
}

void StartPlayback(MMDApp& app, int first, int last) {
    app.PlaybackStartSeconds() = FrameToSeconds(first);
    app.PlaybackEndSeconds() = FrameToSeconds(last);
    app.PlaybackCursorSeconds() = app.PlaybackStartSeconds();
    if (first == app.CurrentFrame())
        app.PlaybackFrameChanged() = 1;
    for (const auto& button : kPlaybackButtons)
        app.state.playbackEnabledSnapshot[button.slot] =
            IsWindowEnabled(GetDlgItem(app.MainWindow(), button.control)) != FALSE;
    app.PlaybackActive() = 1;
    UpdateBoneFrames(&app);
}

} // namespace

int ReadPlaybackFrame(HWND window, int control) {
    char text[8]{};
    GetWindowTextA(GetDlgItem(window, control), text, sizeof text);
    return std::atoi(text);
}

// The first Present displays the starting pose. Submission begins on the next frame.
void BeginAviPlayback(MMDApp& app) {
    if (!app.state.recordPlaybackStartPending)
        return;
    app.state.recordPlaybackStartPending = 0;
    app.CurrentFrame() = app.state.recordSavedFrame;
    app.FrameStepPlayback() = 1;
    app.state.aviBackgroundSample = app.AviRecordStartFrame();
    StartPlayback(app, app.AviRecordStartFrame(), app.AviRecordEndFrame());
    app.state.recordedFrameCount = 0;
    EnableWindow(GetDlgItem(app.MainWindow(), panel::kPlayButton), FALSE);
}

void editor::TogglePlayback(MMDApp& app) {
    const HWND hwnd = app.MainWindow();
    if (app.PlaybackActive()) {
        app.PlaybackActive() = 0;
        StopPlayback(&app);
        if (app.WaveEnabled()) {
            WaveStartPlayback(app.Audio());
        }
        return;
    }

    const int start = ReadPlaybackFrame(hwnd, panel::kPlayStartFrameEdit);
    const int end = ReadPlaybackFrame(hwnd, panel::kPlayStopFrameEdit);
    const int first = app.PlaybackStartsAtCurrentFrame() ? app.CurrentFrame() : start;
    StartPlayback(app, first, end ? end : app.state.lastRegisteredFrame);
    if (app.WaveEnabled() && app.AudioSeekReady()) {
        app.AudioSeekReady() = 0;
        KillTimer(hwnd, timer::kAudioSeek);
        WaveStartPlayback(app.Audio());
    }
    StartPlaybackClock(app);
}

void FinishPlaybackRange(MMDApp& app) {
    if (app.WaveEnabled())
        WaveStartPlayback(app.Audio());
    if (!app.PlaybackLoopEnabled()) {
        app.PlaybackActive() = 0;
        StopPlayback(&app);
        CheckDlgButton(app.MainWindow(), panel::kPlayButton, BST_UNCHECKED);
        return;
    }

    // Only the first pass can start at the edit frame. Keep the original control snapshot.
    const int first = ReadPlaybackFrame(app.MainWindow(), panel::kPlayStartFrameEdit);
    app.PlaybackStartSeconds() = FrameToSeconds(first);
    app.PlaybackPhysicsMode() = app.SavedPlaybackPhysicsMode();
    app.PlaybackCursorSeconds() = app.PlaybackStartSeconds();
    UpdateBoneFrames(&app);
    StartPlaybackClock(app);
    PlaybackPoseAdvance(&app, 0);
}

void UpdateBoneFrames(MMDApp* app) {
    app->SavedPlaybackPhysicsMode() = app->PlaybackPhysicsMode();
    if (app->state.playbackAlwaysOnOffMode)
        app->PlaybackPhysicsMode() = 2;
    for (auto* model : app->state.modelSlots)
        if (model)
            InitModelTrackCursors(model, app->PlaybackCursorSeconds(), app->PlaybackPhysicsMode());

    if (app->PlaybackFrameChanged())
        app->PlaybackFrameChanged() = 0;
    else
        app->PhysicsResetPending() = 1;

    InitializeSceneTracks(*app);
    SetPlaybackControls(app, FALSE);
    DisablePlaybackMenus(static_cast<HWND>(app->Hwnd()));
    InvalidateSelectionReadouts(app);
}

void StopPlayback(MMDApp* app) {
#ifdef MIKUDANCESTUDIO_DIAG
    if (getenv("MIKUDANCESTUDIO_TRACE_REC")) {
        FILE* tf = fopen(getenv("MIKUDANCESTUDIO_TRACE_REC"), "a");
        if (tf) {
            fputs("StopPlayback stop-playback enter\n", tf);
            fclose(tf);
        }
    }
#endif
    HWND hwnd = static_cast<HWND>(app->Hwnd());
    SetPlaybackControls(app, TRUE);

    for (const auto& button : kPlaybackButtons)
        EnableWindow(GetDlgItem(hwnd, button.control), app->state.playbackEnabledSnapshot[button.slot]);

    editor::RefreshPasteAtFrameMenu(*app);
    RestorePlaybackMenus(app);

    app->PlaybackPhysicsMode() = app->SavedPlaybackPhysicsMode();

    mdl::ModelRecord* activeModel = app->SelectedModel();
    if (app->state.moveToPlaybackCursorOnStop != 0) {
        if (activeModel && editor::SavePendingPose(*activeModel, app->CurrentFrame()))
            editor::EnableUndo(hwnd);
#if defined(_M_X64)

        const int frame = static_cast<int>(app->PlaybackCursorSeconds() * 30.0f);
#else
        const int frame =
            static_cast<int>(static_cast<double>(app->PlaybackCursorSeconds()) * 30.0);
#endif
        app->state.currentFrame = frame;
        app->state.timelineStartFrame = frame > 6 ? frame - 6 : 0;
        char text[50];
        sprintf_s(text, "%d", frame);
        HWND edit = GetDlgItem(hwnd, panel::kCurrentFrameEdit);
        SendMessageA(edit, EM_SETSEL, 0, GetWindowTextLengthA(edit));
        SendMessageA(edit, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(text));
        PanelPaint(app);
        if (app->state.waveEnabled != 0) {
            TimelineDrawTicks(app->state.timelineStartFrame, app->SidebarWidth());
            RECT rect{6, 95, app->SidebarWidth() - 3, 146};
            InvalidateRect(hwnd, &rect, FALSE);
        }
    }

    const int frame = app->state.currentFrame;
    for (auto* model : app->state.modelSlots)
        if (model)
            SeekModelFrame(*model, frame, app->PlaybackPhysicsMode());
    if (app->CameraMode() == 0 && activeModel != nullptr)
        SyncModelEditControls(activeModel);

    app->CameraParentModel() = -1;
    SendMessageA(GetDlgItem(hwnd, panel::kBoneRegisterCombo), CB_SETCURSEL, 0, 0);

    const bool follow = !app->CameraMode() && app->state.followCameraEnabled;
    if (app->CameraMode() || follow) {
        if (follow)
            EvaluateCameraParentPose(*app);
        app->ViewOffsetX() = app->ViewOffsetY() = 0;
        ReloadModels(app);
        RefreshLightPanel(app);
        RefreshSelfShadowPanel(app);
        ApplyGravityTrack(app);
        if (follow) {
            app->CameraAttachmentTransformSuppressed() = 0;
            PostModelReload(app);
            app->state.modelReloadPending = 1;
        }
    }

    for (int i = 0; i < mdl::kAccessorySlotCount; ++i)
        if (app->AccessorySlot(i) != nullptr)
            ApplyAccessoryTrack(app, i);
    SyncAccessoryEditPanel(app);
    if (app->AviBackgroundEnabled() == 1)
        AviBgOverlayRefresh(app);
    app->PhysicsResetPending() = 1;
    PostViewRefresh(app);
    InvalidateSelectionReadouts(app);
}

} // namespace mikudancestudio
