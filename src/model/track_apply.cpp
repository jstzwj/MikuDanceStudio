#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <commctrl.h>

#include <cstdint>
#include <cstdio>
#include <cstring>

#include "mikudancestudio/accessory_layout.hpp"
#include "mikudancestudio/mmd_app.hpp"
#if defined(_M_IX86)
#include "mikudancestudio/mmd_math.hpp"
#endif
#include "mikudancestudio/panel_controls.hpp"
#include "../app/timeline_interpolation.hpp"
#include "../window/slider_position.hpp"
#include "global_key_track.hpp"

namespace mikudancestudio {
namespace {

// applies the record fields of the gravity track into the live cluster
void ApplyGravityRecord(MMDApp* app, const mdl::GravityKey& key) {
    app->GravityNoiseEnabled() = key.noiseEnabled;
    app->state.gravityNoise = static_cast<std::uint32_t>(key.noise);
    app->state.gravityMagnitude = key.acceleration;
    app->state.gravityX = key.direction[0];
    app->state.gravityY = key.direction[1];
    app->state.gravityZ = key.direction[2];
}

// physics-dialog mirror of the live cluster (0x4123F2..0x412820)
void RefreshPhysicsDialog(MMDApp* app) {
    HWND dlg = app->GravitySettingDialog();
    if (dlg == nullptr)
        return;
    char text[0x32];
    sprintf_s(text, 0x32, "%3.2f",
              app->state.gravityMagnitude); // 0x52BA08
    SetWindowTextA(GetDlgItem(dlg, panel::kGravityAccelEdit), text);
    sprintf_s(text, 0x32, "%3.2f", app->state.gravityX);
    SetWindowTextA(GetDlgItem(dlg, panel::kGravityDirXEdit), text);
    sprintf_s(text, 0x32, "%3.2f", app->state.gravityY);
    SetWindowTextA(GetDlgItem(dlg, panel::kGravityDirYEdit), text);
    sprintf_s(text, 0x32, "%3.2f", app->state.gravityZ);
    SetWindowTextA(GetDlgItem(dlg, panel::kGravityDirZEdit), text);
    SendMessageA(GetDlgItem(dlg, panel::kGravityDirXSlider), TBM_SETPOS, TRUE,
                 SliderPositionInHundredths(app->state.gravityX));
    SendMessageA(GetDlgItem(dlg, panel::kGravityDirYSlider), TBM_SETPOS, TRUE,
                 SliderPositionInHundredths(app->state.gravityY));
    SendMessageA(GetDlgItem(dlg, panel::kGravityDirZSlider), TBM_SETPOS, TRUE,
                 SliderPositionInHundredths(app->state.gravityZ));
    sprintf_s(text, 0x32, "%d", static_cast<int>(app->state.gravityNoise));
    SetWindowTextA(GetDlgItem(dlg, panel::kGravityNoiseEdit), text); // 0x52B9F4
    const BOOL mode = app->state.gravityNoiseEnabled != 0;
    SendMessageA(GetDlgItem(dlg, panel::kGravityNoiseCheckbox), BM_SETCHECK, mode, 0);
    EnableWindow(GetDlgItem(dlg, panel::kGravityNoiseEdit), mode); // 0x412B03
}

} // namespace

void ApplyGravityTrack(MMDApp* app) {
    const std::uint32_t frame = app->CurrentFrame();
    const auto* track = app->GravityKeys();
    if (!track)
        return;

    const auto& rec = track[mdl::FindKeyAtOrAfter(track, frame)];
    if (rec.frame <= frame) {
        ApplyGravityRecord(app, rec);
        RefreshPhysicsDialog(app);
        return;
    }

    // between keys: lerp against the previous record (0x412860..0x4128E0)
    const mdl::GravityKey& prev = track[rec.previous];
    app->GravityNoiseEnabled() = prev.noiseEnabled;
    const std::uint32_t elapsed = frame - prev.frame;
    const std::uint32_t duration = rec.frame - prev.frame;
    const auto delta = static_cast<std::int32_t>(static_cast<std::uint32_t>(rec.noise) -
                                                 static_cast<std::uint32_t>(prev.noise));
#if defined(_M_IX86)
    const float t = mmd_math::keyframeFraction(elapsed, duration);
    const int offset = mmd_math::gravityNoiseOffset(delta, t);
#else
    const float t = static_cast<float>(elapsed) / static_cast<float>(duration);
    const int offset = static_cast<int>(static_cast<float>(delta) * t);
#endif
    app->state.gravityNoise = static_cast<std::uint32_t>(prev.noise) + offset;
    app->state.gravityMagnitude = InterpolateKeyValue(prev.acceleration, rec.acceleration, t);
    app->state.gravityX = InterpolateKeyValue(prev.direction[0], rec.direction[0], t);
    app->state.gravityY = InterpolateKeyValue(prev.direction[1], rec.direction[1], t);
    app->state.gravityZ = InterpolateKeyValue(prev.direction[2], rec.direction[2], t);
    RefreshPhysicsDialog(app);
}

void ApplyAccessoryTrack(MMDApp* app, int slot) {
    if (!app || slot < 0 || slot >= mdl::kAccessorySlotCount)
        return;
    const auto* keys = app->AccessoryKeys(slot);
    auto* object = app->AccessorySlot(slot);
    if (!keys || !object)
        return;

    const std::uint32_t frame = app->CurrentFrame();
    const auto& right = keys[mdl::FindKeyAtOrAfter(keys, frame)];
    const auto& current = right.frame <= frame ? right : keys[right.previous];
    object->visible = current.visible;
    object->shadowEnabled = current.shadowEnabled;
    object->parentModel = current.parentModel;
    object->parentBone = current.parentBone;
    std::memcpy(object->rotation, current.rotation, sizeof object->rotation);
    std::memcpy(object->position, current.position, sizeof object->position);
    if (right.frame <= frame) {
        object->scale = right.scale;
        object->opacity = right.opacity;
        return;
    }

    // Only scale and opacity interpolate between accessory keys.
#if defined(_M_IX86)
    const float t = mmd_math::keyframeFraction(frame - current.frame, right.frame - current.frame);
#else
    const float t = static_cast<float>(static_cast<std::int32_t>(frame - current.frame)) /
                    static_cast<float>(static_cast<std::int32_t>(right.frame - current.frame));
#endif
    object->scale = InterpolateKeyValue(current.scale, right.scale, t);
    object->opacity = InterpolateKeyValue(current.opacity, right.opacity, t);
}

} // namespace mikudancestudio
