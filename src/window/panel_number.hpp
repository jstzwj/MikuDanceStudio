#pragma once

#include <cmath>

namespace mikudancestudio {

// VC9 prints decimal ties away from zero. Move a fractional value one
// double ULP toward that side so printf sees the same tie on either CPU.
inline double PanelDecimal(double value) {
    if (value == std::trunc(value))
        return value;
    return std::nextafter(value, std::copysign(HUGE_VAL, value));
}

} // namespace mikudancestudio
