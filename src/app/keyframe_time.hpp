#pragma once

#include <cstdint>

namespace mikudancestudio::timeline {

#if defined(_M_IX86)
using FrameTime = double;
#else
using FrameTime = float;
#endif

// Only round the upper half of each thousandth. Smaller fractions survive playback.
inline FrameTime PlaybackFrame(float seconds) {
    const float frame = seconds * 30.0f;
    const float scaled = frame * 1000.0f;
    const auto whole = static_cast<std::int64_t>(scaled);
    if (static_cast<FrameTime>(scaled) - static_cast<FrameTime>(whole) < 0.5f)
        return frame;
    return static_cast<float>(static_cast<FrameTime>(whole + 1) / 1000.0f);
}

// The last key stays active until the cursor moves past it.
template <class Key, class Time>
bool AdvanceTrack(const Key* keys, std::uint32_t& cursor, Time frame) {
    while (static_cast<Time>(keys[cursor].frame) < frame) {
        const auto next = keys[cursor].next;
        if (!next)
            return false;
        cursor = next;
    }
    return true;
}

inline float Fraction(FrameTime frame, std::uint32_t first, std::uint32_t last) {
    return static_cast<float>((frame - static_cast<FrameTime>(first)) /
                              static_cast<FrameTime>(last - first));
}

inline float Fraction(std::uint32_t frame, std::uint32_t first, std::uint32_t last) {
    return static_cast<float>(static_cast<FrameTime>(frame - first) /
                              static_cast<FrameTime>(last - first));
}

} // namespace mikudancestudio::timeline
