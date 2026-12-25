#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include "../app/image_capture.hpp"
#include "mikudancestudio/globals.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"

namespace mikudancestudio {

// 0x52EB80: "May recording be interrupted?" / 0x52EB9C: "Confirm recording interruption"
static const char kJpRecStopText[] =
    "\x98\x5e\x89\xe6\x82\xf0\x92\x86\x92\x66\x82\xb5\x82\xc4\x82\xe0"
    "\x82\xe6\x82\xa2\x82\xc5\x82\xb7\x82\xa9";
static const char kJpRecStopCaption[] = "\x98\x5e\x89\xe6\x92\x86\x92\x66\x8a\x6d\x94\x46";

LRESULT CALLBACK RecWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    MMDApp* app = g_Block;
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg != WM_CLOSE && msg != WM_KEYDOWN)
        return DefWindowProcA(hwnd, msg, wp, lp);
    if (msg == WM_KEYDOWN && wp != VK_ESCAPE)
        return 0;
    if (!app || hwnd != app->RecordingWindow())
        return 0;
    const int choice =
        MessageBoxA(hwnd, app->EnglishUI() ? "Do you want to stop recording?" : kJpRecStopText,
                    app->EnglishUI() ? "recording" : kJpRecStopCaption, MB_YESNO | MB_ICONQUESTION);
    if (choice == IDYES) {
        if (app->ImageCaptureActive())
            CancelImageCapture(*app);
        else
            FinishAviRecord(app);
    }
    return 0;
}

} // namespace mikudancestudio
