#include "bone_selection.hpp"
#include "pump_input.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/panel_controls.hpp"

#include <algorithm>
#include <cstdlib>

namespace mikudancestudio {
namespace {
bool SelectableType(mdl::BoneType type) {
    return static_cast<std::int8_t>(type) <= static_cast<int>(mdl::BoneType::Effector) ||
           type == mdl::BoneType::FixedAxis;
}

BoneAxisRows AvailableAxes(const mdl::ModelRecord& model) {
    bool multiple = false;
    bool includesIk = false;
    if (model.boneSelection) {
        for (unsigned i = 0; i < model.boneCount; ++i) {
            if (i == static_cast<unsigned>(model.selectedBone) || !(model.boneSelection[i] & 1))
                continue;
            multiple = true;
            if (model.boneTable[i].type == mdl::BoneType::Ik) {
                includesIk = true;
                break;
            }
        }
    }

    switch (model.boneTable[model.selectedBone].type) {
    case mdl::BoneType::RotateMove:
    case mdl::BoneType::UnderIk:
    case mdl::BoneType::RotateGrant:
    case mdl::BoneType::Effector:
    case mdl::BoneType::FixedAxis:
        return multiple ? BoneAxisRows::Disabled : BoneAxisRows::Rotation;
    default:
        // An additional IK controller keeps both rows available even when
        // the selection also contains ordinary bones.
        return !multiple || includesIk ? BoneAxisRows::Both : BoneAxisRows::Disabled;
    }
}
} // namespace

bool HasActiveBone(const mdl::ModelRecord* model) {
    return model && model->boneTable && model->selectedBone >= 0 &&
           static_cast<unsigned>(model->selectedBone) < model->boneCount;
}

void UpdateBoneTools(MMDApp* app) {
    if (app->CameraMode())
        return;
    const auto* model = app->SelectedModelSlot() < kModelSlotCount ? app->SelectedModel() : nullptr;
    auto& rows = app->state.boneAxisRows;
    if (!app->PlaybackActive() && HasActiveBone(model)) {
        if (app->FrameCopyOrPhysicsDialog()) {
            rows = BoneAxisRows::Both;
            return;
        }
        rows = AvailableAxes(*model);
    } else {
        rows = BoneAxisRows::Disabled;
    }

    const HWND window = app->MainWindow();
    const HWND rotate = GetDlgItem(window, panel::kBoneRotateRadio);
    const HWND move = GetDlgItem(window, panel::kBoneMoveRadio);
    EnableWindow(rotate, RotationEnabled(rows));
    EnableWindow(move, TranslationEnabled(rows));
    if (rows == BoneAxisRows::Rotation && app->EditMode() == ViewportEditMode::Move) {
        app->EditMode() = ViewportEditMode::Rotate;
        SendMessageA(move, BM_SETCHECK, BST_UNCHECKED, 0);
        SendMessageA(rotate, BM_SETCHECK, BST_CHECKED, 0);
        if (window)
            SetFocus(window);
    }
}

bool PickBoneAtPoint(mdl::ModelRecord& model, int x, int y, int physicsMode, bool additive) {
    if (!model.boneTable || !model.boneSelection || model.boneCount == 0)
        return false;
    int first = -1;
    bool toggled = false;
    for (std::uint32_t i = 0; i < model.boneCount; ++i) {
        const auto& bone = model.boneTable[i];
        if (!SelectableType(bone.type) || !(bone.flags & mdl::kBoneFlagVisible))
            continue;
        if (bone.hasRigidBody && (physicsMode == 1 || (physicsMode == 2 && !bone.physicsDisabled)))
            continue;
        const auto dx = std::int64_t{bone.screenX} - x;
        const auto dy = std::int64_t{bone.screenY} - y;
        if (std::abs(dx) >= 8 || std::abs(dy) >= 8 || dx * dx + dy * dy >= 64)
            continue;

        const int index = static_cast<int>(i);
        if (additive) {
            auto& selected = model.boneSelection[i];
            selected = !selected;
            if (selected)
                model.selectedBone = index;
            else if (model.selectedBone == index)
                model.selectedBone = -1;
            toggled = true;
        } else {
            // Repeated clicks cycle through overlapping markers in bone order.
            if (first < 0)
                first = index;
            if (index > model.selectedBone) {
                first = index;
                break;
            }
        }
    }
    if (first < 0)
        return toggled;
    std::fill_n(model.boneSelection, model.boneCount, 0);
    model.boneSelection[first] = 1;
    model.selectedBone = first;
    return true;
}

void SelectBonesInScreenRect(mdl::ModelRecord& model, int left, int top, int right, int bottom,
                             bool additive) {
    if (!model.boneTable || !model.boneSelection)
        return;
    for (std::uint32_t i = 0; i < model.boneCount; ++i) {
        const auto& bone = model.boneTable[i];
        // A box includes hidden and physics-driven bones of the same types.
        if (SelectableType(bone.type) && bone.screenX > left && bone.screenX < right &&
            bone.screenY > top && bone.screenY < bottom)
            model.boneSelection[i] = 1;
        else if (!additive)
            model.boneSelection[i] = 0;
    }
}

void FinishBoneBoxSelection(mdl::ModelRecord& model, bool additive) {
    if (!model.boneSelection || model.boneCount == 0)
        return;
    if (!HasActiveBone(&model) || !model.boneSelection[model.selectedBone]) {
        if (!additive)
            model.selectedBone = -1;
        if (model.boneSelection[0])
            model.selectedBone = 0;
    }
    int count = 0, last = -1;
    for (std::uint32_t i = 0; i < model.boneCount; ++i)
        if (model.boneSelection[i]) {
            ++count;
            last = static_cast<int>(i);
        }
    if (count == 1)
        model.selectedBone = last;
}

} // namespace mikudancestudio
