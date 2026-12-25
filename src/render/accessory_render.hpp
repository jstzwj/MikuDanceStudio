#pragma once

struct ID3DXEffect;

namespace mikudancestudio {

class MMDApp;

enum class AccessoryLayer { BeforeModels, AfterModels, Standalone };

void DrawAccessoryRange(MMDApp* app, int firstOrder, int lastOrder, ID3DXEffect* effect,
                        AccessoryLayer layer);

} // namespace mikudancestudio
