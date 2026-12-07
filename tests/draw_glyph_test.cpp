#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <vector>

namespace {
void Check(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
} // namespace

#include "original_physics_module.hpp"

namespace {
using namespace mikudancestudio;

struct Sample {
    LOGFONTW font{};
    int width;
    std::vector<DWORD> pixels;
};

int CALLBACK ReadFont(HDC, HANDLETABLE*, const ENHMETARECORD* record, int, LPARAM context) {
    if (record->iType == EMR_EXTCREATEFONTINDIRECTW) {
        const auto* fontRecord = reinterpret_cast<const EMREXTCREATEFONTINDIRECTW*>(record);
        *reinterpret_cast<LOGFONTW*>(context) = fontRecord->elfw.elfLogFont;
    }
    return 1;
}

template <class Draw> Sample Capture(Draw draw) {
    constexpr int width = 256, height = 48;
    HDC dc = CreateCompatibleDC(nullptr);
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), width, -height, 1, 32, BI_RGB};
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    Check(dc && bitmap && bits, "create glyph drawing surface");
    HGDIOBJ oldBitmap = SelectObject(dc, bitmap);
    const auto oldFont = GetCurrentObject(dc, OBJ_FONT);
    auto* pixels = static_cast<DWORD*>(bits);
    std::fill_n(pixels, width * height, 0);
    Sample result{};
    result.width = draw(dc);
    GdiFlush();
    result.pixels.assign(pixels, pixels + width * height);
    Check(GetCurrentObject(dc, OBJ_FONT) == oldFont && GetBkMode(dc) == TRANSPARENT &&
              GetTextColor(dc) == RGB(31, 103, 207),
          "restore the selected font and retain the drawing colors and mode");

    HDC recorder = CreateEnhMetaFileW(dc, nullptr, nullptr, nullptr);
    Check(recorder != nullptr, "create font recording");
    draw(recorder);
    HENHMETAFILE recording = CloseEnhMetaFile(recorder);
    Check(recording && EnumEnhMetaFile(nullptr, recording, ReadFont, &result.font, nullptr),
          "read the logical font selected by DrawGlyph");
    DeleteEnhMetaFile(recording);
    SelectObject(dc, oldBitmap);
    DeleteObject(bitmap);
    DeleteDC(dc);
    return result;
}

bool SameFont(const LOGFONTW& a, const LOGFONTW& b) {
    return std::memcmp(&a, &b, offsetof(LOGFONTW, lfFaceName)) == 0 &&
           std::wcscmp(a.lfFaceName, b.lfFaceName) == 0;
}

void CheckGlyphs(const OriginalPhysicsModule* original) {
    auto app = std::make_unique<MMDApp>();
    char japaneseFace[LF_FACESIZE]{};
    Check(WideCharToMultiByte(932, 0, L"ＭＳ Ｐゴシック", -1, japaneseFace, sizeof japaneseFace,
                              nullptr, nullptr) != 0,
          "encode the original Japanese face name");
    struct Style {
        unsigned char flag;
        int weight;
        int size;
    };
    for (const bool english : {false, true}) {
        app->EnglishUI() = english;
        for (const Style style :
             {Style{0, FW_NORMAL, 14}, {1, FW_BOLD, 20}, {2, FW_DONTCARE, 30}}) {
            const char* text = english ? "Playing 0123" : "\x83\x4a\x83\x81\x83\x89 0123";
            const auto render = [&](auto draw) {
                return Capture([&](HDC dc) {
                    return draw(app.get(), text, dc, style.size, 5, 7, 31, 103, 207, style.flag);
                });
            };
            const auto actual = render(DrawGlyph);
            HFONT expected =
                CreateFontA(-style.size, 0, 0, 0, style.weight, FALSE, FALSE, FALSE,
                            SHIFTJIS_CHARSET, 0, 0, 0, 0, english ? "Arial" : japaneseFace);
            LOGFONTW description{};
            Check(GetObjectW(expected, sizeof description, &description) == sizeof description &&
                      SameFont(actual.font, description),
                  "logical font differs from MMD's request");
            HDC dc = CreateCompatibleDC(nullptr);
            HGDIOBJ old = SelectObject(dc, expected);
            SIZE extent{};
            Check(GetTextExtentPoint32A(dc, text, static_cast<int>(std::strlen(text)), &extent) &&
                      actual.width == extent.cx,
                  "advance differs from the GDI text width");
            SelectObject(dc, old);
            DeleteDC(dc);
            DeleteObject(expected);
            Check(std::any_of(actual.pixels.begin(), actual.pixels.end(),
                              [](DWORD p) { return p != 0; }),
                  "the label produced no pixels");
            if (original) {
                using NativeDraw =
                    int(__thiscall*)(MMDApp*, const char*, HDC, int, int, int, unsigned char,
                                     unsigned char, unsigned char, unsigned char);
                const auto native =
                    render(original->Function<NativeDraw>(sizeof(void*) == 8 ? 0x26950 : 0xE290));
                Check(SameFont(actual.font, native.font) && actual.width == native.width &&
                          actual.pixels == native.pixels,
                      "glyph differs from original MMD");
            }
        }
    }
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    try {
        std::unique_ptr<OriginalPhysicsModule> original;
        if (argc != 1) {
            Check(argc == 3 && std::wcscmp(argv[1], L"--original") == 0,
                  "usage: draw_glyph_test [--original MikuMikuDance.exe]");
            original = std::make_unique<OriginalPhysicsModule>(argv[2]);
        }
        CheckGlyphs(original.get());
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
