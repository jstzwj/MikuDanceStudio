#pragma once

#include <Windows.h>
#include "mikudancestudio/panel_controls.hpp"

namespace mikudancestudio::panel {

// Each list reserves row zero. Selection depends on the current edit context.
inline void ResetModelSelectors(HWND window, bool english) {
    const auto reset = [&](int id, const char* en, const wchar_t* jp) {
        HWND combo = GetDlgItem(window, id);
        SendMessageA(combo, CB_RESETCONTENT, 0, 0);
        if (english)
            SendMessageA(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(en));
        else
            SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(jp));
    };
    reset(kMainComboModel, "camera/light/accessory", L"ｶﾒﾗ･照明･ｱｸｾｻﾘ");
    reset(kMainComboGround, "ground", L"地面");
    reset(kMainComboNormal, "non", L"なし");
}

} // namespace mikudancestudio::panel
