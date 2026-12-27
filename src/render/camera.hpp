#pragma once

struct D3DXVECTOR3;

namespace mikudancestudio {

class MMDApp;

// MMD moves the focus and rotation into WORLD. VIEW starts at this eye.
D3DXVECTOR3 CameraEye(MMDApp& app);
void ApplyCameraProjection(MMDApp& app);

} // namespace mikudancestudio
