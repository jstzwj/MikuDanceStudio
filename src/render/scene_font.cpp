#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <d3d9.h>

#include <wrl/client.h>

#include "device_lifecycle.hpp"

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"

namespace mikudancestudio {
namespace {

struct Glyph {
    const char* text;
    short x, y;
};

constexpr int kAtlasSize = 512;
constexpr Glyph kAtlas[] = {
    {"\xb6", 0, 0},
    {"\xd2", 16, 0},
    {"\xd7", 32, 0},
    {"\xa5", 48, 0},
    {"\x8f\xc6\x96\xbe", 64, 0}, // lighting
    {"\xa5", 128, 0},
    {"\xb1", 144, 0},
    {"\xb8", 160, 0},
    {"\xbe", 176, 0},
    {"\xbb", 192, 0},
    {"\xd8", 208, 0},
    {"M", 256, 0},
    {"o", 272, 0},
    {"d", 288, 0},
    {"e", 304, 0},
    {"l", 320, 0},
    {":", 336, 0},
    {"B", 352, 0},
    {"o", 368, 0},
    {"n", 384, 0},
    {"e", 400, 0},
    {":", 416, 0},
    {"c", 0, 32},
    {"a", 16, 32},
    {"m", 32, 32},
    {"e", 48, 32},
    {"r", 64, 32},
    {"a", 80, 32},
    {"/", 96, 32},
    {"l", 112, 32},
    {"i", 128, 32},
    {"g", 144, 32},
    {"h", 160, 32},
    {"t", 176, 32},
    {"/", 192, 32},
    {"a", 208, 32},
    {"c", 224, 32},
    {"c", 240, 32},
    {"e", 256, 32},
    {"s", 272, 32},
    {"s", 288, 32},
    {"o", 304, 32},
    {"r", 320, 32},
    {"y", 336, 32},
    {"c", 0, 64},
    {"e", 16, 64},
    {"n", 32, 64},
    {"t", 48, 64},
    {"e", 64, 64},
    {"r", 80, 64},
    {"X", 112, 64},
    {":", 128, 64},
    {"a", 160, 64},
    {"n", 176, 64},
    {"g", 192, 64},
    {"l", 208, 64},
    {"e", 224, 64},
    {"X", 256, 64},
    {":", 272, 64},
    {"d", 288, 64},
    {"i", 304, 64},
    {"s", 320, 64},
    {"t", 336, 64},
    {"a", 352, 64},
    {"n", 368, 64},
    {"c", 384, 64},
    {"e", 400, 64},
    {"Y", 416, 64},
    {":", 432, 64},
    {"Z", 448, 64},
    {":", 464, 64},
    {"0", 0, 96},
    {"1", 16, 96},
    {"2", 32, 96},
    {"3", 48, 96},
    {"4", 64, 96},
    {"5", 80, 96},
    {"6", 96, 96},
    {"7", 112, 96},
    {"8", 128, 96},
    {"9", 144, 96},
    {"\x92\x86\x90\x53", 160, 96}, // center
    {"X", 240, 96},
    {":", 256, 96},
    {"\x8ap\x93x", 288, 96}, // view angle
    {"X", 368, 96},
    {":", 384, 96},
    {"\x8b\x97\x97\xa3", 416, 96}, // distance
    {"global", 0, 128},
    {"local", 96, 128},
    {"Recording(Esc:Stop)", 176, 128},
    {"\x98^\x89\xe6\x92\x86(Esc:\x92\x86\x92"
     "\xf)",
     0, 160}, // recording (Esc: interrupt)
    {"P", 256, 160},
    {"l", 272, 160},
    {"a", 288, 160},
    {"y", 304, 160},
    {"i", 320, 160},
    {"n", 336, 160},
    {"g", 352, 160},
    {"\x8d\xc4\x90\xb6\x92\x86", 384, 160}, // playing
    {"0", 0, 192},
    {"1", 16, 192},
    {"2", 32, 192},
    {"3", 48, 192},
    {"4", 64, 192},
    {"5", 80, 192},
    {"6", 96, 192},
    {"7", 112, 192},
    {"8", 128, 192},
    {"9", 144, 192},
    {"fps", 160, 192},
    {".", 208, 192},
    {"-", 224, 192},
    {"1fps or less", 0, 224},
    {"1fps \x96\xA2\x96\xBA", 208, 224},

    {"0", 0, 256},
    {"1", 16, 256},
    {"2", 32, 256},
    {"3", 48, 256},
    {"4", 64, 256},
    {"5", 80, 256},
    {"6", 96, 256},
    {"7", 112, 256},
    {"8", 128, 256},
    {"9", 144, 256},
    {"frame (", 160, 256},
    {":", 288, 256},
    {":", 336, 256},
    {")", 384, 256},
};

bool DrawFontAtlas(MMDApp& app, IDirect3DTexture9& source) {
    Microsoft::WRL::ComPtr<IDirect3DSurface9> surface;
    if (FAILED(source.GetSurfaceLevel(0, &surface)))
        return false;
    HDC hdc = nullptr;
    if (FAILED(surface->GetDC(&hdc)))
        return false;

    PatBlt(hdc, 0, 0, kAtlasSize, kAtlasSize, BLACKNESS);
    for (const auto& glyph : kAtlas)
        DrawGlyph(&app, glyph.text, hdc, 30, glyph.x, glyph.y, 0, 0, 255, 1);
    return SUCCEEDED(surface->ReleaseDC(hdc));
}

bool CopyGlyphAlpha(IDirect3DTexture9& source, IDirect3DTexture9& destination) {
    D3DLOCKED_RECT src{}, dst{};
    if (FAILED(source.LockRect(0, &src, nullptr, D3DLOCK_READONLY)))
        return false;
    if (FAILED(destination.LockRect(0, &dst, nullptr, 0))) {
        source.UnlockRect(0);
        return false;
    }

    for (int y = 0; y < kAtlasSize; ++y) {
        auto* input = static_cast<const BYTE*>(src.pBits) + y * src.Pitch;
        auto* output = static_cast<BYTE*>(dst.pBits) + y * dst.Pitch;
        for (int x = 0; x < kAtlasSize; ++x) {
            const BYTE alpha = input[4 * x];
            output[4 * x] = output[4 * x + 1] = output[4 * x + 2] = 255;
            output[4 * x + 3] = alpha;
        }
    }
    const HRESULT written = destination.UnlockRect(0);
    const HRESULT read = source.UnlockRect(0);
    return SUCCEEDED(written) && SUCCEEDED(read);
}

} // namespace

bool InitSceneFontTexture(MMDApp* app) {
    auto* renderer = app->Renderer();
    if (!renderer || !renderer->device)
        return false;

    auto* device = renderer->device;
    Microsoft::WRL::ComPtr<IDirect3DTexture9> source;
    if (FAILED(device->CreateTexture(kAtlasSize, kAtlasSize, 1, 0, D3DFMT_X8R8G8B8,
                                     D3DPOOL_SYSTEMMEM, &source, nullptr)) ||
        !DrawFontAtlas(*app, *source.Get()))
        return false;

    ReleaseResource(app->TextOverlayTexture());
    Microsoft::WRL::ComPtr<IDirect3DTexture9> font;
    if (FAILED(device->CreateTexture(kAtlasSize, kAtlasSize, 1, 0, D3DFMT_A8R8G8B8,
                                     D3DPOOL_MANAGED, &font, nullptr)) ||
        !CopyGlyphAlpha(*source.Get(), *font.Get()))
        return false;
    app->TextOverlayTexture() = font.Detach();
    return true;
}

} // namespace mikudancestudio
