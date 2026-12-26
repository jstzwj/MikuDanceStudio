#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <d3d9.h>

#include <cstdint>
#include <cstdio>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/model.hpp"

namespace mikudancestudio {

int GetPmdNum(MMDApp* app) {
    int count = 0;
    for (int slot = 0; slot < kModelSlotCount; ++slot) {
        if (app->ModelSlot(slot) != nullptr)
            ++count;
    }
    return count;
}

namespace {

// D3D device of the 0x1D574 render wrapper: *(this+657092)->device
// (wrapper+120032 / 0x1D4E0), same access idiom as
// src/render/toon_textures.cpp.
IDirect3DDevice9* RenderDeviceOf(MMDApp* app) {
    D3DRenderer* r = app->Renderer();
    if (r == nullptr)
        return nullptr;
    return r->device; // +120032 (0x1D4E0)
}

// Line/ground vertex: D3DFVF_XYZ|D3DFVF_DIFFUSE (0x42), 16 bytes.
struct LineVertex {
    float x;
    float y;
    float z;
    std::uint32_t color;
};
static_assert(sizeof(LineVertex) == 16);

// Original Japanese message @0x52A294/0x52A234/0x52A1F8 (Shift-JIS):
// "The graphics card is not powerful enough (MakeLine[23])"
const char kJpMakeLine[] = "\203O\203\211\203t\203B\203b\203N\203J\201[\203h"
                           "\202\314\220\253\224\\\202\252\221\253\202\350\202\334\202\271\202\361";

// --- 0x40AF40 message helper: EN/JP selection via app+658252 -----------
void MakeLineFailBox(MMDApp* app, const char* jpSuffix, const char* title) {
    char text[256];
    if (app->state.englishUI != 0)
        sprintf_s(text, 0x100, "%s", "The performance of the graphics card doesn't suffice.");
    else
        sprintf_s(text, 0x100, "%s%s", kJpMakeLine, jpSuffix);
    MessageBoxA(static_cast<HWND>(app->Hwnd()), text, title, 0);
}

} // namespace

// ===========================================================================
// VA 0x0040AF40 - MakeLineGeometry  (original: sub_40AF40, __usercall ecx=app)
// ===========================================================================
// Builds the three fixed debug-geometry buffers on the D3D device
// (*(this+657092)+120032):
//   1. line VB @app+768 (kDword300): 90 XYZ|DIFFUSE verts (1440 bytes,
//      D3DUSAGE_WRITEONLY=8, FVF 0x42, POOL MANAGED).  10 axis verts
//      (blue 0xFF000001 Z-, red X+, green Y+, gray +50/-50 stubs) then 10
//      iterations x 8 grid verts (x = i*5 .. i*-5, plane y=0.1, +/-50,
//      gray 0xFFB4B4B4).  A previous VB at +768 is released first.
//   2. line IB @app+772 (kLineIndexBufferSlot): 90 sequential WORD indices (180
//      bytes, D3DFMT_INDEX16=101, MANAGED).
//   3. ground VB @app+651560 (kGroundVertexBufferSlot): 6 verts (96 bytes) forming the
//      100x100 white quad at y=0 - creation/lock results unchecked, just
//      like the original.
// Every checked failure raises MessageBoxA(app+657080, EN-or-JP text,
// "MakeLine"/"MakeLine2"/"MakeLine3", 0) and returns false.
// Note: src/render/grid_geometry.cpp (InitGridGeometry) is an earlier,
// incomplete take on the same VA - this is the full body.
// ===========================================================================
bool MakeLineGeometry(MMDApp* app) { // 0x40AF40
    auto& s = *app;
    IDirect3DDevice9* device = RenderDeviceOf(app);

    // 1. line vertex buffer (release stale one first) ---------------------
    IDirect3DVertexBuffer9*& lineVb = s.GroundGridVertices(); // 768
    if (lineVb != nullptr) {
        lineVb->Release();
        lineVb = nullptr;
    }
    if (FAILED(device->CreateVertexBuffer(1440, 8 /*D3DUSAGE_WRITEONLY*/, 0x42 /*XYZ|DIFFUSE*/,
                                          D3DPOOL_MANAGED /*1*/, &lineVb, nullptr))) {
        MakeLineFailBox(&s, "(MakeLine)", "MakeLine"); // 0x40afca
        return false;
    }

    LineVertex* verts = nullptr;
    lineVb->Lock(0, 1440, reinterpret_cast<void**>(&verts), 0); // 0x40b00b
    // x64 0x7FF7CB42F4C8 / 0x7FF7CB42F4F4: 0xFF0000FF, not 0xFF000001.
    constexpr std::uint32_t kAxisB = 0xFF0000FFu; // -16776961 (blue)
    constexpr std::uint32_t kAxisR = 0xFFFF0000u; // -65536    (red)
    constexpr std::uint32_t kAxisG = 0xFF00FF00u; // -16711936 (green)
    constexpr std::uint32_t kGrid = 0xFFB4B4B4u;  // -4934476  (gray)

    verts[0] = {0.0f, 0.1f, 0.0f, kAxisB}; // 0x40b013..
    verts[1] = {0.0f, 0.1f, -65.0f, kAxisB};
    verts[2] = {0.0f, 0.1f, 0.0f, kAxisR};
    verts[3] = {65.0f, 0.1f, 0.0f, kAxisR};
    verts[4] = {0.0f, 0.1f, 0.0f, kAxisG};
    verts[5] = {0.0f, 65.0f, 0.0f, kAxisG}; // x64 0x7FF7CB42F584: Y=65
    verts[6] = {0.0f, 0.1f, 0.0f, kGrid};
    verts[7] = {0.0f, 0.1f, 50.0f, kGrid};
    verts[8] = {0.0f, 0.1f, 0.0f, kGrid};
    verts[9] = {-50.0f, 0.1f, 0.0f, kGrid};

    for (int t = 1; t <= 10; ++t) { // 0x40b1c2 loop, v39 = 1..10
        const float p = static_cast<float>(t) * 5.0f;
        const float n = static_cast<float>(t) * -5.0f;
        LineVertex* w = verts + 10 + 8 * (t - 1);
        w[0] = {p, 0.1f, -50.0f, kGrid}; // 0x40b1d6..
        w[1] = {p, 0.1f, 50.0f, kGrid};
        w[2] = {n, 0.1f, -50.0f, kGrid};
        w[3] = {n, 0.1f, 50.0f, kGrid};
        w[4] = {-50.0f, 0.1f, p, kGrid};
        w[5] = {50.0f, 0.1f, p, kGrid};
        w[6] = {-50.0f, 0.1f, n, kGrid};
        w[7] = {50.0f, 0.1f, n, kGrid};
    }
    lineVb->Unlock(); // 0x40b38d

    // 2. line index buffer -----------------------------------------------
    IDirect3DIndexBuffer9*& lineIb = s.GroundGridIndices(); // 772
    if (FAILED(device->CreateIndexBuffer(180, 0, D3DFMT_INDEX16 /*101*/, D3DPOOL_MANAGED /*1*/,
                                         &lineIb, nullptr))) { // 0x40b3b5
        MakeLineFailBox(&s, "(MakeLine2)", "MakeLine2");
        return false;
    }
    void* idxRaw = nullptr;
    if (FAILED(lineIb->Lock(0, 0, &idxRaw, 0))) { // 0x40b402
        MakeLineFailBox(&s, "(MakeLine3)", "MakeLine3");
        return false;
    }
    auto* indices = static_cast<std::uint16_t*>(idxRaw);
    for (int i = 0; i < 90; ++i) // 0x40b447
        indices[i] = static_cast<std::uint16_t>(i);
    lineIb->Unlock(); // 0x40b468

    // 3. ground quad VB @app+651560 (unchecked, like the original) --------
    IDirect3DVertexBuffer9*& groundVb = s.GroundPlaneVertices(); // 651560
    device->CreateVertexBuffer(96, 8 /*WRITEONLY*/, 0x42, D3DPOOL_MANAGED, &groundVb, nullptr);
    LineVertex* ground = nullptr;
    groundVb->Lock(0, 96, reinterpret_cast<void**>(&ground), 0); // 0x40b4a2
    constexpr std::uint32_t kWhite = 0x00FFFFFFu;
    ground[0] = {-50.0f, 0.0f, -50.0f, kWhite}; // 0x40b4ae..
    ground[1] = {-50.0f, 0.0f, 50.0f, kWhite};
    ground[2] = {50.0f, 0.0f, -50.0f, kWhite};
    ground[3] = {50.0f, 0.0f, -50.0f, kWhite};
    ground[4] = {-50.0f, 0.0f, 50.0f, kWhite};
    ground[5] = {50.0f, 0.0f, 50.0f, kWhite};
    groundVb->Unlock(); // 0x40b578
    return true;
}

// ===========================================================================
// VA 0x0040E440 - ShowWin32ErrorMessage  (original: sub_40E440, thiscall)
// ===========================================================================
// GetLastError() reporter of the Kinect/DxOpenNI loader (sub_429CB0):
// FormatMessageA(ALLOCATE|FROM_SYSTEM|IGNORE_INSERTS, lang 0x400) into a
// LocalAlloc buffer, then MessageBoxA(main HWND @+657080, "<ctx>: <id>:
// <msg>\n", "error", 0) and LocalFree.
// ===========================================================================
void ShowWin32ErrorMessage(MMDApp* app, const char* context,
                           DWORD messageId) { // 0x40E440
    char* message = nullptr;
    char text[256];
    FormatMessageA(0x1300, nullptr, messageId, 0x400, reinterpret_cast<LPSTR>(&message), 0,
                   nullptr); // 0x40e47d
    sprintf_s(text, 0x100, "%s: %d:%s\n", context, messageId,
              message);                                            // 0x40e49a
    MessageBoxA(static_cast<HWND>(app->Hwnd()), text, "error", 0); // 0x40e4b4
    LocalFree(message);                                            // 0x40e4c5
}

// ===========================================================================
// VA 0x0040E4E0 - DrawGridLines  (original: sub_40E4E0, thiscall)
// ===========================================================================
// Issues the grid/axes LINELIST built by 0x40AF40:
//   SetRenderState(D3DRS_LIGHTING=137, 0), SetTexture(0, null),
//   SetFVF(0x42), SetStreamSource(0, VB@768, 0, 16),
//   SetIndices(IB@772),
//   return DrawIndexedPrimitive(LINELIST, 0, 0, 90, 0, 45).
// Callers: RenderModelsFixed (0x425D20) / RenderModelsEffect (0x4277E0).
// ===========================================================================
HRESULT DrawGridLines(MMDApp* app) { // 0x40E4E0
    IDirect3DDevice9* device = RenderDeviceOf(app);
    device->SetRenderState(D3DRS_LIGHTING /*137*/, 0);                          // 0x40e4ff
    device->SetTexture(0, nullptr);                                             // 0x40e51a
    device->SetFVF(0x42 /*D3DFVF_XYZ|D3DFVF_DIFFUSE*/);                         // 0x40e533
    device->SetStreamSource(0, app->GroundGridVertices() /*768*/, 0, 16);       // 0x40e557
    device->SetIndices(app->GroundGridIndices() /*772*/);                       // 0x40e575
    return device->DrawIndexedPrimitive(D3DPT_LINELIST /*2*/, 0, 0, 90, 0, 45); // 0x40e59a
}

// ===========================================================================
// VA 0x0040E5A0 - DrawGroundPolygon  (original: sub_40E5A0, thiscall)
// ===========================================================================
// Draws the white ground quad (VB@651560, 2 TRIANGLELIST prims) with
// stencil gating read from the render wrapper at *(this+657092):
//   if (byte@sub+120164) SetRenderState(STENCILENABLE=52, 0);
//   SetStreamSource(0, VB@651560, 0, 16); SetFVF(0x42);
//   DrawPrimitive(TRIANGLELIST, 0, 2);
//   SetRenderState(ALPHABLENDENABLE=27, 0);
//   if (byte@sub+120164) return SetRenderState(STENCILENABLE, 1);
//   return the sub pointer value (original leaves it in eax).
// Callers: RenderModelsFixed (0x425D20) / RenderModelsEffect (0x4277E0).
// ===========================================================================
std::uintptr_t DrawGroundPolygon(MMDApp* app) { // 0x40E5A0
    D3DRenderer* r = app->Renderer();
    IDirect3DDevice9* device = r->device; // +120032 (0x1D4E0)
    if (r->stencilAvailable != 0)           // wrapper+120164 (0x1D564)          0x40e5a9
        device->SetRenderState(D3DRS_STENCILENABLE /*52*/, 0);
    device->SetStreamSource(0, app->GroundPlaneVertices() /*651560*/, 0, 16); // 0x40e5eb
    device->SetFVF(0x42);                                                     // 0x40e604
    device->DrawPrimitive(D3DPT_TRIANGLELIST /*4*/, 0, 2);                    // 0x40e621
    device->SetRenderState(D3DRS_ALPHABLENDENABLE /*27*/, 0);                 // 0x40e63c
    if (r->stencilAvailable != 0) // wrapper+120164 (0x1D564)        // 0x40e644
        return static_cast<std::uintptr_t>(device->SetRenderState(D3DRS_STENCILENABLE /*52*/, 1));
    return reinterpret_cast<std::uintptr_t>(r);
}

} // namespace mikudancestudio
