#pragma once

#include <algorithm>
#include <cstddef>
#include <limits>
#include <vector>

#include "mikudancestudio/accessory_layout.hpp"
#include "mikudancestudio/global_key_layout.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "../model/selected_keys.hpp"

namespace mikudancestudio::editor {

struct GlobalKeySelection {
    struct AccessorySlot {
        int accessory;
        std::uint32_t index;
    };

    std::uint32_t start = std::numeric_limits<std::uint32_t>::max();
    mdl::KeySlots cameras, lights, shadows, gravity;
    std::vector<AccessorySlot> accessories;

    explicit GlobalKeySelection(MMDApp& app)
        : cameras(mdl::SelectedSlots(app.CameraKeys(), mdl::kTimelineKeyCapacity,
                                     &mdl::CameraKey::selected, start)),
          lights(mdl::SelectedSlots(app.LightKeys(), mdl::kTimelineKeyCapacity,
                                    &mdl::LightKey::selected, start)),
          shadows(mdl::SelectedSlots(app.ShadowKeys(), mdl::kTimelineKeyCapacity,
                                     &mdl::SelfShadowKey::selected, start)),
          gravity(mdl::SelectedSlots(app.GravityKeys(), mdl::kTimelineKeyCapacity,
                                     &mdl::GravityKey::selected, start)) {
        // Equal-index records are emitted in accessory slot order.
        for (std::uint32_t index = 0; index < mdl::kTimelineKeyCapacity; ++index) {
            for (int slot = 0; slot < mdl::kAccessorySlotCount; ++slot) {
                const auto* keys = app.AccessoryKeys(slot);
                if (keys && keys[index].selected) {
                    accessories.push_back({slot, index});
                    start = std::min(start, keys[index].frame);
                }
            }
        }
    }
};

inline void ClearGlobalKeySelection(MMDApp& app) {
    for (std::size_t i = 0; i < mdl::kTimelineKeyCapacity; ++i) {
        app.CameraKeys()[i].selected = 0;
        app.LightKeys()[i].selected = 0;
        app.ShadowKeys()[i].selected = 0;
        app.GravityKeys()[i].selected = 0;
    }
    for (int slot = 0; slot < mdl::kAccessorySlotCount; ++slot) {
        auto* keys = app.AccessoryKeys(slot);
        if (!keys)
            continue;
        for (std::size_t i = 0; i < mdl::kTimelineKeyCapacity; ++i)
            keys[i].selected = 0;
    }
}

inline void BeginGlobalKeyEdit(MMDApp& app) {
    app.SceneModified() = 1;
    ClearGlobalKeySelection(app);
}

} // namespace mikudancestudio::editor
