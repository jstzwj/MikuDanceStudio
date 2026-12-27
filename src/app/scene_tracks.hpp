#pragma once

#include "keyframe_time.hpp"
#include "timeline_interpolation.hpp"
#include "mikudancestudio/mmd_app.hpp"
#if defined(_M_IX86)
#include "mikudancestudio/mmd_math.hpp"
#endif

#include <cstring>

namespace mikudancestudio::timeline {

// A seek starts with an integer frame difference. Playback retains its subframe.
inline float SceneFraction(std::uint32_t frame, std::uint32_t first, std::uint32_t last) {
#if defined(_M_IX86)
    return mmd_math::keyframeFraction(frame - first, last - first);
#else
    return Fraction(frame, first, last);
#endif
}

inline float SceneFraction(FrameTime frame, std::uint32_t first, std::uint32_t last) {
    return Fraction(frame, first, last);
}

template <class Time> void ApplyLight(MMDApp& app, const mdl::LightKey& key, Time frame) {
    if (frame < static_cast<Time>(key.frame)) {
        const auto& left = app.LightKeys()[key.previous];
        const auto t = SceneFraction(frame, left.frame, key.frame);
        InterpolateLightKeys(left, key, t, app.LightDirection(), app.LightColor());
    } else {
        std::memcpy(app.LightDirection(), key.direction, sizeof key.direction);
        std::memcpy(app.LightColor(), key.color, sizeof key.color);
    }
    app.ApplyTimelineLightState();
    if (auto* renderer = app.Renderer(); renderer && renderer->device)
        renderer->device->SetLight(0, &app.SceneLight());
}

template <class Time> void ApplySelfShadow(MMDApp& app, const mdl::SelfShadowKey& key, Time frame) {
    const auto& held = frame < static_cast<Time>(key.frame) ? app.ShadowKeys()[key.previous] : key;
    app.SelfShadowMode() = static_cast<std::int8_t>(held.mode);
    app.ShadowDistance() = held.distance;
}

inline int GravityNoiseOffset(int delta, float amount) {
#if defined(_M_IX86)
    return mmd_math::gravityNoiseOffset(delta, amount);
#else
    return static_cast<int>(static_cast<float>(delta) * amount);
#endif
}

template <class Time> void ApplyGravity(MMDApp& app, const mdl::GravityKey& key, Time frame) {
    if (frame >= static_cast<Time>(key.frame)) {
        app.GravityNoiseEnabled() = key.noiseEnabled;
        app.GravityNoise() = key.noise;
        app.GravityMagnitude() = key.acceleration;
        std::memcpy(app.GravityDirection(), key.direction, sizeof key.direction);
        return;
    }

    const auto& left = app.GravityKeys()[key.previous];
    const float t = SceneFraction(frame, left.frame, key.frame);
    app.GravityNoiseEnabled() = left.noiseEnabled;
    // Truncate the signed increment before adding it to the left key.
    const auto delta =
        static_cast<std::uint32_t>(key.noise) - static_cast<std::uint32_t>(left.noise);
    const auto offset = GravityNoiseOffset(static_cast<std::int32_t>(delta), t);
    app.state.gravityNoise = static_cast<std::uint32_t>(left.noise) + offset;
    app.GravityMagnitude() = InterpolateKeyValue(left.acceleration, key.acceleration, t);
    for (int axis = 0; axis < 3; ++axis)
        app.GravityDirection()[axis] =
            InterpolateKeyValue(left.direction[axis], key.direction[axis], t);
}

} // namespace mikudancestudio::timeline
