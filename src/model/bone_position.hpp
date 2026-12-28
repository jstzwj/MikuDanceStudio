#pragma once

#include "mikudancestudio/model.hpp"
#if defined(_M_IX86)
#include "mikudancestudio/mmd_math.hpp"
#endif

namespace mikudancestudio {

inline void BoneWorldPosition(float out[3], const mdl::BoneRecord& bone) {
    const auto* matrix = bone.matInit;
    const auto* rest = bone.position;
#if defined(_M_IX86)
    mmd_math::transformPoint(out, rest, matrix);
#else
    for (int i = 0; i < 3; ++i)
        out[i] = matrix[i] * rest[0] + matrix[4 + i] * rest[1] +
                 matrix[8 + i] * rest[2] + matrix[12 + i];
#endif
}

} // namespace mikudancestudio
