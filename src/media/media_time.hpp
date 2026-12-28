#pragma once

#include <cstdint>
#if defined(_M_IX86)
#include "mikudancestudio/mmd_math.hpp"
#endif

namespace mikudancestudio {

// AVI stream seeks use milliseconds. DirectShow stream control uses 100 ns ticks.
inline std::int64_t MediaTicks(float seconds, int ticksPerSecond) {
#if defined(_M_IX86)
    return mmd_math::mediaTicks(seconds, ticksPerSecond);
#else
    return static_cast<std::int64_t>(seconds * static_cast<float>(ticksPerSecond));
#endif
}

} // namespace mikudancestudio
