#pragma once

#include <cstdint>
#include <iterator>

#include "mikudancestudio/global_key_layout.hpp"

namespace mikudancestudio::mdl {

// A search past the last frame stops on the tail, where a new key can be appended.
template <typename Key> std::uint32_t FindKeyAtOrAfter(const Key* keys, std::uint32_t frame) {
    std::uint32_t index = 0;
    while (keys[index].frame < frame && keys[index].next != 0)
        index = keys[index].next;
    return index;
}

inline void ResetCameraCurveChannel(CameraKey& key, std::size_t channel) {
    key.interpolation[0][channel] = 20;
    key.interpolation[1][channel] = 20;
    key.interpolation[2][channel] = 107;
    key.interpolation[3][channel] = 107;
}

inline void ResetCameraInterpolation(CameraKey& key) {
    for (std::size_t channel = 0; channel < std::size(key.interpolation[0]); ++channel)
        ResetCameraCurveChannel(key, channel);
}

} // namespace mikudancestudio::mdl
