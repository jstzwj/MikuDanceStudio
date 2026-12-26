#include "model_skeleton.hpp"
#include "model_file.hpp"
#include "mikudancestudio/ported_funcs.hpp"

#include <algorithm>
#include <cstring>
#include <memory>

namespace mikudancestudio {
namespace {
#include "model_labels.inc"

constexpr int kInitialPhysicsPoseFrame = -296;

bool NeedsBinding(mdl::BoneType type) {
    return type == mdl::BoneType::Move || type == mdl::BoneType::Ik;
}
bool IsIkMember(mdl::BoneType type) {
    return type == mdl::BoneType::UnderIk || type == mdl::BoneType::Effector;
}
} // namespace

void InitBoneSortOrder(mdl::ModelRecord* model) {
    std::uint32_t count = 1;
    for (std::uint32_t i = 0; i < model->boneCount; ++i)
        if (NeedsBinding(model->boneTable[i].type))
            ++count;
    auto entries = std::make_unique<mdl::BoneOrderEntry[]>(count);
    entries[0].boneIndex = -1;
    entries[0].linkedModel = -1;
    std::uint32_t slot = 1;
    for (std::uint32_t i = 0; i < model->boneCount; ++i) {
        auto& bone = model->boneTable[i];
        if (!NeedsBinding(bone.type))
            continue;
        entries[slot].boneIndex = i;
        entries[slot].linkedModel = -1;
        bone.slotIndex = slot++;
    }
    delete[] model->boneOrderTable;
    model->boneOrderTable = entries.release();
    model->boneOrderCount = count;
}

void model_load::FinishSkeleton(mdl::ModelRecord& model) {
    auto* bones = model.boneTable;
    const bool pmx = model.physicsMode == 2;
    bool operationCenter = false;
    for (std::uint32_t i = 0; i < model.boneCount; ++i) {
        auto& bone = bones[i];
        if (!std::memcmp(bone.name, kNameCenter2Jp, 9)) {
            model.centerBone = i;
            operationCenter = true;
        } else if (!operationCenter && !std::memcmp(bone.name, kNameCenterJp, 9))
            model.centerBone = i;
        bone.rotQuat[3] = bone.rotQuat2[3] = 1.0f;
        bone.matWorld[0] = bone.matWorld[5] = bone.matWorld[10] = bone.matWorld[15] = 1.0f;
        bone.slotIndex = -1;
        bone.physicsPoseFrame = kInitialPhysicsPoseFrame;
        if (bone.parent >= static_cast<int>(model.boneCount) || bone.parent == static_cast<int>(i))
            throw InvalidModel{};
        const auto* parent = bone.parent < 0 ? nullptr : &bones[bone.parent];
        const bool inherits = bone.type == mdl::BoneType::RotateGrant ||
                              (pmx && (bone.flags & mdl::kBoneFlagInheritMask));
        bone.recomputeAfterIk = parent && parent->recomputeAfterIk;
        if (inherits) {
            if (static_cast<unsigned>(bone.tailIdx) >= model.boneCount)
                throw InvalidModel{};
            const auto source = bones[bone.tailIdx].type;
            if (source == mdl::BoneType::UnderIk || (!pmx && source == mdl::BoneType::Ik))
                bone.recomputeAfterIk = 1;
        }
        if (!pmx || !parent || bone.recomputeAfterIk)
            continue;
        bone.layer = (std::max)(bone.layer, parent->layer);
        if (!IsIkMember(bone.type) && IsIkMember(parent->type)) {
            if (bone.layer == (std::numeric_limits<int>::max)())
                throw InvalidModel{};
            ++bone.layer;
            model.maxBoneLayer = (std::max)(model.maxBoneLayer, bone.layer);
        }
    }
    InitBoneSortOrder(&model);
}

} // namespace mikudancestudio
