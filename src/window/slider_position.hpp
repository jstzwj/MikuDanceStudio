#pragma once

namespace mikudancestudio {

inline int SliderPositionInHundredths(float value) {
#if defined(_M_X64)
    return static_cast<int>(value * 100.0f);
#else
    return static_cast<int>(value * 100.0);
#endif
}

} // namespace mikudancestudio
