#pragma once

#include <cstddef>
#include <cstdint>

#include <Windows.h>
#include <locale.h>

#include <d3d9.h>

struct ID3DXEffect; // d3dx9.h - forward decl, pointer-only use here

namespace mikudancestudio {

struct ResourcePoolEntry {
    wchar_t* path;
    IDirect3DTexture9* texture;
    BYTE rgb[3]; // Bottom-left texel in RGB order.
};

static_assert(offsetof(ResourcePoolEntry, rgb) == 2 * sizeof(void*));
static_assert(sizeof(ResourcePoolEntry) == 3 * sizeof(void*));

class D3DRenderer {
public:
    bool LoadPngResource(HMODULE module, int id, IDirect3DTexture9*& texture) const;
    void ClearTextureCache();
    const ResourcePoolEntry* FindTextureEntry(const wchar_t* path) const;
    IDirect3DTexture9* FindTexture(const wchar_t* path) const {
        const auto* entry = FindTextureEntry(path);
        return entry ? entry->texture : nullptr;
    }

    HWND hwnd;
    ResourcePoolEntry resourcePool[10000];
    _locale_t localeTable[4];
    void* stereoHandle;

    std::int32_t maxAnisotropy;
    IDirect3D9* d3d9;
    IDirect3DDevice9* device;
    std::int32_t screenWidth;
    std::int32_t screenHeight;
    float aspectRatio;
    float viewScale;
    IDirect3DVertexBuffer9* lineVertexBuffer;
    unsigned char multisampleAvailable;

    D3DPRESENT_PARAMETERS presentParameters;
    IDirect3DSurface9* captureSurface; // Lockable target for image and AVI capture.
    IDirect3DSurface9* backbufferSurface;
    IDirect3DSurface9* depthStencilSurface;
    D3DFORMAT backbufferFormat;
    unsigned char standardEffectAvailable;
    IDirect3DTexture9* shadowMapTexture;
    IDirect3DTexture9* shadowFallbackTexture; // Managed toon00 ramp for non-receivers.
    IDirect3DSurface9* shadowSurface;
    IDirect3DSurface9* shadowDepthSurface;
    std::int32_t renderTargetWidth;
    std::int32_t renderTargetHeight;
    ID3DXEffect* effect;
    unsigned char stencilAvailable;
    unsigned char shaderModel3;
    unsigned char stereoEnabled;
    std::int32_t maxTextureWidth;
    std::int32_t maxTextureHeight;
    unsigned char anisotropicFiltering;
};

// -- layout pinned to the two original binaries --------------------------
static_assert(sizeof(D3DRenderer) == 0x1D574 || sizeof(D3DRenderer) == 0x3AA88,
              "size must be the x86 or x64 original allocation size");

#define MIKUDANCESTUDIO_WRAPPER_OFF(f, x86off, x64off)                                             \
    static_assert(offsetof(D3DRenderer, f) == (sizeof(void*) == 8 ? (x64off) : (x86off)),          \
                  #f " offset must match the original binary")

MIKUDANCESTUDIO_WRAPPER_OFF(hwnd, 0, 0);
MIKUDANCESTUDIO_WRAPPER_OFF(resourcePool, 4, 8);
MIKUDANCESTUDIO_WRAPPER_OFF(localeTable, 120004, 240008);
MIKUDANCESTUDIO_WRAPPER_OFF(stereoHandle, 120020, 240040);
MIKUDANCESTUDIO_WRAPPER_OFF(maxAnisotropy, 120024, 240048);
MIKUDANCESTUDIO_WRAPPER_OFF(d3d9, 120028, 240056);
MIKUDANCESTUDIO_WRAPPER_OFF(device, 120032, 240064);
MIKUDANCESTUDIO_WRAPPER_OFF(screenWidth, 120036, 240072);
MIKUDANCESTUDIO_WRAPPER_OFF(screenHeight, 120040, 240076);
MIKUDANCESTUDIO_WRAPPER_OFF(aspectRatio, 120044, 240080);
MIKUDANCESTUDIO_WRAPPER_OFF(viewScale, 120048, 240084);
MIKUDANCESTUDIO_WRAPPER_OFF(lineVertexBuffer, 120052, 240088);
MIKUDANCESTUDIO_WRAPPER_OFF(multisampleAvailable, 120056, 240096);
MIKUDANCESTUDIO_WRAPPER_OFF(presentParameters, 120060, 240104);
MIKUDANCESTUDIO_WRAPPER_OFF(captureSurface, 120116, 240168);
MIKUDANCESTUDIO_WRAPPER_OFF(backbufferSurface, 120120, 240176);
MIKUDANCESTUDIO_WRAPPER_OFF(depthStencilSurface, 120124, 240184);
MIKUDANCESTUDIO_WRAPPER_OFF(backbufferFormat, 120128, 240192);
MIKUDANCESTUDIO_WRAPPER_OFF(standardEffectAvailable, 120132, 240196);
MIKUDANCESTUDIO_WRAPPER_OFF(shadowMapTexture, 120136, 240200);
MIKUDANCESTUDIO_WRAPPER_OFF(shadowFallbackTexture, 120140, 240208);
MIKUDANCESTUDIO_WRAPPER_OFF(shadowSurface, 120144, 240216);
MIKUDANCESTUDIO_WRAPPER_OFF(shadowDepthSurface, 120148, 240224);
MIKUDANCESTUDIO_WRAPPER_OFF(renderTargetWidth, 120152, 240232);
MIKUDANCESTUDIO_WRAPPER_OFF(renderTargetHeight, 120156, 240236);
MIKUDANCESTUDIO_WRAPPER_OFF(effect, 120160, 240240);
MIKUDANCESTUDIO_WRAPPER_OFF(stencilAvailable, 120164, 240248);
MIKUDANCESTUDIO_WRAPPER_OFF(shaderModel3, 120165, 240249);
MIKUDANCESTUDIO_WRAPPER_OFF(stereoEnabled, 120166, 240250);
MIKUDANCESTUDIO_WRAPPER_OFF(maxTextureWidth, 120168, 240252);
MIKUDANCESTUDIO_WRAPPER_OFF(maxTextureHeight, 120172, 240256);
MIKUDANCESTUDIO_WRAPPER_OFF(anisotropicFiltering, 120176, 240260);

#undef MIKUDANCESTUDIO_WRAPPER_OFF

} // namespace mikudancestudio
