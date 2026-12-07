#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <cstddef>

#include "mikudancestudio/font_names.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "mikudancestudio/ported_funcs.hpp"

namespace mikudancestudio {

void CreateUiFont(MMDApp* app, HWND) {
    NONCLIENTMETRICSA metrics{};
    // The 32-bit MMD uses the pre-Vista layout, which ends before iPaddedBorderWidth.
    metrics.cbSize =
        sizeof(void*) == 4 ? offsetof(NONCLIENTMETRICSA, iPaddedBorderWidth) : sizeof(metrics);
    if (SystemParametersInfoA(SPI_GETNONCLIENTMETRICS, metrics.cbSize, &metrics, 0))
        app->state.messageFont = metrics.lfMessageFont;

    const bool english = app->EnglishUI() != 0;
    app->state.hFontUI =
        CreateFontA(english ? 13 : 12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, SHIFTJIS_CHARSET,
                    OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, PROOF_QUALITY, FIXED_PITCH | FF_MODERN,
                    english ? "Tahoma" : kMsPGothicSjis);
}

void ApplyUiFontToControl(MMDApp* app, HWND control, int id) {
    // Original sends WM_SETFONT immediately after each creation site.  The
    // frame edit and its six navigation buttons retain their class default.
    switch (id) {
    case panel::kCurrentFrameEdit:
    case panel::kPreviousFrameButton:
    case panel::kNextFrameButton:
    case panel::kNextKeyframeButton:
    case panel::kPreviousKeyframeButton:
    case panel::kFirstFrameButton:
    case panel::kLastFrameButton:
        return;
    default:
        break;
    }
    if (control != nullptr)
        SendMessageA(control, WM_SETFONT, reinterpret_cast<WPARAM>(app->state.hFontUI), TRUE);
}

} // namespace mikudancestudio
