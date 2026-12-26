#pragma once

#include "mikudancestudio/accessory_layout.hpp"
#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"

namespace mikudancestudio {

inline const mdl::ModelRecord* AccessoryParentModel(const MMDApp& app,
                                                    const mdl::AccessoryRecord& accessory) {
    const int slot = accessory.parentModel;
    return slot >= 0 && slot < kModelSlotCount ? app.ModelSlot(slot) : nullptr;
}

inline D3DXMATRIX AccessoryWorldMatrix(const MMDApp& app, const mdl::AccessoryRecord& accessory) {
    D3DXMATRIX world, step;
    const float scale = accessory.scale * 10.0f;
    D3DXMatrixScaling(&world, scale, scale, scale);
    D3DXMatrixRotationZ(&step, accessory.rotation[2]);
    D3DXMatrixMultiply(&world, &world, &step);
    D3DXMatrixRotationX(&step, accessory.rotation[0]);
    D3DXMatrixMultiply(&world, &world, &step);
    D3DXMatrixRotationY(&step, accessory.rotation[1]);
    D3DXMatrixMultiply(&world, &world, &step);
    D3DXMatrixTranslation(&step, accessory.position[0], accessory.position[1],
                          accessory.position[2]);
    D3DXMatrixMultiply(&world, &world, &step);

    // Keep the two translations separate. Combining them changes rounding before the bone pose.
    D3DXMATRIX pose;
    D3DXMatrixIdentity(&pose);
    const auto* model = AccessoryParentModel(app, accessory);
    const unsigned index =
        accessory.parentBone < 0 ? 0u : static_cast<unsigned>(accessory.parentBone);
    if (model && model->boneTable && index < model->boneCount) {
        const auto& bone = model->boneTable[index];
        D3DXMatrixTranslation(&step, bone.position[0], bone.position[1], bone.position[2]);
        pose = d3dx::LoadMatrix(bone.matInit);
    } else {
        D3DXMatrixIdentity(&step);
    }
    D3DXMatrixMultiply(&world, &world, &step);
    D3DXMatrixMultiply(&world, &world, &pose);
    return world;
}

} // namespace mikudancestudio
