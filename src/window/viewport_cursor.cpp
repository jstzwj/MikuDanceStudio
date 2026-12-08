#include "../app/pump_input.hpp"

namespace mikudancestudio {

void SetClientCursorPosition(HWND window, POINT point) {
    ClientToScreen(window, &point);
    SetCursorPos(point.x, point.y);
}

} // namespace mikudancestudio
