#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <cstdint>

#include "mikudancestudio/ported_funcs.hpp"

namespace mikudancestudio {

void FillPanelBottom(HDC dc, int left, int top, int right, int bottom, std::uint32_t color,
                     std::uint32_t color2, int mode) {
    if (color == color2) {
        HPEN pen = CreatePen(PS_SOLID, 1, color);
        HBRUSH brush = CreateSolidBrush(color);
        HGDIOBJ oldPen = SelectObject(dc, pen);
        HGDIOBJ oldBrush = SelectObject(dc, brush);
        Rectangle(dc, left, top, right, bottom);
        SelectObject(dc, oldPen);
        DeleteObject(pen);
        SelectObject(dc, oldBrush);
        DeleteObject(brush);
    } else {
        const auto corner = [](int x, int y, COLORREF value) {
            return TRIVERTEX{x, y, static_cast<COLOR16>(GetRValue(value) << 8),
                             static_cast<COLOR16>(GetGValue(value) << 8),
                             static_cast<COLOR16>(GetBValue(value) << 8), 0};
        };
        TRIVERTEX vtx[] = {corner(left, top, color), corner(right, bottom, color2)};
        GRADIENT_RECT mesh{0, 1};
        GradientFill(dc, vtx, 2, &mesh, 1,
                     (mode & 0xFF) != 0 ? GRADIENT_FILL_RECT_V : GRADIENT_FILL_RECT_H);
    }

    HPEN border = CreatePen(PS_SOLID, 1, 0);
    HGDIOBJ old = SelectObject(dc, border);
    MoveToEx(dc, left, top, nullptr);
    LineTo(dc, right, top);
    LineTo(dc, right, bottom);
    LineTo(dc, left, bottom);
    LineTo(dc, left, top);
    SelectObject(dc, old);
    DeleteObject(border);
}

} // namespace mikudancestudio
