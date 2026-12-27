#pragma once

#include <cstring>

namespace mikudancestudio::mdl {

// Key slots and clipboard records share values, but have different layouts.
// The caller owns frame offsets, links, selection and the accessory slot.
template <class To, class From> void CopyCameraValues(To& to, const From& from) {
    to.distance = from.distance;
    std::memcpy(to.eye, from.eye, sizeof to.eye);
    std::memcpy(to.target, from.target, sizeof to.target);
    static_assert(sizeof to.interpolation == sizeof from.interpolation);
    std::memcpy(to.interpolation, from.interpolation, sizeof to.interpolation);
    to.perspective = from.perspective;
    to.fov = from.fov;
    to.parentModel = from.parentModel;
    to.parentBone = from.parentBone;
}

template <class To, class From> void CopyLightValues(To& to, const From& from) {
    std::memcpy(to.direction, from.direction, sizeof to.direction);
    std::memcpy(to.color, from.color, sizeof to.color);
}

template <class To, class From> void CopyShadowValues(To& to, const From& from) {
    to.mode = from.mode;
    to.distance = from.distance;
}

template <class To, class From> void CopyGravityValues(To& to, const From& from) {
    to.acceleration = from.acceleration;
    std::memcpy(to.direction, from.direction, sizeof to.direction);
    to.noise = from.noise;
    to.noiseEnabled = from.noiseEnabled;
}

template <class To, class From> void CopyAccessoryValues(To& to, const From& from) {
    to.visible = from.visible;
    to.shadowEnabled = from.shadowEnabled;
    to.parentModel = from.parentModel;
    to.parentBone = from.parentBone;
    std::memcpy(to.position, from.position, sizeof to.position);
    std::memcpy(to.rotation, from.rotation, sizeof to.rotation);
    to.scale = from.scale;
    to.opacity = from.opacity;
}

} // namespace mikudancestudio::mdl
