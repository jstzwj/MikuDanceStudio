#pragma once

#include "mikudancestudio/screen_vertex.hpp"

namespace mikudancestudio {

// The x64 build uses single precision SSE. The x86 build retains x87
// intermediates until the scale and vertex coordinates are stored.
#ifdef _WIN64
using BackgroundScalar = float;
#else
using BackgroundScalar = double;
#endif
inline constexpr BackgroundScalar kBackgroundScale = 1.2f;

inline void WriteBackgroundQuad(TexturedScreenVertex* vertices, double left, double top,
                                double right, double bottom) {
    WriteScreenQuad(vertices, static_cast<float>(left), static_cast<float>(top),
                    static_cast<float>(right), static_cast<float>(bottom),
                    0.0f, 0.0f, 1.0f, 1.0f, 0xFFFFFFFFu);
}

} // namespace mikudancestudio
