#pragma once

#include <cstdint>

struct D3DXVECTOR3;

namespace mikudancestudio {

class MMDApp;
enum class CameraAttachmentReference : std::uint8_t;

// MMD moves the focus and rotation into WORLD. VIEW starts at this eye.
D3DXVECTOR3 CameraEye(MMDApp& app);
void ApplyCameraProjection(MMDApp& app);
void ResetCameraBasis(MMDApp& app);
void DetachCameraParent(MMDApp& app);
void AdjustCameraReference(MMDApp& app, CameraAttachmentReference previous);

} // namespace mikudancestudio
