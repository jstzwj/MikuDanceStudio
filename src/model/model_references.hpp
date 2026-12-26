#pragma once

#include "mikudancestudio/accessory_layout.hpp"
#include "mikudancestudio/global_key_layout.hpp"
#include "mikudancestudio/menu_commands.h"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/panel_controls.hpp"

namespace mikudancestudio {

// Visit every allocated track slot, including keys outside the visible chain.
template <class Update> void UpdateModelParents(MMDApp& app, int slot, Update update) {
    const auto parent = [&](std::int32_t& model, std::int32_t& bone) {
        if (model == slot)
            update(model, bone, nullptr);
    };
    for (auto* model : app.state.modelSlots) {
        if (!model)
            continue;
        for (std::uint32_t i = 0; i < model->boneOrderCount; ++i) {
            auto& binding = model->boneOrderTable[i];
            parent(binding.linkedModel, binding.linkedBone);
        }
        for (std::size_t i = 0; i < mdl::kDisplayKeyCapacity; ++i) {
            auto* states = mdl::SelectorStates(model->displayKeys[i]);
            for (std::uint32_t j = 0; j < model->boneOrderCount; ++j)
                parent(states[j].modelIndex, states[j].boneIndex);
        }
    }

    parent(app.CameraParentModel(), app.CameraParentBone());
    for (std::size_t i = 0; i < mdl::kTimelineKeyCapacity; ++i) {
        auto& key = app.CameraKeys()[i];
        parent(key.parentModel, key.parentBone);
    }
    for (int i = 0; i < mdl::kAccessorySlotCount; ++i) {
        auto* accessory = app.AccessorySlot(i);
        if (!accessory)
            continue;
        parent(accessory->parentModel, accessory->parentBone);
        auto* keys = app.AccessoryKeys(i);
        if (!keys)
            continue;
        for (std::size_t j = 0; j < mdl::kTimelineKeyCapacity; ++j) {
            auto& key = keys[j];
            if (key.parentModel == slot)
                update(key.parentModel, key.parentBone, &key);
        }
    }
}

struct RemovedModel {
    int slot;
    int drawOrder;
    int calculationOrder;
};

inline void RemoveModelReferences(MMDApp& app, RemovedModel removed) {
    const HWND main = app.MainWindow();
    const HMENU menu = GetMenu(main);
    EnableMenuItem(menu, MDS_CMD_MODEL_DRAW_ORDER, MF_GRAYED);
    EnableMenuItem(menu, MDS_CMD_MODEL_CALCULATION_ORDER, MF_GRAYED);
    for (auto* model : app.state.modelSlots) {
        if (!model)
            continue;
        EnableMenuItem(menu, MDS_CMD_MODEL_DRAW_ORDER, MF_ENABLED);
        EnableMenuItem(menu, MDS_CMD_MODEL_CALCULATION_ORDER, MF_ENABLED);
        if (model->comboSelIndex > removed.drawOrder)
            --model->comboSelIndex;
        if (model->comboSelIndex2 > removed.calculationOrder)
            --model->comboSelIndex2;
    }

    const bool detachCamera = app.CameraParentModel() == removed.slot;
    UpdateModelParents(app, removed.slot,
                       [](std::int32_t& slot, std::int32_t& bone, mdl::AccessoryKey* key) {
                           slot = -1;
                           if (key)
                               key->visible = 0; // An accessory key keeps its original bone number.
                           else
                               bone = 0;
                       });
    if (detachCamera) {
        SendDlgItemMessageA(main, panel::kMainComboNormal, CB_SETCURSEL, 0, 0);
        SendDlgItemMessageA(main, panel::kBoneRegisterCombo, CB_RESETCONTENT, 0, 0);
    }
}

} // namespace mikudancestudio
