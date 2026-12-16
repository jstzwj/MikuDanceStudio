#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include "mikudancestudio/globals.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"

namespace mikudancestudio {

// 0x52EB80: "May recording be interrupted?" / 0x52EB9C: "Confirm recording interruption"
static const char kJpRecStopText[] =
    "\x98\x5e\x89\xe6\x82\xf0\x92\x86\x92\x66\x82\xb5\x82\xc4\x82\xe0"
    "\x82\xe6\x82\xa2\x82\xc5\x82\xb7\x82\xa9";
static const char kJpRecStopCaption[] = "\x98\x5e\x89\xe6\x92\x86\x92\x66\x8a\x6d\x94\x46";

// ---------------------------------------------------------------------------
// VA 0x00479DA0 - RecWndProc: the fullscreen-recording overlay window's
// procedure.  WM_PAINT = bare Begin/EndPaint; WM_CLOSE and WM_KEYDOWN
// (only VK_ESCAPE) ask for confirmation (MB_ICONWARNING|YESNO = 0x24, JP
// or EN text by the app English flag, global app at 0x54593C) and run the
// recording epilogue 0x464A00 on IDYES; everything else DefWindowProc.
// ---------------------------------------------------------------------------
LRESULT CALLBACK RecWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    MMDApp* app = g_Block;
    if (msg == WM_PAINT) { // 0x479DBC
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg != WM_CLOSE && msg != WM_KEYDOWN) // 0x479DD0
        return DefWindowProcA(hwnd, msg, wp, lp);
    if (msg == WM_KEYDOWN && wp != 27 /*VK_ESCAPE*/)
        return 0;
    const bool english = app != nullptr && app->EnglishUI(); // 0xA0B4C
    const int choice =
        english
            ? MessageBoxA(hwnd, "Do you want to stop recording?", "recording", 0x24u)
            : MessageBoxA(hwnd, kJpRecStopText, kJpRecStopCaption, (MB_YESNO | MB_ICONQUESTION));
    if (choice == 6 /*IDYES*/) {
        FinishAviRecord(app); // 0x464A00
        return 0;
    }
    return 0;
}

} // namespace mikudancestudio
