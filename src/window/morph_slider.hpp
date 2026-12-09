#pragma once

namespace mikudancestudio {

inline int MorphSliderPosition(float weight) {
#if defined(_M_X64)
    return static_cast<int>(weight * 100.0f);
#else
    return static_cast<int>(weight * 100.0);
#endif
}

} // namespace mikudancestudio
