#pragma once

namespace mikudancestudio {

inline constexpr float kViewQuarterTurn = 1.5708f;
inline constexpr float kViewHalfTurn = 3.141592f;

class MMDApp;
enum class ViewPreset { Front, Back, Top, Left, Right, Bottom, CloseUp };

void ApplyViewPreset(MMDApp& app, ViewPreset preset);

} // namespace mikudancestudio
