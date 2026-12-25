#pragma once

struct ID3DXEffect;

namespace mikudancestudio {

class MMDApp;

inline constexpr unsigned kManagedMeshOptions = 0x220; // D3DXMESH_MANAGED

enum class AccessoryLayer { BeforeModels, AfterModels, Standalone };

void DrawAccessoryRange(MMDApp* app, int firstOrder, int lastOrder, ID3DXEffect* effect,
                        AccessoryLayer layer);

} // namespace mikudancestudio
