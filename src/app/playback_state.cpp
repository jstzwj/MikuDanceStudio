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
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/panel_controls.hpp"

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

void SavePlaybackUndoSnapshot(MMDApp& app, mdl::ModelRecord& model) {
    auto* edits = model.bonePhysicsState;
    if (!edits ||
        std::none_of(edits, edits + model.boneCount, [](auto value) { return value != 0; }))
        return;
    SnapshotPoseBeforeFrameChange(&model, app.CurrentFrame());
    std::fill_n(edits, model.boneCount, 0);
    HWND hwnd = static_cast<HWND>(app.Hwnd());
    EnableWindow(GetDlgItem(hwnd, panel::kUndoButton), TRUE);
    EnableWindow(GetDlgItem(hwnd, panel::kRedoButton), FALSE);
}

} // namespace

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

    EnableWindow(GetDlgItem(hwnd, panel::kBonePasteButton), app->state.playbackEnabledSnapshot[0]);
    EnableWindow(GetDlgItem(hwnd, panel::kBoneReversePasteButton),
                 app->state.playbackEnabledSnapshot[1]);
    EnableWindow(GetDlgItem(hwnd, panel::kCurvePasteButton), app->state.playbackEnabledSnapshot[4]);
    EnableWindow(GetDlgItem(hwnd, panel::kPasteButton), app->state.playbackEnabledSnapshot[2]);
    EnableWindow(GetDlgItem(hwnd, panel::kReversePasteButton),
                 app->state.playbackEnabledSnapshot[3]);
    EnableWindow(GetDlgItem(hwnd, panel::kUndoButton), app->state.playbackEnabledSnapshot[5]);
    EnableWindow(GetDlgItem(hwnd, panel::kRedoButton), app->state.playbackEnabledSnapshot[6]);

    const bool enable250 = (app->ClipboardCounts().bones == 0 || app->CameraMode() != 0) &&
                           !(app->ClipboardCounts().accessories != 0 && app->CameraMode() != 0);
    EnableMenuItem(GetMenu(hwnd), MDS_CMD_PASTE_AT_DIFFERENT_FRAME,
                   enable250 ? MF_ENABLED : MF_GRAYED);
    RestorePlaybackMenus(app);

    app->PlaybackPhysicsMode() = app->SavedPlaybackPhysicsMode();

    mdl::ModelRecord* activeModel = app->SelectedModel();
    if (app->state.playbackReturnsToStartFrame != 0) {
        if (activeModel != nullptr)
            SavePlaybackUndoSnapshot(*app, *activeModel);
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
        const int parent = app->CameraParentModel();
        if (follow && parent >= 0 && parent < kModelSlotCount) {
            if (auto* model = app->ModelSlot(parent)) {
                ModelApplyMorphs(model);
                SetPhysicsMode(model, 0, app->ModelSlots(), app->PlaybackPhysicsMode());
            }
        }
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
    if (app->EditMode() == ViewportEditMode::BoneBox)
        AviBgOverlayRefresh(app);
    app->PhysicsResetPending() = 1;
    PostViewRefresh(app);
    InvalidateSelectionReadouts(app);
}

} // namespace mikudancestudio
