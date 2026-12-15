#pragma once

#include <cstdint>

namespace mikudancestudio {

enum class InterpolationControlPoint : std::uint8_t {
    None,
    First,
    Second
};

struct CurvePoint {
    std::uint8_t x, y;
};

struct InterpolationCurve {
    CurvePoint first, second;

    bool operator!=(const InterpolationCurve& other) const {
        return first.x != other.first.x || first.y != other.first.y || second.x != other.second.x ||
               second.y != other.second.y;
    }
};

inline constexpr InterpolationCurve kLinearCurve{{20, 20}, {107, 107}};

// The clipboard can carry all six camera channels across a switch to model mode.
struct CurveClipboard {
    std::uint8_t x1[6], y1[6], x2[6], y2[6];

    bool HasCurve() const { return x1[0] < 128; }
};
static_assert(sizeof(CurveClipboard) == 24);

} // namespace mikudancestudio
