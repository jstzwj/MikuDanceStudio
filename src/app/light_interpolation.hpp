#pragma once

#include "mikudancestudio/global_key_layout.hpp"

namespace mikudancestudio {

inline void InterpolateLightKeys(const mdl::LightKey& left, const mdl::LightKey& right,
                                 float amount, float* direction, float* color) {
    const auto interpolate = [amount](float start, float end) {
        const float delta = end - start;
#if defined(_M_X64)
        return delta * amount + start;
#else
        // x87 stores the delta as a float, then keeps the product for the addition.
        return static_cast<float>(static_cast<double>(delta) * amount + start);
#endif
    };
    for (int axis = 0; axis < 3; ++axis) {
        direction[axis] = interpolate(left.direction[axis], right.direction[axis]);
        color[axis] = interpolate(left.color[axis], right.color[axis]);
    }
}

} // namespace mikudancestudio
