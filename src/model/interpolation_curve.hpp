#pragma once

#include "mikudancestudio/bone_key_layout.hpp"
#include "mikudancestudio/global_key_layout.hpp"
#include "mikudancestudio/interpolation.hpp"

#include <cstddef>

namespace mikudancestudio::mdl {

// The four coordinates of a channel live in separate rows in both key formats.
struct CurveChannel {
    std::uint8_t &x1, &y1, &x2, &y2;

    InterpolationCurve Read() const { return {{x1, y1}, {x2, y2}}; }
    void SetFirst(CurvePoint point) {
        x1 = point.x;
        y1 = point.y;
    }
    void SetSecond(CurvePoint point) {
        x2 = point.x;
        y2 = point.y;
    }
    void Set(InterpolationCurve curve) {
        SetFirst(curve.first);
        SetSecond(curve.second);
    }
};

inline CurveChannel CurveAt(BoneKey& key, std::size_t channel) {
    auto& p = key.interpolation;
    return {p[channel], p[4 + channel], p[8 + channel], p[12 + channel]};
}

inline CurveChannel CurveAt(CameraKey& key, std::size_t channel) {
    auto& p = key.interpolation;
    return {p[0][channel], p[1][channel], p[2][channel], p[3][channel]};
}

inline CurveChannel CurveAt(CurveClipboard& clipboard, std::size_t channel) {
    return {clipboard.x1[channel], clipboard.y1[channel], clipboard.x2[channel],
            clipboard.y2[channel]};
}

inline void ResetBoneInterpolation(BoneKey& key) {
    for (int lane = 0; lane < 4; ++lane)
        CurveAt(key, lane).Set(kLinearCurve);
}

} // namespace mikudancestudio::mdl
