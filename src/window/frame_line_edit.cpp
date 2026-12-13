#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <cstdint>
#include <cstring>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/global_key_layout.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "../model/bone_edit_history.hpp"
#include "../model/key_links.hpp"
#include "edit_history.hpp"

namespace mikudancestudio {
namespace {

void ClearBoneKeyRecord(mdl::BoneKey& key) {
    key.frame = 0;
    key.allocated = 0;
    std::memset(key.position, 0, sizeof(key.position));
    key.rotation[0] = 0.0f;
    key.rotation[1] = 0.0f;
    key.rotation[2] = 0.0f;
    key.rotation[3] = 1.0f;
}

// Merging frame one into frame zero leaves the head's physics setting intact.
void CopyPayload(mdl::BoneKey& dst, const mdl::BoneKey& src) {
    std::memcpy(dst.interpolation, src.interpolation, sizeof(dst.interpolation));
    std::memcpy(dst.position, src.position, sizeof(dst.position));
    std::memcpy(dst.rotation, src.rotation, sizeof(dst.rotation));
    dst.allocated = src.allocated;
}

void CopyPayload(mdl::CameraKey& dst, const mdl::CameraKey& src) {
    dst.distance = src.distance;
    std::memcpy(dst.eye, src.eye, sizeof(dst.eye));
    std::memcpy(dst.target, src.target, sizeof(dst.target));
    for (int c = 0; c < 4; ++c)
        std::memcpy(dst.interpolation[c], src.interpolation[c], 4);
    dst.perspective = src.perspective;
    dst.fov = src.fov;
}

void CopyPayload(mdl::MorphKey& dst, const mdl::MorphKey& src) {
    dst.allocated = src.allocated;
    dst.value = src.value;
}

void CopyPayload(mdl::LightKey& dst, const mdl::LightKey& src) {
    std::memcpy(dst.direction, src.direction, sizeof dst.direction);
    std::memcpy(dst.color, src.color, sizeof dst.color);
}

template <class Key> void MergeIntoHead(Key* keys, const Key& key) {
    auto& head = keys[key.previous];
    head.next = key.next;
    CopyPayload(head, key);
    if (key.next)
        keys[key.next].previous = key.previous;
}

// Only the first two axes and the four control bytes of each curve are cleared.
void ClearDeletedKey(mdl::CameraKey& key) {
    key.next = 0;
    key.previous = 0;
    key.frame = 0;
    key.perspective = 0;
    key.distance = 0.0f;
    key.fov = 0;
    key.eye[0] = key.eye[1] = 0.0f;
    key.target[0] = key.target[1] = 0.0f;
    for (auto& row : key.interpolation)
        std::memset(row, 0, 4);
    key.selected = 0;
}

void ClearDeletedKey(mdl::MorphKey& key) {
    key.frame = key.next = key.previous = 0;
    key.allocated = 0;
    key.value = 0.0f;
}

void ClearDeletedKey(mdl::LightKey& key) {
    key.frame = key.next = key.previous = 0;
    key.selected = 0;
}

template <class Key>
void DeleteFrame(Key* keys, std::size_t first, std::size_t capacity, std::uint32_t frame) {
    for (std::size_t i = first; i < capacity; ++i) {
        auto& key = keys[i];
        if (!key.frame || key.frame < frame)
            continue;
        if (key.frame == frame) {
            mdl::UnlinkKey(keys, key);
            ClearDeletedKey(key);
        } else if (--key.frame == 0) {
            MergeIntoHead(keys, key);
        }
    }
}

template <class Key, class Frame>
void InsertFrame(Key* keys, std::size_t first, std::size_t capacity, std::uint32_t frame,
                 Frame& last, mdl::ModelRecord* history = nullptr) {
    for (std::size_t i = first; i < capacity; ++i) {
        auto& key = keys[i];
        if (!key.frame || key.frame < frame)
            continue;
        if (history)
            AppendBoneKeyToUndo(history, static_cast<int>(i));
        ++key.frame;
        if (static_cast<std::int32_t>(last) < static_cast<std::int32_t>(key.frame))
            last = static_cast<Frame>(key.frame);
    }
}

enum class FrameEdit {
    Insert,
    Delete
};

bool BeginBoneFrameEdit(MMDApp& app, mdl::ModelRecord& model, std::uint32_t frame, FrameEdit edit) {
    std::size_t count = 0;
    for (std::size_t i = model.boneCount; i < mdl::kBoneKeyCapacity; ++i) {
        const auto position = model.boneKeys[i].frame;
        if (position && position >= frame) {
            // Removing a key changes both links. A shifted key only changes its own frame.
            count += (edit == FrameEdit::Delete && position == frame) ? 3 : 1;
        }
    }
    if (!count)
        return false;

    editor::EnableUndo(app.state.hwnd);
    BeginBoneKeyUndo(model, static_cast<int>(frame), count);
    return true;
}

void DeleteBoneFrame(mdl::ModelRecord& model, std::uint32_t frame, bool autoInterpolation) {
    auto* keys = model.boneKeys;
    for (std::size_t i = model.boneCount; i < mdl::kBoneKeyCapacity; ++i) {
        auto& key = keys[i];
        if (!key.frame || key.frame < frame)
            continue;

        if (key.frame == frame) {
            AppendBoneKeyToUndo(&model, key.previous);
            AppendBoneKeyToUndo(&model, static_cast<int>(i));
            AppendBoneKeyToUndo(&model, key.next);
            mdl::UnlinkKey(keys, key);
        } else {
            AppendBoneKeyToUndo(&model, static_cast<int>(i));
            if (--key.frame != 0)
                continue;
            MergeIntoHead(keys, key);
        }

        ClearBoneKeyRecord(key);
        if (autoInterpolation) {
            const auto neighbour = key.next ? key.next : key.previous;
            for (int lane = 0; lane < 4; ++lane)
                RebuildBoneKeyInterpolation(&model, neighbour, lane);
        }
        key.next = key.previous = 0;
    }
}

void EditFrameLine(MMDApp& app, FrameGroup group, FrameEdit edit) {
    const auto frame = static_cast<std::uint32_t>(app.CurrentFrame());
    if (app.CameraMode()) {
        if (group == FrameGroup::Bone) {
            if (edit == FrameEdit::Insert)
                InsertFrame(app.CameraKeys(), 0, mdl::kTimelineKeyCapacity, frame,
                            app.LastRegisteredFrame());
            else
                DeleteFrame(app.CameraKeys(), 0, mdl::kTimelineKeyCapacity, frame);
            ReloadModels(&app);
        } else {
            if (edit == FrameEdit::Insert)
                InsertFrame(app.LightKeys(), 0, mdl::kTimelineKeyCapacity, frame,
                            app.LastRegisteredFrame());
            else
                DeleteFrame(app.LightKeys(), 0, mdl::kTimelineKeyCapacity, frame);
            RefreshLightPanel(&app);
        }
        PanelPaint(&app);
    } else {
        auto* model = app.SelectedModel();
        if (!model)
            return;
        if (group == FrameGroup::Bone) {
            if (!BeginBoneFrameEdit(app, *model, frame, edit))
                return;
            if (edit == FrameEdit::Insert) {
                InsertFrame(model->boneKeys, model->boneCount, mdl::kBoneKeyCapacity, frame,
                            model->maxFrame, model);
            } else {
                const bool automatic =
                    IsDlgButtonChecked(app.state.hwnd, panel::kAutoInterpolationCheckbox) ==
                    BST_CHECKED;
                DeleteBoneFrame(*model, frame, automatic);
            }
        } else if (edit == FrameEdit::Insert) {
            InsertFrame(model->morphKeys, model->morphCount, mdl::kMorphKeyCapacity, frame,
                        model->maxFrame);
        } else {
            DeleteFrame(model->morphKeys, model->morphCount, mdl::kMorphKeyCapacity, frame);
        }
        SeekModelFrame(*model, static_cast<int>(frame), app.PlaybackPhysicsMode());
        PanelPaint(&app);
        SelectionReeval(&app);
    }
    app.SceneModified() = 1;
}

template <class Key> void SelectAll(Key* keys, std::size_t capacity, std::size_t roots) {
    for (std::size_t i = 0; i < capacity; ++i)
        keys[i].allocated = i < roots || keys[i].frame != 0;
}

} // namespace

void InsertBoneCameraFrameLine(MMDApp* app) {
    EditFrameLine(*app, FrameGroup::Bone, FrameEdit::Insert);
}

void DeleteBoneCameraFrameLine(MMDApp* app) {
    EditFrameLine(*app, FrameGroup::Bone, FrameEdit::Delete);
}

void InsertFacialLightFrameLine(MMDApp* app) {
    EditFrameLine(*app, FrameGroup::Morph, FrameEdit::Insert);
}

void DeleteFacialLightFrameLine(MMDApp* app) {
    EditFrameLine(*app, FrameGroup::Morph, FrameEdit::Delete);
}

void SelectFrameGroup(MMDApp* app, FrameGroup group) {
    auto* model = app->SelectedModel();
    if (!model)
        return;
    if (group == FrameGroup::Bone)
        SelectAll(model->boneKeys, mdl::kBoneKeyCapacity, model->boneCount);
    else if (group == FrameGroup::Display)
        SelectAll(model->displayKeys, mdl::kDisplayKeyCapacity, 1);
    else
        SelectAll(model->morphKeys, mdl::kMorphKeyCapacity, model->morphCount);

    PanelPaint(app);
    SelectionReeval(app);
}

} // namespace mikudancestudio
