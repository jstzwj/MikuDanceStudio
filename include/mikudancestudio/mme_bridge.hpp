#pragma once

#include <d3d9.h>

namespace mikudancestudio {

class MMDApp;
namespace mdl {
struct AccessoryRecord;
}

namespace mme {

// WM_CREATE can run before the app stores its window. Register the supplied
// handle now, then initialize effects lazily at the first BeginScene.
void OnDeviceCreated(MMDApp* app, HWND hwnd);

// Called before device destruction (application shutdown/device release paths).
void OnDeviceDestroyed(MMDApp* app);

// Wrap device Reset before restoring the host render states.
void OnLostDevice(MMDApp* app);
void OnResetDevice(MMDApp* app);

// Per-frame hooks: Clear / BeginScene / EndScene / before main render-target readback.
HRESULT ClearScene(MMDApp* app, IDirect3DDevice9* device, unsigned long flags, D3DCOLOR color,
                   float z, unsigned long stencil);
HRESULT BeginScene(MMDApp* app, IDirect3DDevice9* device);
HRESULT EndScene(MMDApp* app, IDirect3DDevice9* device);
HRESULT Present(MMDApp* app, IDirect3DDevice9* device, const RECT* source, const RECT* destination,
                HWND destinationWindow, const RGNDATA* dirtyRegion);
void PreRenderTargetCopy(MMDApp* app, IDirect3DDevice9* device, IDirect3DSurface9* source);

// Draw forwarding (current object/material/technique state comes from Exp* queries).
HRESULT DrawPrimitive(IDirect3DDevice9* device, D3DPRIMITIVETYPE type, unsigned int start_vertex,
                      unsigned int primitive_count);
HRESULT DrawIndexedPrimitive(IDirect3DDevice9* device, D3DPRIMITIVETYPE type, int base_vertex_index,
                             unsigned int min_vertex_index, unsigned int vertex_count,
                             unsigned int start_index, unsigned int primitive_count);

// True when MME is initialized and the effect engine is enabled. The host uses this to select paths
// that bypass ID3DXMesh's internal drawing (which holds the real device and bypasses draw forwarding).
bool EffectsActive();

// Accessory mesh DrawSubset equivalent: when MME is active, set streams/indices/FVF manually and forward
// the draw (replicating ID3DXMesh::DrawSubset's hardware path); otherwise call the original
// DrawSubset directly. Returns the draw HRESULT.
HRESULT DrawAccessorySubset(MMDApp* app, mdl::AccessoryRecord* accessory, unsigned long material);

// Notify successful .pmm project load/save points (EMM automatic loading/saving).
void NotifyPmmLoaded(MMDApp* app);
void NotifyPmmSaved(MMDApp* app);

// Record each file attempt before embedded fallback. Only shared toon slots
// remain valid for deferred lookup until device teardown.
void RecordTexture(const wchar_t* path, IDirect3DBaseTexture9* texture,
                   IDirect3DTexture9* const* toonSlots = nullptr);

} // namespace mme
} // namespace mikudancestudio
