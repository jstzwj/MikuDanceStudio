#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/d3d_wrapper.hpp"
#include "mikudancestudio/mme_bridge.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "texture_sample.hpp"

#include <cwchar>
#include <wrl/client.h>

namespace mikudancestudio {
namespace {

constexpr UINT kDefault = UINT(-1);

template <class Entry, size_t N>
Entry* FindOrFree(Entry (&entries)[N], const wchar_t* path) {
    for (auto& entry : entries)
        if (!entry.path || wcscmp(entry.path, path) == 0)
            return &entry;
    return nullptr;
}

bool LoadTexture(IDirect3DDevice9* device, const wchar_t* path, ResourcePoolEntry& entry) {
    D3DXIMAGE_INFO info{};
    Microsoft::WRL::ComPtr<IDirect3DTexture9> texture;
    const auto load = [&](DWORD usage) {
        const HRESULT hr = d3dx::Api::fromFileExW(
            device, path, kDefault, kDefault, 1, usage, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED,
            kDefault, kDefault, 0, &info, nullptr, texture.ReleaseAndGetAddressOf());
        mme::RecordTexture(path, texture.Get());
        return hr;
    };

    HRESULT hr = load(D3DUSAGE_AUTOGENMIPMAP);
    if (hr == S_OK && info.Width == 1 && info.Height == 1)
        hr = load(0);
    if (hr != S_OK)
        hr = load(0);
    if (hr != S_OK || !texture) {
        entry.rgb[0] = entry.rgb[1] = entry.rgb[2] = 0;
        return false;
    }

    entry.texture = texture.Detach();
    if (!ReadTextureSample(*entry.texture, info.Height, entry.rgb))
        entry.rgb[0] = entry.rgb[1] = entry.rgb[2] = 0;
    return true;
}

} // namespace

const ResourcePoolEntry* D3DRenderer::FindTextureEntry(const wchar_t* path) const {
    if (!path || !*path)
        return nullptr;
    const auto* entry = FindOrFree(resourcePool, path);
    return entry && entry->path ? entry : nullptr;
}

int LoadTextureShared(D3DRenderer* renderer, const wchar_t* path) {
    if (!path || !*path)
        return 0;
    auto* entry = FindOrFree(renderer->resourcePool, path);
    if (!entry)
        return 0;
    if (entry->path)
        return 1;
    if (!LoadTexture(renderer->device, path, *entry))
        return 0;
    entry->path = _wcsdup(path);
    if (!entry->path) {
        entry->texture->Release();
        *entry = {};
        return 0;
    }
    return 1;
}

void ReloadTextureCache(D3DRenderer* renderer) {
    for (auto& entry : renderer->resourcePool) {
        if (!entry.path)
            break;
        if (entry.texture) {
            entry.texture->Release();
            entry.texture = nullptr;
        }
        LoadTexture(renderer->device, entry.path, entry);
    }
}

} // namespace mikudancestudio
