#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>
#include <vector>

#include "mikudancestudio/model.hpp"

namespace mikudancestudio::mdl {

template <class Key> void ClearModelKeyMarks(Key* keys, std::size_t capacity) {
    for (std::size_t i = 0; i < capacity; ++i)
        keys[i].allocated = 0;
}

inline void ClearModelKeySelection(ModelRecord& model) {
    ClearModelKeyMarks(model.boneKeys, kBoneKeyCapacity);
    ClearModelKeyMarks(model.morphKeys, kMorphKeyCapacity);
    ClearModelKeyMarks(model.displayKeys, kDisplayKeyCapacity);
}

// Clipboard and VMD records are emitted in storage order, with a shared origin
// across all selected tracks. Colliding keys are applied in this same order.
using KeySlots = std::vector<std::uint32_t>;

template <class Key>
KeySlots SelectedSlots(const Key* keys, std::size_t capacity, std::uint8_t Key::* selected,
                       std::uint32_t& start) {
    KeySlots slots;
    for (std::uint32_t i = 0; i < capacity; ++i) {
        if (keys[i].*selected) {
            slots.push_back(i);
            start = std::min(start, keys[i].frame);
        }
    }
    return slots;
}

struct ModelKeySelection {
    std::uint32_t start = std::numeric_limits<std::uint32_t>::max();
    KeySlots bones;
    KeySlots morphs;
    KeySlots displays;

    explicit ModelKeySelection(const ModelRecord& model)
        : bones(SelectedSlots(model.boneKeys, kBoneKeyCapacity, &BoneKey::allocated, start)),
          morphs(SelectedSlots(model.morphKeys, kMorphKeyCapacity, &MorphKey::allocated, start)),
          displays(SelectedSlots(model.displayKeys, kDisplayKeyCapacity, &DisplayKey::allocated,
                                 start)) {}
};

template <class Key>
std::uint32_t TrackRoot(const Key* keys, std::uint32_t slot, std::uint32_t roots,
                        std::size_t capacity) {
    for (std::size_t links = 0; slot >= roots; ++links) {
        if (slot >= capacity || links >= capacity)
            return roots;
        slot = keys[slot].previous;
    }
    return slot;
}
} // namespace mikudancestudio::mdl
