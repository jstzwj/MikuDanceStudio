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
#include "../app/keyframe_time.hpp"
#include "edit_history.hpp"
#include "editor_state.hpp"
#include "panel_input.hpp"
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
    for (auto* model : app->state.modelSlots)
        if (model)
            editor::SavePendingPose(*model, app->CurrentFrame());
}

void SetFrameEditText(MMDApp* app) {
    char text[16];
    sprintf_s(text, "%d", app->CurrentFrame());
    panel::ReplaceEditText(app->MainWindow(), panel::kCurrentFrameEdit, text);
}

void ApplyFrameToModels(MMDApp* app) {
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
    const HWND hwnd = app->MainWindow();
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

    editor::EnableUndo(hwnd);
}

void CenterTimeline(MMDApp* app) {
    const auto frame = static_cast<std::uint32_t>(app->CurrentFrame());
    const auto halfPage = static_cast<std::uint32_t>(TimelineColumnCount(app->SidebarWidth()) / 2);
    app->state.timelineStartFrame = frame <= halfPage ? 0 : static_cast<int>(frame - halfPage);
    PanelPaint(app);
    if (app->WaveEnabled()) {
        TimelineDrawTicks(app->state.timelineStartFrame, app->SidebarWidth());
        RECT area{kTimelinePanelLeft, 95, app->SidebarWidth() - 3, kTimelinePanelTop + 1};
        InvalidateRect(app->MainWindow(), &area, FALSE);
    }
}

void ApplyTimelineFrame(MMDApp* app) {
    SetFrameEditText(app);
    ApplyFrameToModels(app);
    RefreshFrameContext(app);
    CenterTimeline(app);
    if (!app->WaveEnabled() || !app->state.wavPlaysOnFrameMove)
        return;

    app->AudioSeekReady() = 1;
    if (!app->AutomaticFrameAdvanceEnabled()) {
        SetFrameNormalized(app->FrameNormalization());
        const auto previous = static_cast<std::uint32_t>(app->CurrentFrame()) - 1u;
        WaveRestartAt(app->Audio(), static_cast<timeline::FrameTime>(previous) / 30.0f);
    }
}

} // namespace

void SeekTimelineAtX(MMDApp* app, int x) {
    SnapshotAndClearPoseEdits(app);
    app->state.currentFrame = app->state.timelineStartFrame + TimelineColumnAt(x);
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

// Registration and key jumps recenter before seeking models. Single-frame steps
// and ruler clicks seek first, then repaint the timeline.
void RefreshAfterFrameApply(MMDApp* app) {
    if (app == nullptr)
        return;
    app->CameraAttachmentTransformSuppressed() = 0;
    SnapshotAndClearPoseEdits(app);

    CenterTimeline(app);
    ApplyFrameToModels(app);
    RefreshFrameContext(app);
    if (app->state.aviBackgroundEnabled == 1)
        AviBgOverlayRefresh(app);
    app->PhysicsResetPending() = 1;
}

} // namespace mikudancestudio
