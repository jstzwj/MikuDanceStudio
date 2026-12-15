#pragma once

#include <cstdint>
#include <iterator>

#include "interpolation_curve.hpp"

namespace mikudancestudio::mdl {

// A search past the last frame stops on the tail, where a new key can be appended.
template <typename Key>
std::uint32_t FindKeyAtOrAfter(const Key* keys, std::uint32_t frame, std::uint32_t index = 0) {
    while (keys[index].frame < frame && keys[index].next != 0)
        index = keys[index].next;
    return index;
}

inline void ResetCameraInterpolation(CameraKey& key) {
    for (std::size_t channel = 0; channel < std::size(key.interpolation[0]); ++channel)
        CurveAt(key, channel).Set(kLinearCurve);
}

} // namespace mikudancestudio::mdl
