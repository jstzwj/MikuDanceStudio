// Application lifecycle helpers and renderer defaults.
// Original addresses below identify the behavior reconstructed in each body.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <d3d9.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <locale.h>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"

namespace mikudancestudio {

// VA 0x0042A110 - model count query behind ExpGetPmdNum.  Original walks the
// 100-slot model array at +0x780 in an unrolled 20x5 loop counting non-null
// entries (the loop body is the compiler's unroll of `for i in 0..100`).
// x64 twin: the ExpGetPmdNum export body itself (sub_7FF7CB4FB5F0) counts
// non-null entries in a 255-count do/while over app+0xBE8.
int GetPmdNum(MMDApp* app) {
    int count = 0;
    for (int slot = 0; slot < kModelSlotCount; ++slot) {
        if (app->ModelSlot(slot) != nullptr)
            ++count;
    }
    return count;
}

// ---- subsystem inits reached from InitMainWindowAndD3D (0x0047A5B0) ------
// 0x406D40 - render-subsystem construction/reset for the 0x1D574 object.
// The original defaults three device-state gates that the render passes
// key on: +120164 = 1 (stencil shadow passes), +120024 = 1 (MaxAnisotropy
// seed, replaced by InitD3D caps), +120176 = 1 (anisotropic sampler path).
// Leaving this a no-op silently disabled the stencil shadow compositing
// and the anisotropic filters, which the d3d9 call-trace A/B surfaced as
// the missing STENCILFUNC/REF/PASS trios on the port side.
void RendererInit(D3DRenderer* r) {
    r->d3d9 = nullptr;
    r->device = nullptr;
    r->lineVertexBuffer = nullptr;
    r->captureSurface = nullptr;
    r->backbufferSurface = nullptr;
    r->depthStencilSurface = nullptr;
    r->hdrTexture = nullptr;
    r->spriteTexture = nullptr;
    r->shadowSurface = nullptr;
    r->shadowDepthSurface = nullptr;
    r->effect = nullptr;
    r->screenWidth = 0;
    r->screenHeight = 0;
    r->multisampleAvailable = 0;
    r->postProcessEnabled = 0;
    for (auto& entry : r->resourcePool)
        entry = {};
    r->d3dInitialized = 1;
    r->shaderModelCaps = 1;
    r->runtimeToggle = 1;
    r->localeTable[0] = _create_locale(LC_ALL, "");
    r->localeTable[1] = _create_locale(LC_ALL, ".OCP");
    r->localeTable[2] = _create_locale(LC_ALL, ".ACP");
    r->localeTable[3] = _create_locale(LC_ALL, "JPN");
    r->stereoEnabled = InitializeStereoDriver();
}

} // namespace mikudancestudio
