#pragma once

namespace mikudancestudio {

class D3DRenderer;

bool EnsureShadowTexture(D3DRenderer& renderer);
bool EnsureShadowSurfaces(D3DRenderer& renderer);
void ReleaseShadowResources(D3DRenderer& renderer);

} // namespace mikudancestudio
