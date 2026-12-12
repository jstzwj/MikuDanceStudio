#pragma once

#include <cstddef>

#include "mikudancestudio/accessory_layout.hpp"
#include "mikudancestudio/global_key_layout.hpp"
#include "mikudancestudio/mmd_app.hpp"

namespace mikudancestudio::editor {

template <typename Key> inline void ClearModelKeyMarks(Key* keys, std::size_t capacity) {
    for (std::size_t i = 0; i < capacity; ++i) {
        keys[i].allocated = 0;
    }
}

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

} // namespace mikudancestudio::editor
