#pragma once

#include <d3d9.h>

namespace mikudancestudio {

inline constexpr D3DMATRIX kSphereTransform = {
    0.5f, 0.0f, 0.0f, 0.0f,
    0.0f, -0.5f, 0.0f, 0.0f,
    0.0f, 0.0f, 0.0f, 0.0f,
    0.5f, 0.5f, 0.0f, 1.0f,
};

inline void SetTextureCoordinates(IDirect3DDevice9* device, DWORD stage, DWORD coordinates) {
    device->SetTextureStageState(stage, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT2);
    device->SetTextureStageState(stage, D3DTSS_TEXCOORDINDEX, coordinates);
}

inline void SetSphereStage(IDirect3DDevice9* device, DWORD stage, D3DTEXTUREOP operation) {
    device->SetTextureStageState(stage, D3DTSS_COLOROP, operation);
    SetTextureCoordinates(device, stage, D3DTSS_TCI_CAMERASPACENORMAL);
}

} // namespace mikudancestudio
