#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <type_traits>

#include "mikudancestudio/frame_registration_message.hpp"
#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/bone_axis.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/clipboard_layout.hpp"
#include "bone_name_lookup.hpp"
#include "global_key_track.hpp"

namespace mikudancestudio {
namespace {

template <class Key> void FindFreeSlot(const Key* keys, int& slot, int capacity) {
    while (slot >= 0 && slot < capacity && keys[slot].frame != 0)
        ++slot;
}

// Imports share a search cursor across the track. Single-frame edits use a local cursor.
template <class Key>
Key* RegisterFrame(mdl::ModelRecord& model, Key* keys, int capacity, int& cursor,
                   std::uint32_t root, std::uint32_t frame, std::uint32_t frameOffset = 0) {
    const auto index = mdl::FindKeyAtOrAfter(keys, frame, root);
    auto& current = keys[index];
    if (current.frame == frame) {
        if constexpr (std::is_same_v<Key, mdl::BoneKey>) {
            AppendBoneKeyToUndo(&model, index);
            model.maxFrame = std::max(model.maxFrame, frameOffset);
        }
        current.allocated = 1;
        return &current;
    }

    FindFreeSlot(keys, cursor, capacity);
    if (cursor < 0 || cursor >= capacity) {
        ShowFrameRegistrationLimit(model, capacity);
        return nullptr;
    }

    const bool append = current.frame < frame;
    const auto previous = append ? index : current.previous;
    auto& added = keys[cursor];
    auto lastFrame = frame;
    if constexpr (std::is_same_v<Key, mdl::BoneKey>) {
        AppendBoneKeyToUndo(&model, previous);
        if (!append) {
            AppendBoneKeyToUndo(&model, index);
            // MMD extends the timeline by the absolute bone frame only when appending.
            lastFrame = frameOffset;
        }
        AppendBoneKeyToUndo(&model, cursor);
    }

    keys[previous].next = cursor;
    added.previous = previous;
    if (!append) {
        current.previous = cursor;
        added.next = index;
    }
    added.frame = frame;
    added.allocated = 1;
    model.maxFrame = std::max(model.maxFrame, lastFrame);
    return &added;
}

bool StoreBoneKey(mdl::ModelRecord& model, int bone, const mdl::BoneClipboardRecord& source,
                  std::uint32_t offset, bool mirror) {
    auto* key = RegisterFrame(model, model.boneKeys, mdl::kBoneKeyCapacity, model.searchCursor,
                              bone, source.frame + offset, offset);
    if (!key)
        return false;
    const auto type = model.boneTable[bone].type;
    if (mirror || type == mdl::BoneType::RotateMove || type == mdl::BoneType::Move ||
        type == mdl::BoneType::Ik)
        std::memcpy(key->position, source.position, sizeof key->position);
    std::memcpy(key->rotation, source.rotation, sizeof key->rotation);
    std::memcpy(key->interpolation, source.interpolation, sizeof key->interpolation);
    key->physicsDisabled = source.physicsDisabled;
    if (mirror) {
        key->position[0] = -key->position[0];
        key->rotation[1] = -key->rotation[1];
        key->rotation[2] = -key->rotation[2];
    }
    return true;
}

template <class Entry>
const Entry* FindDisplayEntry(const Entry* entries, int count, const char* name) {
    for (int i = 0; i < count; ++i)
        if (std::strncmp(entries[i].boneName, name, sizeof entries[i].boneName) == 0)
            return &entries[i];
    return nullptr;
}

constexpr char kJpDispIkOp[] = "\x95\x5c\x8e\xa6\xa5IK\xa5\x8a\x4f\x90\x65";
constexpr char kJpBone01[] = "\xce\xde\xb0\xdd"
                             "01";

template <typename Key>
int MarkTrackRange(Key* keys, int root, std::uint32_t from, std::uint32_t to) {
    auto slot = mdl::FindKeyAtOrAfter(keys, from, root);
    if (keys[slot].frame < from || keys[slot].frame > to)
        return 0;
    for (;;) {
        keys[slot].allocated = 1;
        const auto next = keys[slot].next;
        if (!next || keys[next].frame > to)
            return slot;
        slot = next;
    }
}
} // namespace

void ResetBoneKeyCursor(mdl::ModelRecord* model) {
    model->searchCursor = static_cast<int>(model->boneCount);
    FindFreeSlot(model->boneKeys, model->searchCursor, mdl::kBoneKeyCapacity);
}

int ResetMorphKeyCursor(mdl::ModelRecord* model) {
    model->searchCursor = static_cast<int>(model->morphCount);
    FindFreeSlot(model->morphKeys, model->searchCursor, mdl::kMorphKeyCapacity);
    const int last = std::min(model->searchCursor, static_cast<int>(mdl::kMorphKeyCapacity) - 1);
    return last * (sizeof(mdl::MorphKey) / sizeof(std::uint32_t));
}

bool RegisterBoneKey(mdl::ModelRecord* model, mdl::BoneClipboardRecord& rec, int frameOffset,
                     unsigned char useSelected) {
    const int index = useSelected ? model->selectedBone : mdl::FindNamedBone(*model, rec.name);
    if (index < 0 || static_cast<std::uint32_t>(index) >= model->boneCount)
        return true;
    if (!mdl::ConstrainBoneRotation(*model, model->boneTable[index], rec.rotation))
        return false;
    return StoreBoneKey(*model, index, rec, frameOffset, false);
}

bool RegisterMirroredBoneKey(mdl::ModelRecord* model, mdl::BoneClipboardRecord& rec,
                             int frameOffset) {
    int boneIdx = mdl::FindOppositeBone(*model, rec.name);
    if (boneIdx < 0)
        boneIdx = mdl::FindNamedBone(*model, rec.name);
    if (boneIdx < 0)
        return true;
    const auto& bone = model->boneTable[boneIdx];
    if (mdl::HasFixedRotationAxis(bone)) {
        float boneAxis[3];
        if (!mdl::GetFixedRotationAxis(*model, bone, boneAxis))
            return false;

        float* const q = rec.rotation;
        float sourceAxis[3], angle;
        d3dx::Api::quatToAxisAngle(q, sourceAxis, &angle);
        if (!std::isfinite(q[3]))
            q[3] = 1.0f;
        float sinHalf;
        const float ww = q[3] * q[3];
        if (ww <= 1.0f) {
            sinHalf = sqrtf(1.0f - ww);
        } else {
            q[3] = 1.0f;
            sinHalf = 0.0f;
        }
        sourceAxis[0] = -sourceAxis[0];
        sinHalf = -sinHalf;
        const float dot =
            boneAxis[0] * sourceAxis[0] + boneAxis[1] * sourceAxis[1] + boneAxis[2] * sourceAxis[2];
        const float nA = sqrtf(boneAxis[0] * boneAxis[0] + boneAxis[1] * boneAxis[1] +
                               boneAxis[2] * boneAxis[2]);
        const float nB = sqrtf(sourceAxis[0] * sourceAxis[0] + sourceAxis[1] * sourceAxis[1] +
                               sourceAxis[2] * sourceAxis[2]);
        if (dot / (nA * nB) < 0.0f)
            sinHalf = -sinHalf;
        q[0] = sinHalf * boneAxis[0];
        q[1] = -sinHalf * boneAxis[1];
        q[2] = -sinHalf * boneAxis[2];
        d3dx::Api::quatNormalize(q, q);
    }
    return StoreBoneKey(*model, boneIdx, rec, frameOffset, true);
}

void RegisterMorphKeyCurrent(mdl::ModelRecord* model, int morph, int frame) {
    if (!model || !model->morphs || morph < 0 || (model->physicsMode != 2 && morph == 0))
        return;
    int cursor = static_cast<int>(model->morphCount);
    if (auto* key =
            RegisterFrame(*model, model->morphKeys, mdl::kMorphKeyCapacity, cursor, morph, frame))
        key->value = model->morphs[morph].value;
}

bool RegisterMorphKeyFromRecord(mdl::ModelRecord* model, const mdl::MorphClipboardRecord& rec,
                                int frameOffset) {
    for (std::uint32_t i = 0; i < model->morphCount; ++i) {
        if (std::strcmp(rec.name, model->morphs[i].name) != 0)
            continue;
        auto* key = RegisterFrame(*model, model->morphKeys, mdl::kMorphKeyCapacity,
                                  model->searchCursor, i, rec.frame + frameOffset);
        if (!key)
            return false;
        key->value = rec.value;
        break;
    }
    return true;
}

bool RegisterDisplayKeyFromRecord(mdl::ModelRecord* model, int frame, unsigned char visible,
                                  int ikCount, const mdl::IkClipboardState* ikEntries,
                                  int selectorCount, const mdl::SelectorClipboardState* selectors,
                                  int frameOffset) {
    auto* key =
        RegisterFrame(*model, model->displayKeys, mdl::kDisplayKeyCapacity, model->searchCursor, 0,
                      static_cast<std::uint32_t>(frame) + frameOffset);
    if (!key)
        return false;
    key->visible = visible;
    if (ikCount > 0) {
        for (std::uint32_t i = 0; i < model->ikChainCount; ++i) {
            const auto& bone = model->boneTable[model->ikChains[i].boneIndex];
            if (const auto* entry = FindDisplayEntry(ikEntries, ikCount, bone.name))
                mdl::IkStates(*key)[i] = entry->enabled;
        }
    }
    if (selectorCount > 0) {
        for (std::uint32_t i = 0; i < model->boneOrderCount; ++i) {
            // The model-wide root has no bone name to match on paste.
            const int index = model->boneOrderTable[i].boneIndex;
            if (index < 0 || static_cast<std::uint32_t>(index) >= model->boneCount)
                continue;
            const auto& bone = model->boneTable[index];
            if (const auto* entry = FindDisplayEntry(selectors, selectorCount, bone.name))
                mdl::SelectorStates(*key)[i] = {entry->modelIndex, entry->boneIndex};
        }
    }
    return true;
}

void RegisterDisplayKeyCurrent(mdl::ModelRecord* model, int frame) {
    int cursor = 1;
    auto* key =
        RegisterFrame(*model, model->displayKeys, mdl::kDisplayKeyCapacity, cursor, 0, frame);
    if (!key)
        return;
    key->visible = model->loadComplete;
    for (std::uint32_t i = 0; i < model->ikChainCount; ++i)
        mdl::IkStates(*key)[i] = model->ikChains[i].enabled;
    for (std::uint32_t i = 0; i < model->boneOrderCount; ++i) {
        const auto& binding = model->boneOrderTable[i];
        mdl::SelectorStates(*key)[i] = {binding.linkedModel, binding.linkedBone};
    }
}

int MarkKeyTrackRangeByName(mdl::ModelRecord* model, std::uint32_t from, std::uint32_t to,
                            const char* name) {
    mdl::ModelRecord& record = *model;

    const int facialCount = record.facialFrameCount;
    if (facialCount > 0) {
        mdl::FrameGroup* const groups = model->displayFrames;
        for (int g = 0; g < facialCount; ++g) {
            if (std::strcmp(name, groups[g].name) == 0)
                return MarkTrackRange(model->morphKeys, groups[g].targetIndex, from, to);
        }
    }

    if (std::strcmp(name, kJpDispIkOp) == 0 || std::strcmp(name, "disp/IK/OP") == 0) {
        return MarkTrackRange(model->displayKeys, 0, from, to);
    }

    const mdl::BoneRecord* const rootBone = model->boneTable;
    if (std::strcmp(name, rootBone->name) == 0 || std::strcmp(name, rootBone->nameEn) == 0) {
        return MarkTrackRange(model->boneKeys, 0, from, to);
    }

    if (std::strcmp(name, kJpBone01) == 0 || std::strcmp(name, "bone01") == 0) {
        return MarkTrackRange(model->boneKeys, 0, from, to);
    }

    const std::int32_t groupCount = static_cast<std::int32_t>(record.displayBoneCount);
    if (groupCount > 0) {
        mdl::FrameGroup* const groups = model->displayBones;
        for (std::int32_t g = 0; g < groupCount; ++g) {
            if (std::strcmp(name, groups[g].name) == 0 || std::strcmp(name, groups[g].nameEn) == 0)
                return MarkTrackRange(model->boneKeys, groups[g].targetIndex, from, to);
        }
    }
    return 0;
}
} // namespace mikudancestudio
