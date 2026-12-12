// Frame stepping and direct timeline navigation.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <cstdint>
#include <cstdio>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "mikudancestudio/timeline_selection_grid.hpp"

namespace mikudancestudio {

void RefreshGlobalTracks(MMDApp* app) {
    ReloadModels(app);
    RefreshLightPanel(app);
    RefreshSelfShadowPanel(app);
    ApplyGravityTrack(app);
    for (int slot = 0; slot < mdl::kAccessorySlotCount; ++slot) {
        if (app->AccessorySlot(slot))
            ApplyAccessoryTrack(app, slot);
    }
    SyncAccessoryEditPanel(app);
}

namespace {

void SnapshotAndClearPoseEdits(MMDApp* app) {
    // x64 twins sub_7FF7CB4840E0 (0x430F20) / sub_7FF7CB484600 (0x4312E0)
    // sweep all 255 slots (count-down from 0xFF at 0x7FF7CB484121).
    for (int slot = 0; slot < kModelSlotCount; ++slot) {
        mdl::ModelRecord* model = app->ModelSlot(slot);
        if (model == nullptr)
            continue;
        const mdl::ModelRecord& record = *model;
        const std::int32_t count = record.boneCount;
        unsigned char* editFlags = record.bonePhysicsState;
        int index = 0;
        while (index < count && editFlags[index] == 0)
            ++index;
        if (index >= count)
            continue;
        SnapshotPoseBeforeFrameChange(model, app->state.currentFrame);
        for (index = 0; index < count; ++index)
            editFlags[index] = 0;
    }
}

void SetFrameEditText(MMDApp* app) {
    const HWND hwnd = static_cast<HWND>(app->Hwnd());
    const HWND edit = GetDlgItem(hwnd, panel::kCurrentFrameEdit);
    const LRESULT length = GetWindowTextLengthA(edit);
    SendMessageA(edit, EM_SETSEL, 0, length);
    char text[0x100];
    sprintf_s(text, sizeof(text), "%d", app->state.currentFrame);
    SendMessageA(edit, EM_REPLACESEL, 0, reinterpret_cast<LPARAM>(text));
}

void ApplyFrameToModels(MMDApp* app) {
    // x64 twins run the apply walk as v16 < 255 (0x7FF7CB48424B..290).
    for (int slot = 0; slot < kModelSlotCount; ++slot) {
        mdl::ModelRecord* model = app->ModelSlot(slot);
        if (model == nullptr)
            continue;
        SeekModelFrame(*model, app->state.currentFrame, app->PlaybackPhysicsMode());
        if (slot == app->SelectedModelSlot())
            SyncModelEditControls(model);
    }
}

void RefreshFrameContext(MMDApp* app) {
    const HWND hwnd = static_cast<HWND>(app->Hwnd());
    if (app->CameraMode() != 0) {
        RefreshGlobalTracks(app);
        return;
    }

    if (app->state.followCameraEnabled != 0) {
        app->ViewOffsetX() = 0.0f;
        app->ViewOffsetY() = 0.0f;
        RefreshGlobalTracks(app);
        const std::int32_t selected = app->CameraParentModel();
        if (selected >= 0) {
            mdl::ModelRecord* model = app->ModelSlot(selected);
            if (model != nullptr) {
                ModelApplyMorphs(model);
                SetPhysicsMode(model, 0, app->ModelSlots(), app->PlaybackPhysicsMode());
            }
        }
        PostModelReload(app);
        return;
    }

    EnableWindow(GetDlgItem(hwnd, panel::kUndoButton), TRUE);
    EnableWindow(GetDlgItem(hwnd, panel::kRedoButton), FALSE);
}

void ApplyTimelineFrame(MMDApp* app) {
    SetFrameEditText(app);
    ApplyFrameToModels(app);
    RefreshFrameContext(app);
    const std::uint32_t frame = static_cast<std::uint32_t>(app->state.currentFrame);
    const std::uint32_t visible = static_cast<std::uint32_t>((app->SidebarWidth() - 0x54) / 0x1A);
    app->state.timelineStartFrame =
        frame <= visible ? 0 : static_cast<std::int32_t>(frame - visible);
    PanelPaint(app);

    if (app->WaveEnabled() != 0) {
        TimelineDrawTicks(app->state.timelineStartFrame, app->SidebarWidth());
        RECT rect{6, 95, app->SidebarWidth() - 3, 146};
        InvalidateRect(static_cast<HWND>(app->Hwnd()), &rect, FALSE);
        if (app->state.wavPlaysOnFrameMove != 0) {
            const bool seek = app->AutomaticFrameAdvanceEnabled() == 0;
            app->AudioSeekReady() = 1;
            if (seek) {
                SetFrameNormalized(app->FrameNormalization());
                const std::int32_t previous = app->state.currentFrame - 1;
                double time = static_cast<double>(static_cast<std::uint32_t>(previous)) / 30.0;
                if (time < 0.0)
                    time = 0.0;
                WaveRestartAt(app->Audio(), time);
            }
        }
    }
}

} // namespace

void SeekTimelineAtX(MMDApp* app, int x) {
    SnapshotAndClearPoseEdits(app);
    app->state.currentFrame =
        app->state.timelineStartFrame + (x - kTimelineFirstFrameX) / kTimelineFrameColumnWidth;
    ApplyTimelineFrame(app);
    if (app->state.aviBackgroundEnabled == 1)
        AviBgOverlayRefresh(app);
    app->PhysicsResetPending() = 1;
}

void StepFrame(MMDApp* app, bool forward) {
    app->CameraAttachmentTransformSuppressed() = 0;
    SnapshotAndClearPoseEdits(app);
    std::int32_t& frame = app->state.currentFrame;
    if (forward)
        ++frame;
    else if (frame != 0)
        --frame;
    ApplyTimelineFrame(app);
    if (forward) {
        app->PhysicsResetPending() = app->PlaybackPhysicsMode() == 3 ? 1 : 0;
        if (app->state.aviBackgroundEnabled == 1)
            AviBgOverlayRefresh(app);
    } else {
        if (app->state.aviBackgroundEnabled == 1)
            AviBgOverlayRefresh(app);
        if (app->PlaybackPhysicsMode() == 3)
            app->PhysicsResetPending() = 1;
    }
}

// VA 0x00432FA0 - re-apply the current frame to every model
// and accessory track after a frame change / key registration and refresh
// the timeline, panels and physics-reset flag (the "frame-apply refresh
// chain" of the original command tails).
void RefreshAfterFrameApply(MMDApp* app) {
    if (app == nullptr)
        return;
    app->CameraAttachmentTransformSuppressed() = 0;
    SnapshotAndClearPoseEdits(app);

    const std::uint32_t frame = app->state.currentFrame;
    const std::uint32_t visible = static_cast<std::uint32_t>((app->SidebarWidth() - 84) / 26);
    app->state.timelineStartFrame =
        frame <= visible ? 0 : static_cast<std::int32_t>(frame - visible);
    PanelPaint(app);
    if (app->WaveEnabled() != 0) {
        TimelineDrawTicks(app->state.timelineStartFrame, app->SidebarWidth());
        RECT rect{6, 95, app->SidebarWidth() - 3, 146};
        InvalidateRect(static_cast<HWND>(app->Hwnd()), &rect, FALSE);
    }

    ApplyFrameToModels(app);
    RefreshFrameContext(app);
    if (app->state.aviBackgroundEnabled == 1)
        AviBgOverlayRefresh(app);
    app->PhysicsResetPending() = 1;
}

} // namespace mikudancestudio
