#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/model.hpp"

#include "keyframe_common.hpp"
#include "../app/keyframe_time.hpp"

namespace mikudancestudio {
namespace timeline {

bool SupportsTranslation(const mdl::BoneRecord& bone) {
    return static_cast<std::int8_t>(bone.type) <=
               static_cast<std::int8_t>(mdl::BoneType::Effector) ||
           bone.type == mdl::BoneType::FixedAxis;
}

namespace {

// Visibility and IK keys do not end an unchanged parent binding.
void ApplyParentInterval(mdl::BoneOrderEntry& binding, const mdl::DisplayKey* keys,
                         std::uint32_t index, std::uint32_t slot) {
    const auto& parent = mdl::SelectorStates(keys[index])[slot];
    const auto sameParent = [&](std::uint32_t other) {
        const auto& ref = mdl::SelectorStates(keys[other])[slot];
        return ref.modelIndex == parent.modelIndex && ref.boneIndex == parent.boneIndex;
    };
    auto first = index;
    while (keys[first].frame && sameParent(keys[first].previous))
        first = keys[first].previous;
    auto next = keys[index].next;
    while (next && sameParent(next))
        next = keys[next].next;

    binding.linkedModel = parent.modelIndex;
    binding.linkedBone = parent.boneIndex;
    binding.windowStart = keys[first].frame;
    binding.windowEnd = next ? keys[next].frame : 0;
}

std::uint32_t ParentChangeFrame(const mdl::BoneOrderEntry* binding, std::uint32_t from,
                                std::uint32_t to) {
    if (!binding)
        return 0;
    if (from < binding->windowStart && binding->windowStart < to)
        return binding->windowStart;
    if (from < binding->windowEnd && binding->windowEnd <= to)
        return binding->windowEnd;
    return 0;
}

} // namespace

void ApplyDisplayKey(mdl::ModelRecord& model, std::uint32_t index) {
    const auto* keys = model.displayKeys;
    const auto& key = keys[index];
    model.loadComplete = key.visible;
    const auto* enabled = mdl::IkStates(key);
    for (std::uint32_t i = 0; i < model.ikChainCount; ++i)
        model.ikChains[i].enabled = enabled[i];

    for (std::uint32_t i = 0; i < model.boneOrderCount; ++i)
        ApplyParentInterval(model.boneOrderTable[i], keys, index, i);
}

void CopyBoneKey(mdl::BoneRecord& bone, const mdl::BoneKey& key) {
    std::memcpy(bone.rotQuat, key.rotation, sizeof(bone.rotQuat));
    std::memcpy(bone.trans, key.position, sizeof(bone.trans));
}

namespace {

void InterpolateRotation(float* result, const float* from, const float* to, float t,
                         Evaluation evaluation) {
    using Real = FrameTime;
    const float dot = static_cast<float>(Real(from[0]) * to[0] + Real(from[1]) * to[1] +
                                         Real(from[2]) * to[2] + Real(from[3]) * to[3]);
    if (static_cast<float>(Real(1) - Real(dot) * dot) == 0.0f) {
        std::memcpy(result, from, 4 * sizeof(float));
        return;
    }

    const float cosine = dot > 1 ? 0.999999f : dot < -1 ? -0.999999f : dot;
    float angle = static_cast<float>(std::acos(Real(cosine)));
    const bool reverse = angle > 3.141592f * 0.5f && cosine < 0.0f;
    if (reverse)
        angle = static_cast<float>(std::acos(-Real(cosine)));
    const auto sine = [](float value) { return static_cast<float>(std::sin(Real(value))); };
    const float denominator = sine(angle);
    float left = sine(static_cast<float>((Real(1) - t) * angle));
    float right = sine(t * angle);
    // Playback rounds the reciprocal once. A direct seek divides each weight.
    if (evaluation == Evaluation::Playback) {
        const float inverse = 1.0f / denominator;
        left *= inverse;
        right *= inverse;
    } else {
        left /= denominator;
        right /= denominator;
    }
    if (reverse)
        right = -right;
    for (int i = 0; i < 4; ++i)
        result[i] = static_cast<float>(Real(from[i]) * left + Real(to[i]) * right);
}

void CapturePhysicsPose(mdl::BoneRecord& bone, std::uint32_t frame) {
    bone.physicsPoseFrame = static_cast<std::int32_t>(frame);
    std::memcpy(bone.ikWorkingPos, bone.ikBackup, sizeof(bone.ikWorkingPos));
    std::memcpy(bone.ikWorkingQuat, bone.ikBackup + 3, sizeof(bone.ikWorkingQuat));
}

} // namespace

void EvaluateBone(mdl::ModelRecord& model, int boneIndex, std::uint32_t keyIndex, double frame,
                  int physicsMode, Evaluation evaluation) {
    auto& bone = model.boneTable[boneIndex];
    const auto& key = model.boneKeys[keyIndex];
    const auto* binding = bone.slotIndex >= 0 ? &model.boneOrderTable[bone.slotIndex] : nullptr;
    const bool playback = evaluation == Evaluation::Playback;
    const bool blendPhysics = playback ? physicsMode >= 2 : physicsMode == 3;
    const bool useKeyPhysics = blendPhysics || physicsMode == 2;
    const auto changePhysics = [&](std::uint8_t disabled) {
        if (bone.hasRigidBody && physicsMode >= 2 && bone.physicsDisabled != disabled) {
            NotifyBonePhysicsMode(&model, boneIndex, disabled);
            bone.physicsDisabled = disabled;
        }
    };
    const auto time = [playback](std::uint32_t value) -> double {
        return playback ? static_cast<double>(static_cast<FrameTime>(value)) : value;
    };

    if (frame > time(key.frame)) {
        CopyBoneKey(bone, key);
        changePhysics(key.physicsDisabled);
        if (binding && key.frame < binding->windowStart && time(binding->windowStart) <= frame) {
            std::memset(bone.trans, 0, sizeof(bone.trans));
            std::fill_n(bone.rotQuat, 3, 0.0f);
            if (!playback)
                bone.rotQuat[3] = 1;
        }
        if (!playback || !binding || !binding->windowEnd)
            return;
    }

    if (frame == time(key.frame)) {
        CopyBoneKey(bone, key);
        if (bone.hasRigidBody && blendPhysics && !key.physicsDisabled && key.next &&
            model.boneKeys[key.next].physicsDisabled == 1) {
            changePhysics(1);
            CapturePhysicsPose(bone, key.frame);
            std::memcpy(bone.trans, bone.ikWorkingPos, sizeof(bone.trans));
            std::memcpy(bone.rotQuat, bone.ikWorkingQuat, sizeof(bone.rotQuat));
        } else if (useKeyPhysics) {
            changePhysics(key.physicsDisabled);
        }
        return;
    }

    const auto& previous = model.boneKeys[key.previous];
    auto start = previous.frame;
    const float* position = previous.position;
    const float* rotation = previous.rotation;
    if (bone.hasRigidBody && blendPhysics && key.physicsDisabled == 1 &&
        !previous.physicsDisabled) {
        changePhysics(1);
        const auto captured = static_cast<std::uint32_t>(bone.physicsPoseFrame);
        if (captured < start || captured >= key.frame)
            CapturePhysicsPose(bone, start);
        start = static_cast<std::uint32_t>(bone.physicsPoseFrame);
        position = bone.ikWorkingPos;
        rotation = bone.ikWorkingQuat;
    } else if (useKeyPhysics) {
        changePhysics(previous.physicsDisabled);
    }

    // Parent changes split an interval into two held poses.
    if (const auto boundary = ParentChangeFrame(binding, start, key.frame)) {
        if (frame >= time(boundary)) {
            CopyBoneKey(bone, key);
        } else {
            std::memcpy(bone.trans, position, sizeof(bone.trans));
            std::memcpy(bone.rotQuat, rotation, sizeof(bone.rotQuat));
        }
        return;
    }

    const float t = playback ? Fraction(static_cast<FrameTime>(frame), start, key.frame)
                             : Fraction(static_cast<std::uint32_t>(frame), start, key.frame);
    InterpolateRotation(bone.rotQuat, rotation, key.rotation, BoneEase(&model, 3, keyIndex, t),
                        evaluation);
    if (!SupportsTranslation(bone))
        return;
    for (int axis = 0; axis < 3; ++axis) {
        const float delta = key.position[axis] - position[axis];
        if (delta == 0) {
            bone.trans[axis] = position[axis];
            continue;
        }
        const float eased = BoneEase(&model, axis, keyIndex, t);
        if (playback)
            bone.trans[axis] = eased * delta + position[axis];
        else
            bone.trans[axis] = static_cast<float>(FrameTime(eased) * delta + position[axis]);
    }
}

} // namespace timeline
} // namespace mikudancestudio
