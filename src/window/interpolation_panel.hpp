#pragma once

#include <Windows.h>

namespace mikudancestudio {

class MMDApp;

inline constexpr int kCurvePanelSize = 128;

inline constexpr RECT CurvePanelRect(int bottom) {
    constexpr int inset = 8;
    const int base = bottom - inset;
    return {inset, base - (kCurvePanelSize - 1), inset + kCurvePanelSize, base + 1};
}

enum class CurveSource {
    Clipboard,
    Linear
};

void BeginInterpolationDrag(MMDApp& app, int x, int y, int bottom);
void CopyInterpolationCurve(MMDApp& app);
void ApplyInterpolationCurve(MMDApp& app, CurveSource source);

} // namespace mikudancestudio
