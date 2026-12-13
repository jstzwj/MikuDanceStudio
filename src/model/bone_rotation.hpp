#pragma once

#include <cfloat>
#include <cmath>

#include "mikudancestudio/d3dx_api.hpp"

namespace mikudancestudio::bone_rotation {

// The percentage and fractional grants have different rounding points.
enum class GrantUnit {
    Fraction,
    Percent
};

inline D3DXQUATERNION ScaledRotation(D3DXQUATERNION source, float rate, GrantUnit unit) {
    if (source.w <= 1.0f) {
        if (source.w < -1.0f)
            source.w = -1.0f;
    } else {
        source.w = 1.0f;
    }
    float angle = std::acos(source.w);
    if (source.w < 0.0f)
        angle -= 3.14f;
    const float length = std::sqrt(source.x * source.x + source.y * source.y + source.z * source.z);
    if (angle == 0.0f || length < FLT_EPSILON)
        return {0, 0, 0, 1};

    float scaled;
    if (unit == GrantUnit::Percent) {
#if defined(_M_IX86)
        // x87 rounds the percentage only after division.
        scaled = static_cast<float>(static_cast<double>(rate) * angle / 100.0);
#else
        scaled = (rate * angle) / 100.0f;
#endif
    } else {
        scaled = angle * rate;
    }
    const float scale = std::sin(scaled) / length;
    return {source.x * scale, source.y * scale, source.z * scale, std::cos(scaled)};
}

inline D3DXQUATERNION RotationProduct(const D3DXQUATERNION& left, const D3DXQUATERNION& right) {
    D3DXQUATERNION result;
    D3DXQuaternionMultiply(&result, &left, &right);
    return result;
}

inline D3DXQUATERNION LoadRotation(const float source[4]) {
    return {source[0], source[1], source[2], source[3]};
}

inline void StoreRotation(float dest[4], const D3DXQUATERNION& rotation) {
    dest[0] = rotation.x;
    dest[1] = rotation.y;
    dest[2] = rotation.z;
    dest[3] = rotation.w;
}

} // namespace mikudancestudio::bone_rotation
