#pragma once

#include "mikudancestudio/global_key_layout.hpp"

namespace mikudancestudio {

#if defined(_M_IX86)
// Built with x87 so the multiply and add use the calling thread's precision.
float InterpolateKeyValue(float start, float end, float amount);
#else
inline float InterpolateKeyValue(float start, float end, float amount) {
    const float delta = end - start;
#if defined(_M_X64)
    return delta * amount + start;
#else
    // x87 stores the delta as a float, then keeps the product for the addition.
    return static_cast<float>(static_cast<double>(delta) * amount + start);
#endif
}
#endif

inline void InterpolateLightKeys(const mdl::LightKey& left, const mdl::LightKey& right,
                                 float amount, float* direction, float* color) {
    for (int axis = 0; axis < 3; ++axis) {
        direction[axis] = InterpolateKeyValue(left.direction[axis], right.direction[axis], amount);
        color[axis] = InterpolateKeyValue(left.color[axis], right.color[axis], amount);
    }
}

} // namespace mikudancestudio
