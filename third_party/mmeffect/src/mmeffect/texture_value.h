#pragma once

#include <d3d9.h>
#include <d3dx9.h>
#include <wrl/client.h>
#include <cstddef>
#include <vector>

namespace mme {

bool DecodeTextureValues(D3DFORMAT format, const void* pixels, size_t bytes,
                         D3DXVECTOR4* values, UINT count);

class TextureValue {
public:
    TextureValue(D3DXHANDLE param, D3DXHANDLE texture, UINT count)
        : param_(param), texture_(texture), values_(count, D3DXVECTOR4(0, 0, 0, 0)) {}

    void update(IDirect3DDevice9* device, ID3DXEffect* effect);

private:
    bool read(IDirect3DDevice9* device, ID3DXEffect* effect);
    D3DXHANDLE param_;
    D3DXHANDLE texture_;
    std::vector<D3DXVECTOR4> values_;
    Microsoft::WRL::ComPtr<IDirect3DSurface9> staging_;
};

} // namespace mme
