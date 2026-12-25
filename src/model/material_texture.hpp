#pragma once

#include "mikudancestudio/ported_funcs.hpp"

#include <cstring>
#include <cwchar>
#include <iterator>

namespace mikudancestudio {

inline constexpr const char* kSharedToonNames[] = {
    "toon01.bmp", "toon02.bmp", "toon03.bmp", "toon04.bmp", "toon05.bmp",
    "toon06.bmp", "toon07.bmp", "toon08.bmp", "toon09.bmp", "toon10.bmp",
};

inline int SharedToonSlot(const char* name) {
    for (int i = 0; i < std::size(kSharedToonNames); ++i)
        if (strcmp(name, kSharedToonNames[i]) == 0)
            return i + 1;
    return 0;
}

// Keep the exact spelling of both components for the renderer's cache key.
template <size_t N>
bool MaterialTexturePath(const wchar_t* directory, const wchar_t* name, wchar_t (&path)[N]) {
    const size_t prefix = wcslen(directory);
    if (!name || prefix >= N || wcslen(name) >= N - prefix) {
        path[0] = L'\0';
        return false;
    }
    wmemcpy(path, directory, prefix);
    wcscpy_s(path + prefix, N - prefix, name);
    return true;
}

template <size_t N>
bool LoadMaterialTexture(D3DRenderer* renderer, const wchar_t* directory, const wchar_t* name,
                         wchar_t (&path)[N]) {
    return MaterialTexturePath(directory, name, path) && LoadTextureShared(renderer, path);
}

template <size_t N>
bool LoadMaterialTexture(D3DRenderer* renderer, const wchar_t* directory, const char* name,
                         wchar_t (&path)[N]) {
    wchar_t converted[256]{};
    ConvertMaterialName(renderer, name, converted, 256, directory);
    return LoadMaterialTexture(renderer, directory, converted, path);
}

} // namespace mikudancestudio
