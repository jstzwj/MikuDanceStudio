#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <d3d9.h>

#include <cstdint>
#include <cstring>

#include "mikudancestudio/accessory_layout.hpp"
#include "../render/camera.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "timeline_interpolation.hpp"
#include "keyframe_time.hpp"
#include "../model/global_key_track.hpp"
#if defined(_M_IX86)
#include "mikudancestudio/mmd_math.hpp"
#endif

namespace mikudancestudio {
namespace {

using timeline::FrameTime;

float CameraEase(const mdl::CameraKey& key, int ch, float t) {
    const auto& interpolation = key.interpolation;
    if (interpolation[0][ch] == interpolation[1][ch] &&
        interpolation[2][ch] == interpolation[3][ch])
        return t;
#if defined(_M_IX86)
    const double x1 = static_cast<double>(static_cast<signed char>(interpolation[0][ch])) / 127.0;
    const double x2 = static_cast<double>(static_cast<signed char>(interpolation[2][ch])) / 127.0;
    float u = 0.5f, half = 0.25f;
    for (int i = 0; i < 12; ++i) {
        const float om = 1.0f - u;
        const double gx = om * 3.0 * u * u * x2 + om * (om * 3.0) * u * x1 + u * u * u;
        if (static_cast<float>(gx) == t)
            break;
        u = static_cast<float>(gx >= static_cast<double>(t) ? u - half : u + half);
        half *= 0.5f;
    }
    const float om = 1.0f - u;
    return static_cast<float>(
        3.0 * om * u * u * static_cast<double>(static_cast<signed char>(interpolation[3][ch])) /
            127.0 +
        om * (om * 3.0) * u * static_cast<double>(static_cast<signed char>(interpolation[1][ch])) /
            127.0 +
        u * u * u);
#else
    const float x1 = static_cast<float>(static_cast<signed char>(interpolation[0][ch])) / 127.0f;
    const float x2 = static_cast<float>(static_cast<signed char>(interpolation[2][ch])) / 127.0f;
    const float y1b = static_cast<float>(static_cast<signed char>(interpolation[1][ch]));
    const float y2b = static_cast<float>(static_cast<signed char>(interpolation[3][ch]));
    float u = 0.5f, half = 0.25f;
    for (int i = 0; i < 12; ++i) {
        const float v = 1.0f - u;
        const float v3 = v * 3.0f;
        const float gx = (v3 * v * u) * x1 + (v3 * u * u) * x2 + u * u * u;
        if (gx == t)
            break;
        u = gx >= t ? u - half : u + half;
        half *= 0.5f;
    }
    const float v = 1.0f - u;
    const float v3 = v * 3.0f;
    return (v3 * v * u) * y1b / 127.0f + (v3 * u * u) * y2b / 127.0f + u * u * u;
#endif
}

template <class Real>
void InterpolateCamera(MMDApp& app, const mdl::CameraKey& left, const mdl::CameraKey& right,
                       float t) {
    const auto blend = [](Real a, Real b, float amount) {
        return static_cast<float>(amount * (b - a) + a);
    };
    for (int axis = 0; axis < 3; ++axis)
        app.CameraPosition()[axis] =
            blend(left.eye[axis], right.eye[axis], CameraEase(right, axis, t));
    const float rotation = CameraEase(right, 3, t);
    for (int axis = 0; axis < 3; ++axis)
        app.CameraRotation()[axis] = blend(left.target[axis], right.target[axis], rotation);
    app.CameraDistance() = blend(left.distance, right.distance, CameraEase(right, 4, t));
    app.CameraFov() =
        blend(static_cast<Real>(left.fov), static_cast<Real>(right.fov), CameraEase(right, 5, t));
}

void ApplyCamera(MMDApp& app, const mdl::CameraKey& key, FrameTime frame, bool seek) {
    const bool between = frame < static_cast<FrameTime>(key.frame);
    const auto& left = between ? app.CameraKeys()[key.previous] : key;
    // Adjacent camera keys are a cut even on a fractional playback tick.
    if (!between || key.frame == left.frame + 1) {
        std::memcpy(app.CameraPosition(), left.eye, sizeof(left.eye));
        std::memcpy(app.CameraRotation(), left.target, sizeof(left.target));
        app.CameraDistance() = left.distance;
        app.CameraFov() = static_cast<float>(left.fov);
    } else if (seek) {
        const float t = static_cast<float>(static_cast<double>(app.CurrentFrame() - left.frame) /
                                           (key.frame - left.frame));
        InterpolateCamera<double>(app, left, key, t);
    } else {
        const float t = (static_cast<float>(frame) - static_cast<float>(left.frame)) /
                        static_cast<float>(key.frame - left.frame);
        InterpolateCamera<float>(app, left, key, t);
    }
    app.CameraPerspective() = left.perspective;
    app.ViewOffsetX() = app.ViewOffsetY() = 0;
    if (seek && left.parentModel != app.CameraParentModel())
        RefillBoneRegisterCombo(&app, left.parentModel);
    app.CameraParentModel() = left.parentModel;
    app.CameraParentBone() = left.parentBone;
    ApplyCameraProjection(app);
}

void ApplyLight(MMDApp& app, const mdl::LightKey& key, FrameTime frame) {
    if (frame < static_cast<FrameTime>(key.frame)) {
        const auto& left = app.LightKeys()[key.previous];
        InterpolateLightKeys(left, key, timeline::Fraction(frame, left.frame, key.frame),
                             app.LightDirection(), app.LightColor());
    } else {
        std::memcpy(app.LightDirection(), key.direction, sizeof(key.direction));
        std::memcpy(app.LightColor(), key.color, sizeof(key.color));
    }
    app.ApplyTimelineLightState();
    if (auto* renderer = app.Renderer(); renderer && renderer->device)
        renderer->device->SetLight(0, &app.SceneLight());
}

void ApplyGravity(MMDApp& app, const mdl::GravityKey& key, FrameTime frame) {
    if (frame >= static_cast<FrameTime>(key.frame)) {
        app.GravityNoiseEnabled() = key.noiseEnabled;
        app.GravityNoise() = key.noise;
        app.GravityMagnitude() = key.acceleration;
        std::memcpy(app.GravityDirection(), key.direction, sizeof(key.direction));
        return;
    }
    const auto& left = app.GravityKeys()[key.previous];
    const float t = timeline::Fraction(frame, left.frame, key.frame);
    app.GravityNoiseEnabled() = left.noiseEnabled;
    app.GravityNoise() =
        left.noise + static_cast<int>(static_cast<float>(key.noise - left.noise) * t);
    app.GravityMagnitude() = InterpolateKeyValue(left.acceleration, key.acceleration, t);
    for (int axis = 0; axis < 3; ++axis)
        app.GravityDirection()[axis] =
            InterpolateKeyValue(left.direction[axis], key.direction[axis], t);
}

float AccessoryFraction(std::uint32_t frame, std::uint32_t first, std::uint32_t last) {
#if defined(_M_IX86)
    return mmd_math::keyframeFraction(frame - first, last - first);
#else
    return static_cast<float>(frame - first) / static_cast<float>(last - first);
#endif
}

float AccessoryFraction(FrameTime frame, std::uint32_t first, std::uint32_t last) {
    return timeline::Fraction(frame, first, last);
}

template <class Time>
void ApplyAccessory(mdl::AccessoryRecord& accessory, const mdl::AccessoryKey* keys,
                    std::uint32_t index, Time frame) {
    const auto& right = keys[index];
    const bool between = frame < static_cast<Time>(right.frame);
    const auto& left = between ? keys[right.previous] : right;

    // The entire attachment and pose change together at the next key.
    accessory.visible = left.visible;
    accessory.shadowEnabled = left.shadowEnabled;
    accessory.parentModel = left.parentModel;
    accessory.parentBone = left.parentBone;
    std::memcpy(accessory.rotation, left.rotation, sizeof(left.rotation));
    std::memcpy(accessory.position, left.position, sizeof(left.position));
    if (between) {
        const float t = AccessoryFraction(frame, left.frame, right.frame);
        accessory.scale = InterpolateKeyValue(left.scale, right.scale, t);
        accessory.opacity = InterpolateKeyValue(left.opacity, right.opacity, t);
    } else {
        accessory.scale = left.scale;
        accessory.opacity = left.opacity;
    }
}

template <class Key>
bool SampleTrack(const Key* keys, std::uint32_t& cursor, std::uint8_t& active, FrameTime frame,
                 bool start) {
    if (start)
        cursor = 0;
    else if (!active)
        return false;
    active = keys && timeline::AdvanceTrack(keys, cursor, frame);
    // At startup only tracks that have already ended publish their values.
    return keys && (!start || !active);
}

void UpdateSceneTracks(MMDApp& app, FrameTime frame, bool start) {
    if (app.CameraMode() || app.state.followCameraEnabled) {
        if (start)
            app.ViewOffsetX() = app.ViewOffsetY() = 0;
        if (SampleTrack(app.CameraKeys(), app.CameraTrackCursor(), app.CameraTrackActive(), frame,
                        start))
            ApplyCamera(app, app.CameraKeys()[app.CameraTrackCursor()], frame, false);
        if (SampleTrack(app.LightKeys(), app.LightTrackCursor(), app.LightTrackActive(), frame,
                        start))
            ApplyLight(app, app.LightKeys()[app.LightTrackCursor()], frame);
        if (SampleTrack(app.ShadowKeys(), app.ShadowTrackCursor(), app.ShadowTrackActive(), frame,
                        start)) {
            const auto& key = app.ShadowKeys()[app.ShadowTrackCursor()];
            const auto& held =
                frame < static_cast<FrameTime>(key.frame) ? app.ShadowKeys()[key.previous] : key;
            app.SelfShadowMode() = static_cast<std::int8_t>(held.mode);
            app.ShadowDistance() = held.distance;
        }
        if (SampleTrack(app.GravityKeys(), app.GravityTrackCursor(), app.GravityTrackActive(),
                        frame, start))
            ApplyGravity(app, app.GravityKeys()[app.GravityTrackCursor()], frame);
    }

    for (int i = 0; i < mdl::kAccessorySlotCount; ++i) {
        auto& active = app.AccessoryTrackActive(i);
        if (!start && !active)
            continue;
        auto* accessory = app.AccessorySlot(i);
        if (!accessory || !app.AccessoryKeys(i)) {
            active = 0;
            if (!start)
                app.AccessoryTrackCursor(i) = 0;
            continue;
        }
        auto& index = app.AccessoryTrackCursor(i);
        if (SampleTrack(app.AccessoryKeys(i), index, active, frame, start))
            ApplyAccessory(*accessory, app.AccessoryKeys(i), index, frame);
    }
}

} // namespace

void ApplyAccessoryTrack(MMDApp* app, int slot) {
    if (!app || slot < 0 || slot >= mdl::kAccessorySlotCount)
        return;
    const auto* keys = app->AccessoryKeys(slot);
    auto* object = app->AccessorySlot(slot);
    if (!keys || !object)
        return;
    const std::uint32_t frame = app->CurrentFrame();
    ApplyAccessory(*object, keys, mdl::FindKeyAtOrAfter(keys, frame), frame);
}

void ReloadModels(MMDApp* app) {
    if (!app || !app->CameraKeys())
        return;
    std::uint32_t index = 0;
    const auto frame = static_cast<std::uint32_t>(app->CurrentFrame());
    timeline::AdvanceTrack(app->CameraKeys(), index, frame);
    ApplyCamera(*app, app->CameraKeys()[index], static_cast<FrameTime>(frame), true);
}

void InitializeSceneTracks(MMDApp& app) {
    const float frame = app.PlaybackCursorSeconds() * 30.0f;
    UpdateSceneTracks(app, frame, true);
}

void PlaybackPoseAdvance(MMDApp* app, int advance) {
    const float cursor = app->PlaybackCursorSeconds();
    for (auto* model : app->state.modelSlots)
        if (model)
            AdvanceModelKeyframes(model, cursor, app->PlaybackPhysicsMode());

    // Physics catch-up evaluates models on every substep and the scene once at the target.
    if (!advance)
        UpdateSceneTracks(*app, timeline::PlaybackFrame(cursor), false);
}

} // namespace mikudancestudio
