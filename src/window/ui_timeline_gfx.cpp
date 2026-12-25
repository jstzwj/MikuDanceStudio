#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"

namespace mikudancestudio {

void TimelineDrawTicks(int frameOffset, int width) {
    auto* audio = g_Block->Audio();
    if (!audio || !audio->timelineDC)
        return;
    const HDC strip = audio->timelineDC;
    const int right = width - 10;
    const auto oldPen = SelectObject(strip, GetStockObject(WHITE_PEN));
    const auto oldBrush = SelectObject(strip, GetStockObject(WHITE_BRUSH));
    Rectangle(strip, 0, 0, right, 50);

    const auto bars = CreatePen(PS_SOLID, 1, RGB(0, 0, 255));
    SelectObject(strip, bars);
    int column = 13 * frameOffset - 101;
    for (int x = 0; x < right; ++x, ++column) {
        if (column < 0 || column >= audio->waveformColumns)
            continue;
        MoveToEx(strip, x, static_cast<signed char>(audio->waveformMax[column]), nullptr);
        LineTo(strip, x, static_cast<signed char>(audio->waveformMin[column]));
    }
    SelectObject(strip, GetStockObject(BLACK_PEN));
    DeleteObject(bars);
    MoveToEx(strip, 0, 25, nullptr);
    LineTo(strip, right, 25);
    SelectObject(strip, oldPen);
    SelectObject(strip, oldBrush);
}

} // namespace mikudancestudio
