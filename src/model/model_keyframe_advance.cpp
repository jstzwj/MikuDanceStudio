#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <cmath>
#include <cstdint>
#include <cstring>

#include "btBulletDynamicsCommon.h"

#include "mikudancestudio/model.hpp"
#include "mikudancestudio/ported_funcs.hpp"

#include "keyframe_common.hpp"

#include "../app/keyframe_time.hpp"

namespace mikudancestudio {

float BoneEase(const mdl::ModelRecord* model, int channel, int keyIdx, float t) {
    const auto& curve = model->boneKeys[keyIdx].interpolation;
    const auto control = [&](int index) {
        return static_cast<std::int8_t>(curve[channel + 4 * index]);
    };
    const auto x1 = control(0), y1 = control(1), x2 = control(2), y2 = control(3);
    if (x1 == y1 && x2 == y2)
        return t;

    // The original x87 path rounds the two control weights to float before the search.
    constexpr float scale = 0.023622f;
    const float a = x1 * scale;
    const float b = x2 * scale;
    float u = 0.5f, step = 0.25f;
    for (int i = 0; i < 12; ++i) {
        const float v = 1.0f - u;
        const float x = v * v * u * a + v * u * u * b + u * u * u;
        if (x == t)
            break;
        u += x >= t ? -step : step;
        step *= 0.5f;
    }
    const float v = 1.0f - u;
    const float first = v * v * u * y1 * scale;
    const float second = v * u * u * y2 * scale;
    return first + second + u * u * u;
}

void NotifyBonePhysicsMode(mdl::ModelRecord* model, int boneIndex, unsigned char disabled) {
    for (std::uint32_t i = 0; i < model->rigidCount; ++i) {
        auto& rigid = model->rigidTable[i];
        if (rigid.staticFlag || rigid.boneIndex != boneIndex || !rigid.body)
            continue;
        const int flags = rigid.body->getCollisionFlags();
        if (disabled) {
            rigid.body->setCollisionFlags(flags | btCollisionObject::CF_KINEMATIC_OBJECT);
            rigid.mode = 0;
        } else {
            rigid.body->setCollisionFlags(flags & ~btCollisionObject::CF_KINEMATIC_OBJECT);
            rigid.mode = rigid.kinematicFlag ? 2 : 1;
        }
    }
}

void ApplyModelBonePhysicsMode(mdl::ModelRecord* model, int mode) {
    if (mode < 0)
        return;
    for (std::uint32_t i = 0; i < model->boneCount; ++i) {
        const auto& bone = model->boneTable[i];
        if (bone.hasRigidBody)
            NotifyBonePhysicsMode(model, i, mode == 0 || (mode >= 2 && bone.physicsDisabled));
    }
}

void InitModelTrackCursors(mdl::ModelRecord* model, float cursor, int physicsMode) {
    const float frame = cursor * 30.0f;
    model->displayKeyCursor = 0;
    model->displayTrackActive =
        timeline::AdvanceTrack(model->displayKeys, model->displayKeyCursor, frame);
    if (!model->displayTrackActive)
        timeline::ApplyDisplayKey(*model, model->displayKeyCursor);

    for (std::uint32_t i = 0; i < model->morphCount; ++i) {
        auto& index = model->morphKeyCursors[i];
        index = i;
        model->morphTrackActive[i] = timeline::AdvanceTrack(model->morphKeys, index, frame);
        if (!model->morphTrackActive[i])
            model->morphs[i].value = model->morphKeys[index].value;
    }
    for (std::uint32_t i = 0; i < model->boneCount; ++i) {
        auto& bone = model->boneTable[i];
        if (bone.type == mdl::BoneType::InertTip) {
            model->boneTrackActive[i] = 0;
            continue;
        }
        auto& index = model->boneKeyCursors[i];
        index = i;
        model->boneTrackActive[i] = timeline::AdvanceTrack(model->boneKeys, index, frame);
        const auto& key = model->boneKeys[index];
        if (!model->boneTrackActive[i])
            timeline::CopyBoneKey(bone, key);
        if (bone.hasRigidBody) {
            if (physicsMode >= 2)
                NotifyBonePhysicsMode(model, i, key.physicsDisabled);
            bone.physicsDisabled = key.physicsDisabled;
        }
    }
}

void AdvanceModelKeyframes(mdl::ModelRecord* model, float cursor, int physicsMode) {
    const auto frame = timeline::PlaybackFrame(cursor);
    if (model->displayTrackActive) {
        auto& index = model->displayKeyCursor;
        model->displayTrackActive = timeline::AdvanceTrack(model->displayKeys, index, frame);
        const auto& key = model->displayKeys[index];
        timeline::ApplyDisplayKey(
            *model, frame < static_cast<timeline::FrameTime>(key.frame) ? key.previous : index);
    }

    for (std::uint32_t i = 0; i < model->morphCount; ++i) {
        if (!model->morphTrackActive[i])
            continue;
        auto& index = model->morphKeyCursors[i];
        model->morphTrackActive[i] = timeline::AdvanceTrack(model->morphKeys, index, frame);
        const auto& key = model->morphKeys[index];
        float value = key.value;
        if (frame < static_cast<timeline::FrameTime>(key.frame)) {
            const auto& previous = model->morphKeys[key.previous];
            const float t = timeline::Fraction(frame, previous.frame, key.frame);
            value = static_cast<float>(timeline::FrameTime(t) * (key.value - previous.value) +
                                       previous.value);
        }
        model->morphs[i].value = value;
    }

    for (std::uint32_t i = 0; i < model->boneCount; ++i) {
        if (!model->boneTrackActive[i])
            continue;
        auto& index = model->boneKeyCursors[i];
        const bool hasKey = timeline::AdvanceTrack(model->boneKeys, index, frame);
        const int slot = model->boneTable[i].slotIndex;
        // A later outside-parent switch keeps the final segment active.
        model->boneTrackActive[i] =
            hasKey || (slot >= 0 && model->boneOrderTable[slot].windowEnd != 0);
        timeline::EvaluateBone(*model, i, index, frame, physicsMode,
                               timeline::Evaluation::Playback);
    }
}

} // namespace mikudancestudio
