#pragma once

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"

namespace mikudancestudio {

enum class ModelOrder {
    Draw,
    Calculation
};

// Duplicate order values resolve to the first occupied slot, including on a skipped pass.
inline int FindOrderedModel(const MMDApp& app, ModelOrder order, int rank) {
    for (int slot = 0; slot < kModelSlotCount; ++slot) {
        const auto* model = app.ModelSlot(slot);
        if (!model)
            continue;
        const int value = order == ModelOrder::Draw ? model->comboSelIndex : model->comboSelIndex2;
        if (value == rank)
            return slot;
    }
    return -1;
}

template <class Visit> void ForEachOrderedModel(MMDApp& app, ModelOrder order, Visit visit) {
    for (int rank = 0; rank < kModelSlotCount; ++rank) {
        const int slot = FindOrderedModel(app, order, rank);
        if (slot >= 0)
            visit(slot, *app.ModelSlot(slot));
    }
}

} // namespace mikudancestudio
