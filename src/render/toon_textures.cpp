#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/image_resources.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/mme_bridge.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "device_lifecycle.hpp"
#include "texture_sample.hpp"

#include <algorithm>
#include <cstdio>
#include <iterator>

namespace mikudancestudio {
namespace {

constexpr UINT kDefault = UINT(-1);
constexpr float kEdgeColors[30] = {
    0.80078101f, 0.80078101f, 0.80078101f,
    0.95703101f, 0.87890601f, 0.87890601f,
    0.60156298f, 0.60156298f, 0.60156298f,
    0.96875f,    0.93359399f, 0.91796899f,
    1.0f,        0.90234399f, 0.86328101f,
    0.76171899f, 0.671875f,   0.011719f,
    1.0f,        1.0f,        1.0f,
    1.0f,        1.0f,        1.0f,
    1.0f,        1.0f,        1.0f,
    1.0f,        1.0f,        1.0f,
};

} // namespace

bool InitToonTextures(MMDApp* app) {
    const auto* renderer = app->Renderer();
    if (!renderer || !renderer->device)
        return false;

    SetCurrentDirectoryW(app->ExeDir());
    auto& slots = app->state.toonTextures;
    for (auto& texture : slots)
        ReleaseResource(texture);

    const auto module = static_cast<HMODULE>(app->HInstance());
    bool complete = renderer->LoadPngResource(module, image::kFirstToon, slots[0]);
    auto& colors = app->state.toonEdgeTable;
    std::copy(std::begin(kEdgeColors), std::end(kEdgeColors), colors);
    for (int i = 1; i <= 10; ++i) {
        char path[32];
        sprintf_s(path, "data\\toon%02d.bmp", i);
        wchar_t widePath[32];
        MultiByteToWideChar(CP_ACP, 0, path, -1, widePath, 32);
        D3DXIMAGE_INFO info{};
        const HRESULT hr = d3dx::Api::fromFileExA(
            renderer->device, path, kDefault, kDefault, 1, 0, D3DFMT_A8R8G8B8,
            D3DPOOL_MANAGED, kDefault, kDefault, 0, &info, nullptr, &slots[i]);
        mme::RecordTexture(widePath, slots[i], slots);
        if (hr != S_OK || !slots[i]) {
            ReleaseResource(slots[i]);
            if (!renderer->LoadPngResource(module, image::kFirstToon + i, slots[i]))
                complete = false;
            continue;
        }

        BYTE rgb[3];
        if (ReadTextureSample(*slots[i], info.Height, rgb))
            SetToonColor(colors + 3 * (i - 1), rgb);
    }
    return complete;
}

} // namespace mikudancestudio
