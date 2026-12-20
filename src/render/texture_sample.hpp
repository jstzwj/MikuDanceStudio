#pragma once

#include <d3d9.h>

namespace mikudancestudio {

// D3DX can pad the image. Sample the last source row, even on a padded texture.
inline bool ReadTextureSample(IDirect3DTexture9& texture, UINT height, BYTE (&rgb)[3]) {
    D3DSURFACE_DESC desc{};
    if (!height || FAILED(texture.GetLevelDesc(0, &desc)) || height > desc.Height)
        return false;
    D3DLOCKED_RECT lock{};
    if (FAILED(texture.LockRect(0, &lock, nullptr, D3DLOCK_READONLY)))
        return false;
    const auto* pixel = static_cast<const BYTE*>(lock.pBits) + lock.Pitch * (height - 1);
    rgb[0] = pixel[2];
    rgb[1] = pixel[1];
    rgb[2] = pixel[0];
    texture.UnlockRect(0);
    return true;
}

inline void SetToonColor(float* color, const BYTE (&rgb)[3]) {
    for (int i = 0; i < 3; ++i)
        color[i] = rgb[i] / 256.0f;
}

} // namespace mikudancestudio
