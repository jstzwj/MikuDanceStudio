#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <CommCtrl.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <type_traits>

#include "mikudancestudio/frame_registration_message.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "../window/slider_position.hpp"
#include "bone_edit_history.hpp"
#include "key_links.hpp"
#include "../window/edit_history.hpp"

namespace mikudancestudio {
namespace {

using mdl::BoneKeyUndoEntry;

mdl::UndoRecord& CurrentUndo(mdl::ModelRecord* model) {
    return model->undoRings[0].slots[model->UndoCursor()];
}

mdl::UndoRecord& UndoAt(mdl::ModelRecord* model, int index) {
    return model->undoRings[0].slots[index];
}

mdl::UndoRecord& RedoAt(mdl::ModelRecord* model, int index) {
    return model->undoRings[1].slots[index];
}

void SetFrameEdit(mdl::ModelRecord* model, int frame) {
    char text[0x100];
    sprintf_s(text, sizeof(text), "%d", frame);
    const HWND edit = GetDlgItem(static_cast<HWND>(model->hwnd), panel::kCurrentFrameEdit);
    const int length = GetWindowTextLengthA(edit);
    SendMessageA(edit, EM_SETSEL, 0, length);
    SendMessageA(edit, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(text));
}

void RestorePose(mdl::ModelRecord& model, const mdl::BonePoseSnapshot* source, int count,
                 mdl::BonePoseSnapshot* inverse = nullptr) {
    for (int i = 0; i < count; ++i) {
        const auto& pose = source[i];
        const int index = pose.boneIndex;
        if (inverse)
            CaptureBonePose(inverse[i], model, index);
        auto& bone = model.boneTable[index];
        std::memcpy(bone.trans, pose.position, sizeof pose.position);
        std::memcpy(bone.rotQuat, pose.rotation, sizeof pose.rotation);
        if (model.bonePhysicsState)
            model.bonePhysicsState[index] = pose.poseEdited;
    }
}

int NextSlot(int cursor) {
    return (cursor + 1) % mdl::kUndoHistoryDepth;
}

int PreviousSlot(int cursor) {
    return cursor ? cursor - 1 : mdl::kUndoHistoryDepth - 1;
}

mdl::UndoRecord& AdvanceUndo(mdl::ModelRecord& model) {
    model.undoDirty = 1;
    model.redoDirty = 0;
    model.UndoCursor() = NextSlot(model.UndoCursor());
    model.LatestUndoCursor() = model.UndoCursor();
    return CurrentUndo(&model);
}

struct FreeUndoStorage {
    void operator()(void* p) const noexcept { ::operator delete(p); }
};

template <class T> auto MakeUndoBuffer(std::size_t count) {
    static_assert(std::is_trivial_v<T>);
    if (count > std::numeric_limits<std::size_t>::max() / sizeof(T))
        throw std::bad_array_new_length();
    auto* data = static_cast<T*>(::operator new(count * sizeof(T)));
    std::uninitialized_value_construct_n(data, count);
    return std::unique_ptr<T[], FreeUndoStorage>(data);
}

template <class T> void ReplaceBuffer(T*& slot, std::size_t count) {
    auto buffer = MakeUndoBuffer<T>(count);
    ::operator delete(slot);
    slot = buffer.release();
}

auto SnapshotPose(const mdl::ModelRecord& model) {
    auto pose = MakeUndoBuffer<mdl::BonePoseSnapshot>(model.boneCount);
    for (std::uint32_t i = 0; i < model.boneCount; ++i)
        CaptureBonePose(pose[i], model, static_cast<int>(i));
    return pose;
}

template <class Key> void RemoveKey(Key* keys, std::size_t slot, std::size_t roots) {
    auto& key = keys[slot];
    key.frame = 0;
    if (slot >= roots)
        mdl::UnlinkKey(keys, key);
    key.allocated = 0;
}

float BoneKeyValue(const mdl::BoneKey* keys, int index, int lane) {
    return keys[index].position[lane];
}

void ResetBoneInterpolation(mdl::BoneKey& record, int lane) {
    record.interpolation[lane] = 20;
    record.interpolation[lane + 4] = 20;
    record.interpolation[lane + 8] = 107;
    record.interpolation[lane + 12] = 107;
}

// Rotation always uses the default Bezier curve.
void RebuildBoneInterpolation(mdl::ModelRecord* model, int index, int lane) {
    mdl::BoneKey* const keys = model->boneKeys;
    mdl::BoneKey& record = keys[index];
    if (lane >= 3 || index < static_cast<int>(model->boneCount)) {
        ResetBoneInterpolation(record, lane);
        return;
    }

    const int previous = static_cast<int>(record.previous);
    const float currentValue = BoneKeyValue(keys, index, lane);
    float previousValue = BoneKeyValue(keys, previous, lane);
    if (previousValue == currentValue) {
        ResetBoneInterpolation(record, lane);
        return;
    }

    if (previous < static_cast<int>(model->boneCount)) {
        record.interpolation[lane] = 64;
        record.interpolation[lane + 4] = 0;
    } else {
        mdl::BoneKey& previousRecord = keys[previous];
        const int beforePrevious = static_cast<int>(previousRecord.previous);
        const float beforeValue = BoneKeyValue(keys, beforePrevious, lane);
        if ((previousValue - beforeValue) * (currentValue - previousValue) > 0.0f) {
            previousRecord.interpolation[lane + 8] = 87;
            previousRecord.interpolation[lane + 12] = 87;
            record.interpolation[lane] = 40;
            record.interpolation[lane + 4] = 40;
        } else {
            previousRecord.interpolation[lane + 8] = 64;
            previousRecord.interpolation[lane + 12] = 127;
            record.interpolation[lane] = 64;
            record.interpolation[lane + 4] = 0;
        }
    }

    const int next = static_cast<int>(record.next);
    if (next == 0) {
        record.interpolation[lane + 8] = 64;
        record.interpolation[lane + 12] = 127;
        return;
    }
    mdl::BoneKey& nextRecord = keys[next];
    const float nextValue = BoneKeyValue(keys, next, lane);
    if ((nextValue - currentValue) * (currentValue - previousValue) <= 0.0f) {
        record.interpolation[lane + 8] = 64;
        record.interpolation[lane + 12] = 127;
        nextRecord.interpolation[lane] = 64;
        nextRecord.interpolation[lane + 4] = 0;
    } else {
        record.interpolation[lane + 8] = 87;
        record.interpolation[lane + 12] = 87;
        nextRecord.interpolation[lane] = 40;
        nextRecord.interpolation[lane + 4] = 40;
    }
}

} // namespace


void BeginBoneKeyUndo(mdl::ModelRecord& model, int frame, std::size_t capacity) {
    auto pose = SnapshotPose(model);
    auto keys = MakeUndoBuffer<BoneKeyUndoEntry>(capacity);
    auto& undo = AdvanceUndo(model);
    undo.operation = mdl::UndoOperation::BoneKeys;
    undo.frame = frame;
    undo.recordCount = 0;
    ::operator delete(undo.bonePose);
    ::operator delete(undo.keySnapshots);
    undo.bonePose = pose.release();
    undo.keySnapshots = keys.release();
    std::memset(model.keyVisitMap, 0, sizeof model.keyVisitMap);
}

void AppendBoneKeyToUndo(mdl::ModelRecord* model, int index) {
    if (model == nullptr)
        return;
    unsigned char* visited = model->keyVisitMap;
    if (visited[index] != 0)
        return;

    visited[index] = 1;
    auto& undo = CurrentUndo(model);
    std::int32_t& count = undo.recordCount;
    auto* records = undo.keySnapshots;
    records[count].index = index;
    std::memcpy(&records[count].key, &model->boneKeys[index], sizeof(mdl::BoneKey));
    ++count;
}

int RegisterBonePoseAtFrame(mdl::ModelRecord* model, int boneIndex,
                            std::uint32_t frame, int mode) {
    if (model == nullptr)
        return static_cast<int>(frame);

    const HWND hwnd = static_cast<HWND>(model->hwnd);
    const bool autoInterpolation = SendMessageA(GetDlgItem(hwnd, panel::kAutoInterpolationCheckbox),
                                                BM_GETCHECK, 0, 0) == BST_CHECKED;
    mdl::BoneKey* const keys = model->boneKeys;
    mdl::BoneRecord* const bone = &model->boneTable[boneIndex];

    int current = boneIndex;
    if (keys[current].frame < frame) {
        for (;;) {
            const int next = static_cast<int>(keys[current].next);
            if (next == 0)
                break;
            current = next;
            if (keys[current].frame >= frame)
                break;
        }
    }

    auto fill = [&](int recordIndex, bool inserted) {
        mdl::BoneKey& record = keys[recordIndex];
        const bool usePhysicsPose =
            bone->hasRigidBody != 0 && (mode == 1 || (mode >= 2 && bone->physicsDisabled == 0));
        if (usePhysicsPose) {
            std::memcpy(record.rotation, bone->ikBackup + 3, sizeof(record.rotation));
            std::memcpy(record.position, bone->ikBackup, sizeof(record.position));
            std::memcpy(bone->rotQuat, bone->ikBackup + 3, 0x10);
            std::memcpy(bone->trans, bone->ikBackup, 0x0C);
        } else {
            std::memcpy(record.rotation, bone->rotQuat, sizeof(record.rotation));
            std::memcpy(record.position, bone->trans, sizeof(record.position));
        }

        if (bone->hasRigidBody != 0) {
            if (IsDlgButtonChecked(hwnd, panel::kPhysicsCheckbox) == BST_CHECKED) {
                record.physicsDisabled = 0;
                if (mode >= 2 && bone->physicsDisabled != 0)
                    NotifyBonePhysicsMode(model, boneIndex, 0);
                bone->physicsDisabled = 0;
            } else {
                record.physicsDisabled = 1;
                if (bone->physicsDisabled == 0 && mode >= 2)
                    NotifyBonePhysicsMode(model, boneIndex, 1);
                bone->physicsDisabled = 1;
            }
        }

        if (autoInterpolation) {
            for (int lane = 0; lane < 4; ++lane)
                RebuildBoneInterpolation(model, recordIndex, lane);
        } else if (inserted) {
            for (int lane = 0; lane < 4; ++lane)
                ResetBoneInterpolation(record, lane);
        }
        record.allocated = 1;
    };

    mdl::BoneKey& currentRecord = keys[current];
    if (currentRecord.frame == frame) {
        AppendBoneKeyToUndo(model, current);
        fill(current, false);
    } else {
        // Pose registration starts at the track heads and leaves the paste cursor alone.
        int freeIndex = static_cast<int>(model->boneCount);
        if (keys[freeIndex].frame != 0) {
            for (;;) {
                ++freeIndex;
                if (freeIndex >= static_cast<int>(mdl::kBoneKeyCapacity)) {
                    ShowFrameRegistrationLimit(*model, mdl::kBoneKeyCapacity);
                    return 0;
                }
                if (keys[freeIndex].frame == 0)
                    break;
            }
        }

        mdl::BoneKey& fresh = keys[freeIndex];
        if (currentRecord.frame < frame) {
            AppendBoneKeyToUndo(model, current);
            AppendBoneKeyToUndo(model, freeIndex);
            currentRecord.next = static_cast<std::uint32_t>(freeIndex);
            fresh.previous = static_cast<std::uint32_t>(current);
        } else {
            const int previous = static_cast<int>(currentRecord.previous);
            mdl::BoneKey& previousRecord = keys[previous];
            AppendBoneKeyToUndo(model, previous);
            AppendBoneKeyToUndo(model, current);
            AppendBoneKeyToUndo(model, freeIndex);
            previousRecord.next = static_cast<std::uint32_t>(freeIndex);
            fresh.previous = static_cast<std::uint32_t>(previous);
            currentRecord.previous = static_cast<std::uint32_t>(freeIndex);
            fresh.next = static_cast<std::uint32_t>(current);
        }
        fresh.frame = frame;
        fill(freeIndex, true);
    }

    if (frame > model->maxFrame)
        model->maxFrame = frame;
    return static_cast<int>(frame);
}

mdl::BonePoseSnapshot* BeginBonePoseUndo(mdl::ModelRecord& model, int count) {
    auto pose = MakeUndoBuffer<mdl::BonePoseSnapshot>(count);
    auto& undo = AdvanceUndo(model);
    undo.operation = mdl::UndoOperation::BonePose;
    undo.recordCount = count;
    ::operator delete(undo.bonePose);
    undo.bonePose = pose.release();
    return undo.bonePose;
}

void BeginBoneKeyInsertionUndo(mdl::ModelRecord& model, int frame, std::size_t count) {
    if (count > std::numeric_limits<std::size_t>::max() / mdl::kUndoKeysPerInsertion)
        throw std::bad_array_new_length();
    BeginBoneKeyUndo(model, frame, count * mdl::kUndoKeysPerInsertion);
}

void RegisterSelectedBoneKeys(mdl::ModelRecord* model, int frame, int mode) {
    if (model == nullptr)
        return;

    const std::int32_t boneCount = model->boneCount;
    unsigned char* const selected = model->boneSelection;
    unsigned char* const editFlags = model->bonePhysicsState;
    std::int32_t selectedCount = 0;
    for (std::int32_t i = 0; i < boneCount; ++i) {
        if (selected[i] != 0)
            ++selectedCount;
    }

    const HWND hwnd = static_cast<HWND>(model->hwnd);
    editor::EnableUndo(hwnd);
    BeginBoneKeyInsertionUndo(*model, frame, selectedCount);

    mdl::ClearModelKeySelection(*model);

    for (std::int32_t i = 0; i < boneCount; ++i) {
        if (selected[i] == 0)
            continue;
        RegisterBonePoseAtFrame(model, i, static_cast<std::uint32_t>(frame), mode);
        editFlags[i] = 0;
    }
}

void SnapshotPoseBeforeFrameChange(mdl::ModelRecord* model, int frame) {
    if (model == nullptr)
        return;
    const std::int32_t count = model->boneCount;
    unsigned char* editFlags = model->bonePhysicsState;
    std::int32_t first = 0;
    while (first < count && editFlags[first] == 0)
        ++first;
    if (first >= count)
        return;

    auto pose = SnapshotPose(*model);
    auto& undo = AdvanceUndo(*model);
    undo.operation = mdl::UndoOperation::BonePoseWithFrame;
    undo.recordCount = count;
    undo.frame = frame;
    ::operator delete(undo.bonePose);
    undo.bonePose = pose.release();
}

void SnapshotBoneKeys(mdl::ModelRecord& model, int frame, const mdl::KeySlots& slots, HWND window) {
    if (slots.empty())
        return;
    editor::EnableUndo(window);
    BeginBoneKeyUndo(model, frame, slots.size());
    for (const auto slot : slots)
        AppendBoneKeyToUndo(&model, static_cast<int>(slot));
}

void SnapshotSelectedKeysForUndo(mdl::ModelRecord* model, int frame) {
    if (!model)
        return;
    auto start = std::numeric_limits<std::uint32_t>::max();
    const auto slots =
        mdl::SelectedSlots(model->boneKeys, mdl::kBoneKeyCapacity, &mdl::BoneKey::allocated, start);
    SnapshotBoneKeys(*model, frame, slots, static_cast<HWND>(model->hwnd));
}

// Chain the preceding deletion to the insertion so the range edit undoes in one step.
void BeginRangeScaleBoneUndo(mdl::ModelRecord* model, int frame, int transformedKeyCount) {
    if (model == nullptr || transformedKeyCount <= 0)
        return;

    const HWND hwnd = static_cast<HWND>(model->hwnd);
    editor::EnableUndo(hwnd);
    auto& deletion = CurrentUndo(model);
    BeginBoneKeyInsertionUndo(*model, frame, transformedKeyCount);
    deletion.operation = mdl::UndoOperation::ChainedBoneKeys;
}

// Track heads keep their links when reset. Other slots return to the free pool.
void DeleteMarkedModelKeys(mdl::ModelRecord* model, int frame) {
    if (model == nullptr)
        return;
    mdl::BoneKey* const boneKeys = model->boneKeys;
    mdl::MorphKey* const morphKeys = model->morphKeys;
    mdl::DisplayKey* const displayKeys = model->displayKeys;
    const std::size_t boneCount = model->boneCount;
    const std::size_t morphCount = model->morphCount;

    int selectedBoneKeys = 0;
    for (std::size_t i = 0; i < mdl::kBoneKeyCapacity; ++i) {
        if (boneKeys[i].allocated != 0)
            ++selectedBoneKeys;
    }
    if (selectedBoneKeys != 0) {
        const HWND hwnd = static_cast<HWND>(model->hwnd);
        editor::EnableUndo(hwnd);
        BeginBoneKeyInsertionUndo(*model, frame, selectedBoneKeys);
    }

    for (std::size_t i = 0; i < mdl::kDisplayKeyCapacity; ++i) {
        mdl::DisplayKey& rec = displayKeys[i];
        if (rec.allocated == 0)
            continue;
        RemoveKey(displayKeys, i, 1);
        rec.visible = 1;
        auto* ik = mdl::IkStates(rec);
        for (std::uint32_t j = 0; j < model->ikChainCount; ++j)
            ik[j] = 1;
        auto* selectors = mdl::SelectorStates(rec);
        for (std::uint32_t j = 0; j < model->boneOrderCount; ++j) {
            selectors[j].modelIndex = -1;
            selectors[j].boneIndex = 0;
        }
        if (i != 0)
            rec.next = 0;
        rec.previous = 0;
    }

    for (std::size_t i = 0; i < mdl::kMorphKeyCapacity; ++i) {
        mdl::MorphKey& rec = morphKeys[i];
        if (rec.allocated == 0)
            continue;
        RemoveKey(morphKeys, i, morphCount);
        rec.value = 0.0f;
        if (i >= morphCount)
            rec.next = 0;
        rec.previous = 0;
    }

    const HWND hwnd = static_cast<HWND>(model->hwnd);
    const bool autoInterpolation = SendMessageA(GetDlgItem(hwnd, panel::kAutoInterpolationCheckbox),
                                                BM_GETCHECK, 0, 0) == BST_CHECKED;
    mdl::BoneRecord* const bones = model->boneTable;
    for (std::size_t i = 0; i < mdl::kBoneKeyCapacity; ++i) {
        mdl::BoneKey& rec = boneKeys[i];
        if (rec.allocated == 0)
            continue;
        const int prev = static_cast<int>(rec.previous);
        const int next = static_cast<int>(rec.next);
        AppendBoneKeyToUndo(model, static_cast<int>(i));
        AppendBoneKeyToUndo(model, prev);
        AppendBoneKeyToUndo(model, next);
        RemoveKey(boneKeys, i, boneCount);
        rec.position[0] = rec.position[1] = rec.position[2] = 0.0f;
        rec.rotation[0] = rec.rotation[1] = rec.rotation[2] = 0.0f;
        rec.rotation[3] = 1.0f;
        if (autoInterpolation) {
            const int neighbour = next != 0 ? next : prev;
            for (int lane = 0; lane < 4; ++lane)
                RebuildBoneInterpolation(model, neighbour, lane);
        }
        if (i >= boneCount)
            rec.next = 0;
        rec.previous = 0;
        if (i < boneCount && bones[i].hasRigidBody != 0)
            rec.physicsDisabled = 0;
    }
}

void UndoModelEdit(mdl::ModelRecord* model, std::int32_t& frame) {
    if (!model)
        return;

    using Op = mdl::UndoOperation;
    for (int step = 0; step < mdl::kUndoHistoryDepth; ++step) {
        const int cursor = model->UndoCursor();
        const auto& undo = UndoAt(model, cursor);
        if (undo.operation == Op::Empty) {
            EnableWindow(GetDlgItem(static_cast<HWND>(model->hwnd), panel::kUndoButton), FALSE);
            model->undoDirty = 0;
            return;
        }

        auto& redo = RedoAt(model, cursor);
        const int count = undo.recordCount;
        redo.recordCount = count;
        const bool hasKeys =
            undo.operation == Op::BoneKeys || undo.operation == Op::ChainedBoneKeys;
        redo.operation = hasKeys ? Op::BoneKeys : Op::BonePose;
        if (hasKeys) {
            ReplaceBuffer(redo.keySnapshots, count);
            std::memset(model->keyVisitMap, 0, sizeof model->keyVisitMap);
        }
        const int poseCount = hasKeys ? static_cast<int>(model->boneCount) : count;
        ReplaceBuffer(redo.bonePose, poseCount);
        if (hasKeys || undo.operation == Op::BonePoseWithFrame) {
            frame = static_cast<int>(undo.frame);
            SetFrameEdit(model, frame);
        }
        RestorePose(*model, undo.bonePose, poseCount, redo.bonePose);
        if (hasKeys) {
            for (int i = 0; i < count; ++i) {
                const auto& saved = undo.keySnapshots[i];
                auto& key = model->boneKeys[saved.index];
                auto& inverse = redo.keySnapshots[i];
                inverse.index = saved.index;
                std::memcpy(&inverse.key, &key, sizeof key);
                std::memcpy(&key, &saved.key, sizeof key);
            }
        }

        model->UndoCursor() = PreviousSlot(cursor);
        if (CurrentUndo(model).operation != Op::ChainedBoneKeys)
            break;
    }
}

void RedoModelEdit(mdl::ModelRecord* model, std::int32_t& frame) {
    if (!model)
        return;

    using Op = mdl::UndoOperation;
    for (int step = 0; step < mdl::kUndoHistoryDepth; ++step) {
        const int cursor = NextSlot(model->UndoCursor());
        model->UndoCursor() = cursor;
        const auto& redo = RedoAt(model, cursor);
        const auto& undo = UndoAt(model, cursor);
        if (redo.operation == Op::Empty) {
            EnableWindow(GetDlgItem(static_cast<HWND>(model->hwnd), panel::kRedoButton), FALSE);
            model->redoDirty = 0;
            return;
        }
        if (redo.operation == Op::BonePose) {
            RestorePose(*model, redo.bonePose, redo.recordCount);
        } else if (redo.operation == Op::BoneKeys || redo.operation == Op::ChainedBoneKeys) {
            // Redo supplies the payload. The original edit owns the slots and frame.
            for (int i = 0; i < redo.recordCount; ++i) {
                auto& key = model->boneKeys[undo.keySnapshots[i].index];
                std::memcpy(&key, &redo.keySnapshots[i].key, sizeof key);
            }
            frame = static_cast<int>(undo.frame);
            SetFrameEdit(model, frame);
        }
        if (undo.operation != Op::ChainedBoneKeys)
            break;
    }
}

void ResetDisplayKeyCursor(mdl::ModelRecord* model) {
    if (model == nullptr)
        return;
    mdl::DisplayKey* const displayKeys = model->displayKeys;
    std::int32_t& freeIndex = model->searchCursor;
    freeIndex = 1;
    if (displayKeys == nullptr)
        return;
    while (freeIndex < static_cast<int>(mdl::kDisplayKeyCapacity) &&
           displayKeys[freeIndex].frame != 0) {
        ++freeIndex;
    }
}

void SyncModelEditControls(mdl::ModelRecord* model) {
    if (model == nullptr)
        return;
    const HWND hwnd = static_cast<HWND>(model->hwnd);
    SendMessageA(GetDlgItem(hwnd, panel::kModelVisibleCheckbox), BM_SETCHECK,
                 model->loadComplete != 0 ? BST_CHECKED : BST_UNCHECKED, 0);

    mdl::IkChain* chains = model->ikChains;
    if (chains != nullptr) {
        const LRESULT sel =
            SendMessageA(GetDlgItem(hwnd, panel::kIkChainCombo), CB_GETCURSEL, 0, 0);
        const bool enabled = chains[sel].enabled != 0;
        CheckRadioButton(hwnd, panel::kIkOnRadio, panel::kIkOffRadio,
                         enabled ? panel::kIkOnRadio : panel::kIkOffRadio);
    }

    mdl::MorphRecord* morphs = model->morphs;
    if (morphs == nullptr)
        return;
    static constexpr int kSliderIds[4] = {panel::kMorphSlider0, panel::kMorphSlider1,
                                          panel::kMorphSlider2, panel::kMorphSlider3};
    static constexpr int kEditIds[4] = {panel::kMorphEdit0, panel::kMorphEdit1, panel::kMorphEdit2,
                                        panel::kMorphEdit3};
    char text[0x100];
    for (int lane = 0; lane < 4; ++lane) {
        const std::int32_t index = model->selectedMorphs[lane];
        if (index < 0)
            continue;
        const float value = morphs[static_cast<std::size_t>(index)].value;
        SendMessageA(GetDlgItem(hwnd, kSliderIds[lane]), TBM_SETPOS, TRUE,
                     SliderPositionInHundredths(value));
        sprintf_s(text, sizeof(text), "%5.4f", static_cast<double>(value));
        SetWindowTextA(GetDlgItem(hwnd, kEditIds[lane]), text);
    }
}

void RebuildBoneKeyInterpolation(mdl::ModelRecord* model, int index, int lane) {
    RebuildBoneInterpolation(model, index, lane);
}

void mdl::SelectPhysicsOnBoneKeys(ModelRecord& model) {
    ClearModelKeySelection(model);

    for (std::uint32_t bone = 0; bone < model.boneCount; ++bone) {
        if (model.boneTable[bone].hasRigidBody == 0)
            continue;
        BoneKey* key = &model.boneKeys[bone];
        for (;;) {
            if (key->physicsDisabled == 0)
                key->allocated = 1;
            // The original treats the link as signed when testing the sentinel.
            if (static_cast<std::int32_t>(key->next) <= 0)
                break;
            key = &model.boneKeys[key->next];
        }
    }
}

} // namespace mikudancestudio
