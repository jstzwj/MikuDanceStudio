#pragma once

#include <d3d9.h>

namespace mikudancestudio {
class D3DRenderer;
class MMDApp;

namespace capture {

bool PrepareSize(MMDApp& app);
bool PrepareTarget(D3DRenderer& renderer);
bool BindTarget(D3DRenderer& renderer);
IDirect3DSurface9* BackBuffer(D3DRenderer& renderer);
bool RestoreTarget(D3DRenderer& renderer);
void RestoreSize(MMDApp& app, bool resetRequired = false);
HRESULT CopyRect(IDirect3DDevice9* device, IDirect3DSurface9* source, const RECT& from,
                 IDirect3DSurface9* target, const RECT* to = nullptr);
HRESULT ReadTarget(IDirect3DDevice9* device, IDirect3DSurface9* source, IDirect3DSurface9* system);
bool Downsample(MMDApp& app);
void UpdateAccessoryTexture(MMDApp& app);

} // namespace capture
} // namespace mikudancestudio
