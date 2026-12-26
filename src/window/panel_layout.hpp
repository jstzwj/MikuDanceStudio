#pragma once

#include <Windows.h>

namespace mikudancestudio {
class MMDApp;

void LayoutViewportPanels(MMDApp* app);

inline void RefreshVisibleControls(HWND parent, int first, int last) {
    for (int id = first; id <= last; ++id) {
        const HWND control = GetDlgItem(parent, id);
        if (IsWindowVisible(control)) {
            ShowWindow(control, SW_HIDE);
            ShowWindow(control, SW_SHOW);
        }
    }
}

} // namespace mikudancestudio
