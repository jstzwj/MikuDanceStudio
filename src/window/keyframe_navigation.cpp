#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>

#include "window_commands.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "../app/pump_input.hpp"
#include "../model/global_key_track.hpp"

namespace mikudancestudio {
namespace {

// Navigation follows selected rows, independently of the highlighted key markers.
template <class Visit> void VisitSelectedTracks(MMDApp& app, Visit visit) {
    if (app.CameraMode()) {
        if (app.GlobalTrackSelected(GlobalTimelineTrack::Camera))
            visit(app.CameraKeys(), 0);
        if (app.GlobalTrackSelected(GlobalTimelineTrack::Light))
            visit(app.LightKeys(), 0);
        if (app.GlobalTrackSelected(GlobalTimelineTrack::SelfShadow))
            visit(app.ShadowKeys(), 0);
        if (app.GlobalTrackSelected(GlobalTimelineTrack::Gravity))
            visit(app.GravityKeys(), 0);
        for (int slot = 0; slot < mdl::kAccessorySlotCount; ++slot) {
            const auto* accessory = app.AccessorySlot(slot);
            if (accessory && accessory->rowSelected)
                visit(app.AccessoryKeys(slot), 0);
        }
        return;
    }

    const auto* model = app.SelectedModel();
    if (!model)
        return;
    if (model->displayKeyframesPresent)
        visit(model->displayKeys, 0);
    for (int i = 0; i < model->facialFrameCount; ++i) {
        const auto& row = model->displayFrames[i];
        if (row.selected)
            visit(model->morphKeys, row.targetIndex);
    }
    for (std::uint32_t bone = 0; bone < model->boneCount; ++bone)
        if (model->boneSelection[bone])
            visit(model->boneKeys, bone);
}

void ApplyKeyframe(MMDApp& app, std::uint32_t frame) {
    app.CurrentFrame() = static_cast<int>(frame);
    char text[16];
    sprintf_s(text, "%d", app.CurrentFrame());
    SetDlgItemTextA(app.MainWindow(), panel::kCurrentFrameEdit, text);
    RefreshAfterFrameApply(&app);
    PostViewRefresh(&app);
}

} // namespace

void JumpNextKeyframe(MMDApp* app) {
    constexpr std::uint32_t noNextFrame = 0xFFFFFFFAu;
    const std::uint32_t current = app->CurrentFrame();
    if (current >= noNextFrame)
        return;
    auto next = noNextFrame;
    VisitSelectedTracks(*app, [&](const auto* keys, std::uint32_t root) {
        if (!keys)
            return;
        const auto& key = keys[mdl::FindKeyAtOrAfter(keys, current + 1, root)];
        if (key.frame > current)
            next = std::min(next, key.frame);
    });
    if (next != noNextFrame)
        ApplyKeyframe(*app, next);
}

void JumpPrevKeyframe(MMDApp* app) {
    const std::uint32_t current = app->CurrentFrame();
    std::uint32_t previous = 0;
    VisitSelectedTracks(*app, [&](const auto* keys, std::uint32_t root) {
        if (!keys)
            return;
        const auto& key = keys[mdl::FindKeyAtOrAfter(keys, current, root)];
        const auto frame = key.frame < current ? key.frame : keys[key.previous].frame;
        if (frame < current)
            previous = std::max(previous, frame);
    });
    // Previous always applies frame zero if no earlier key was found.
    ApplyKeyframe(*app, previous);
}

} // namespace mikudancestudio
