#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/panel_controls.hpp"

namespace mikudancestudio {

void ApplyFrameRangeScale(HWND hDlg);

INT_PTR CALLBACK FrameRangeDlgProc(HWND hDlg, UINT Msg, WPARAM wParam, LPARAM lParam) {
    (void)lParam;
    char text[256];

    if (Msg == WM_INITDIALOG) {
        MMDApp* app = g_Block;
        if (app->state.floatingWindow != 0)
            SetWindowPos(hDlg, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE);

        const HWND main = reinterpret_cast<HWND>(app->state.hwnd);
        GetWindowTextA(GetDlgItem(main, panel::kRangeStartEdit), text, 8);
        sprintf_s(text, 0x100, "%d", atol(text));
        SendMessageA(GetDlgItem(hDlg, panel::kScaleFromEdit), EM_REPLACESEL, 0,
                     reinterpret_cast<LPARAM>(text));
        GetWindowTextA(GetDlgItem(main, panel::kRangeStopEdit), text, 8);
        sprintf_s(text, 0x100, "%d", atol(text));
        SendMessageA(GetDlgItem(hDlg, panel::kScaleToEdit), EM_REPLACESEL, 0,
                     reinterpret_cast<LPARAM>(text));

        SendMessageA(GetDlgItem(hDlg, panel::kScaleRateEdit), EM_REPLACESEL, 0,
                     reinterpret_cast<LPARAM>("1.0"));
        SetFocus(GetDlgItem(hDlg, panel::kScaleRateEdit));
        SendMessageA(GetDlgItem(hDlg, panel::kScaleRateEdit), EM_SETSEL, 0, 3);
        SendMessageA(GetDlgItem(hDlg, panel::kScaleBoneCheckbox), BM_SETCHECK, 1, 0);
        SendMessageA(GetDlgItem(hDlg, panel::kScaleMorphCheckbox), BM_SETCHECK, 1, 0);
        SendMessageA(GetDlgItem(hDlg, panel::kScaleDispIkCheckbox), BM_SETCHECK, 1, 0);

        SetFocus(GetDlgItem(hDlg, panel::kScaleFromEdit));
        const HWND edit = GetDlgItem(hDlg, panel::kScaleFromEdit);
        SendMessageA(edit, EM_SETSEL, 0, GetWindowTextLengthA(edit));
        return 0;
    }
    if (Msg == WM_COMMAND) {
        if (LOWORD(wParam) == IDOK) {
            ApplyFrameRangeScale(hDlg);
            EndDialog(hDlg, IDOK);
        } else if (LOWORD(wParam) == IDCANCEL) {
            EndDialog(hDlg, IDCANCEL);
        }
    }
    return 0;
}

} // namespace mikudancestudio
