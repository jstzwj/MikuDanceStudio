#pragma once

#include <d3dx9.h>

namespace mme {

// MMHack and MMEffect each sample the device at their own BeginScene boundary.
struct WorldTransform {
    D3DXMATRIX matrix{D3DMATRIX{}};
    D3DXMATRIX inverse{D3DMATRIX{}};

    void capture(IDirect3DDevice9& device)
    {
        device.GetTransform(D3DTS_WORLD, &matrix);
        D3DXMatrixInverse(&inverse, nullptr, &matrix);
    }
};

struct ViewTransforms {
    D3DXMATRIX view{D3DMATRIX{}};
    D3DXMATRIX projection{D3DMATRIX{}};
    D3DXMATRIX viewProjection{D3DMATRIX{}};
};

struct SceneTransforms {
    WorldTransform world;
    ViewTransforms camera;
    ViewTransforms light;
    D3DLIGHT9 deviceLight{};
    bool lightCaptured = false;

    void captureCamera(IDirect3DDevice9& device);
    void captureLightOnFirstDraw();
};

} // namespace mme
