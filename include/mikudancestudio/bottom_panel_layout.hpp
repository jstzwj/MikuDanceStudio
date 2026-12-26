#pragma once

#include <cstdint>

#include "mikudancestudio/mmd_app.hpp"

namespace mikudancestudio {

enum class BottomPanelLayer {
    Paint,
    Controls
};

// X coordinates are relative to the fully expanded panel strip. Hidden controls
// are positioned as well, so mode switches can show them immediately.
struct BottomPanelLayout {
    int light;
    int selfShadow;
    int accessory;
    int morph;
    int playback;
};

inline BottomPanelLayout
ComputeBottomPanelLayout(const MMDApp* app, BottomPanelLayer layer = BottomPanelLayer::Paint) {
    const bool camera = app->CameraMode() != 0;
    const auto collapsed = [&](UiPanel panel) { return !app->PanelExpanded(panel); };
    BottomPanelLayout layout{};
    layout.light = camera && collapsed(UiPanel::Camera) ? 117 : -18;
    layout.selfShadow = layout.light;
    if (camera && collapsed(UiPanel::Light))
        layout.selfShadow += 162;
    layout.accessory = layout.selfShadow;
    if (camera && collapsed(UiPanel::SelfShadow)) {
        // MMD shifts controls one pixel farther than their painted backgrounds.
        layout.accessory += layer == BottomPanelLayer::Controls ? 160 : 159;
    }
    if (camera) {
        layout.playback = layout.accessory - 180;
        if (collapsed(UiPanel::Accessory))
            layout.playback += 178;
        layout.morph = layout.playback;
    } else {
        layout.morph = collapsed(UiPanel::Bone) ? 214 : 35;
        layout.playback = layout.morph + 13;
        if (collapsed(UiPanel::Morph))
            layout.playback += 251;
    }
    return layout;
}

} // namespace mikudancestudio
