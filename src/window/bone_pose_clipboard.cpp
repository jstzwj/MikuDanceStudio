// Bone-pose clipboard: copy, exact-name paste and mirrored paste (controls 496..498).
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <algorithm>
#include <cstring>
#include <memory>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "../model/bone_name_lookup.hpp"

namespace mikudancestudio {

void CopySelectedBonePose(MMDApp* app, HWND hwnd) {
    const auto& model = *app->SelectedModel();
    int count = 0;
    for (std::uint32_t i = 0; i < model.boneCount; ++i)
        count += model.boneSelection[i] != 0;
    if (count == 0)
        return;

    auto records = std::make_unique<mdl::BonePoseClipboardRecord[]>(count);
    EnableWindow(GetDlgItem(hwnd, panel::kBonePasteButton), TRUE);
    EnableWindow(GetDlgItem(hwnd, panel::kBoneReversePasteButton), TRUE);
    delete[] app->BonePoseClipboard();
    app->BonePoseClipboard() = records.release();
    auto& copied = app->BonePoseClipboardCount();
    copied = 0;
    for (std::uint32_t i = 0; i < model.boneCount; ++i) {
        if (!model.boneSelection[i])
            continue;
        const auto& bone = model.boneTable[i];
        auto& pose = app->BonePoseClipboard()[copied];
        strcpy_s(pose.name, bone.name);
        std::memcpy(pose.position, bone.trans, sizeof pose.position);
        std::memcpy(pose.rotation, bone.rotQuat, sizeof pose.rotation);
        ++copied;
    }
}

namespace {

void PasteBonePose(MMDApp* app, HWND hwnd, bool mirror) {
    const int count = app->BonePoseClipboardCount();
    if (count == 0)
        return;

    auto& model = *app->SelectedModel();
    std::fill_n(model.boneSelection, model.boneCount, 0);
    EnableWindow(GetDlgItem(hwnd, panel::kUndoButton), TRUE);
    EnableWindow(GetDlgItem(hwnd, panel::kRedoButton), FALSE);
    auto* snapshots = BeginBonePoseUndo(model, count);
    for (int i = 0; i < count; ++i) {
        const auto& pose = app->BonePoseClipboard()[i];
        // Pose paste requires the source bone even when its opposite exists.
        int target = mdl::FindNamedBone(model, pose.name);
        if (target < 0)
            continue;
        if (mirror) {
            const int opposite = mdl::FindOppositeBone(model, model.boneTable[target].name);
            if (opposite >= 0)
                target = opposite;
        }

        auto& bone = model.boneTable[target];
        auto& previous = snapshots[i];
        previous.boneIndex = target;
        previous.poseEdited = model.bonePhysicsState[target];
        std::memcpy(previous.position, bone.trans, sizeof previous.position);
        std::memcpy(previous.rotation, bone.rotQuat, sizeof previous.rotation);

        std::memcpy(bone.trans, pose.position, sizeof bone.trans);
        std::memcpy(bone.rotQuat, pose.rotation, sizeof bone.rotQuat);
        if (mirror) {
            bone.trans[0] = -bone.trans[0];
            bone.rotQuat[1] = -bone.rotQuat[1];
            bone.rotQuat[2] = -bone.rotQuat[2];
        }
        model.boneSelection[target] = 1;
        model.bonePhysicsState[target] = 1;
        model.selectedBone = target;
        RebuildTimelineTrackPanel(app);
        InvalidateSelectionReadouts(app);
    }
    SetFocus(hwnd);
    app->PhysicsResetPending() = 1;
}

} // namespace

void PasteCopiedBonePose(MMDApp* app, HWND hwnd) {
    PasteBonePose(app, hwnd, false);
}

void PasteMirroredBonePose(MMDApp* app, HWND hwnd) {
    PasteBonePose(app, hwnd, true);
}

} // namespace mikudancestudio
