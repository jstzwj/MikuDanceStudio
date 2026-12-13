#pragma once

#include <cstddef>
#include <cstring>

#include "mikudancestudio/model.hpp"
#include "selected_keys.hpp"

namespace mikudancestudio {

void BeginBoneKeyUndo(mdl::ModelRecord& model, int frame, std::size_t capacity);
void SnapshotBoneKeys(mdl::ModelRecord& model, int frame, const mdl::KeySlots& slots, HWND window);

inline void CaptureBonePose(mdl::BonePoseSnapshot& pose, const mdl::ModelRecord& model, int index) {
    const auto& bone = model.boneTable[index];
    pose.boneIndex = index;
    std::memcpy(pose.position, bone.trans, sizeof pose.position);
    std::memcpy(pose.rotation, bone.rotQuat, sizeof pose.rotation);
    pose.poseEdited = model.bonePhysicsState ? model.bonePhysicsState[index] : 0;
}

} // namespace mikudancestudio
