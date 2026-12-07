#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "mikudancestudio/ported_funcs.hpp"

#include <cstddef>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <memory>

namespace {
using namespace mikudancestudio;

bool CheckControlFont(bool english) {
    auto app = std::make_unique<MMDApp>();
    app->EnglishUI() = english;
    CreateUiFont(app.get(), HWND_MESSAGE);
    HWND button = CreateWindowExW(0, L"BUTTON", L"Undo", WS_CHILD, 0, 0, 60, 18, HWND_MESSAGE,
                                  nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!button) {
        DeleteObject(app->state.hFontUI);
        return false;
    }
    ApplyUiFontToControl(app.get(), button, panel::kUndoButton);
    HFONT selected = reinterpret_cast<HFONT>(SendMessageW(button, WM_GETFONT, 0, 0));

    LOGFONTA expected{};
    expected.lfHeight = english ? 13 : 12;
    expected.lfWeight = FW_NORMAL;
    expected.lfCharSet = SHIFTJIS_CHARSET;
    expected.lfQuality = PROOF_QUALITY;
    expected.lfPitchAndFamily = FIXED_PITCH | FF_MODERN;
    const int encoded = WideCharToMultiByte(932, 0, english ? L"Tahoma" : L"ＭＳ Ｐゴシック", -1,
                                            expected.lfFaceName, LF_FACESIZE, nullptr, nullptr);
    HFONT reference = CreateFontIndirectA(&expected);
    LOGFONTW actualFont{}, referenceFont{};
    const bool buttonMatches =
        encoded && selected && selected == app->state.hFontUI &&
        GetObjectW(selected, sizeof actualFont, &actualFont) == sizeof actualFont &&
        GetObjectW(reference, sizeof referenceFont, &referenceFont) == sizeof referenceFont &&
        std::memcmp(&actualFont, &referenceFont, offsetof(LOGFONTW, lfFaceName)) == 0 &&
        std::wcscmp(actualFont.lfFaceName, referenceFont.lfFaceName) == 0;

    NONCLIENTMETRICSA metrics{};
    metrics.cbSize = sizeof(void*) == 4 ? 0x154 : 0x158;
    const bool messageFontMatches =
        SystemParametersInfoA(SPI_GETNONCLIENTMETRICS, metrics.cbSize, &metrics, 0) &&
        std::memcmp(&app->state.messageFont, &metrics.lfMessageFont, sizeof(LOGFONTA)) == 0;

    DestroyWindow(button);
    DeleteObject(reference);
    DeleteObject(app->state.hFontUI);
    if (!buttonMatches || !messageFontMatches)
        std::fprintf(stderr, "%s: button font %s, system message font %s\n",
                     english ? "English" : "Japanese", buttonMatches ? "matched" : "differed",
                     messageFontMatches ? "matched" : "differed");
    return buttonMatches && messageFontMatches;
}
} // namespace

int main() {
    const bool english = CheckControlFont(true);
    const bool japanese = CheckControlFont(false);
    return english && japanese ? 0 : 1;
}
