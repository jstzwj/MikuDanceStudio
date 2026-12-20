#include "mikudancestudio/mme_bridge.hpp"

#include <d3dx9.h>

#include "mikudancestudio/accessory_layout.hpp"

namespace mikudancestudio::mme {

void OnDeviceCreated(MMDApp*, HWND) {}
void OnDeviceDestroyed(MMDApp*) {}
void OnLostDevice(MMDApp*) {}
void OnResetDevice(MMDApp*) {}
void PreRenderTargetCopy(MMDApp*, IDirect3DDevice9*, IDirect3DSurface9*) {}
void NotifyPmmLoaded(MMDApp*) {}
void NotifyPmmSaved(MMDApp*) {}
void RecordTexture(const wchar_t*, IDirect3DBaseTexture9*, IDirect3DTexture9* const*) {}

HRESULT ClearScene(MMDApp*, IDirect3DDevice9* device, unsigned long flags, D3DCOLOR color,
                   float depth, unsigned long stencil) {
    return device->Clear(0, nullptr, flags, color, depth, stencil);
}

HRESULT BeginScene(MMDApp*, IDirect3DDevice9* device) {
    return device->BeginScene();
}

HRESULT EndScene(MMDApp*, IDirect3DDevice9* device) {
    return device->EndScene();
}

HRESULT Present(MMDApp*, IDirect3DDevice9* device, const RECT* source, const RECT* destination,
                HWND window, const RGNDATA* dirtyRegion) {
    return device->Present(source, destination, window, dirtyRegion);
}

HRESULT DrawPrimitive(IDirect3DDevice9* device, D3DPRIMITIVETYPE type, unsigned int startVertex,
                      unsigned int primitiveCount) {
    return device->DrawPrimitive(type, startVertex, primitiveCount);
}

HRESULT DrawIndexedPrimitive(IDirect3DDevice9* device, D3DPRIMITIVETYPE type, int baseVertex,
                            unsigned int minVertex, unsigned int vertexCount,
                            unsigned int startIndex, unsigned int primitiveCount) {
    return device->DrawIndexedPrimitive(type, baseVertex, minVertex, vertexCount, startIndex,
                                        primitiveCount);
}

bool EffectsActive() {
    return false;
}

HRESULT DrawAccessorySubset(MMDApp*, mdl::AccessoryRecord* accessory, unsigned long material) {
    return accessory->mesh ? accessory->mesh->DrawSubset(material) : E_FAIL;
}

} // namespace mikudancestudio::mme
