// Bone-edit undo snapshot (original VA 0x0042D6E0).
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <cstring>

#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/panel_controls.hpp"

namespace mikudancestudio {

void PushBoneEditUndo(MMDApp* app) { // VA 0x0042D6E0
    if (app == nullptr)
        return;
    const unsigned modelSlot = app->state.slotIdx;
    auto* model = app->ModelSlot(modelSlot);
    if (model == nullptr)
        return;

    const int boneCount = model->boneCount;
    auto* selected = model->boneSelection;
    auto* editFlags = model->bonePhysicsState;
    auto* bones = model->boneTable;
    if (boneCount <= 0 || selected == nullptr || bones == nullptr)
        return;

    int selectedCount = 0;
    for (int i = 0; i < boneCount; ++i)
        selectedCount += selected[i] != 0;
    if (selectedCount == 0)
        return;

    HWND window = app->state.hwnd;
    if (window == nullptr)
        window = static_cast<HWND>(app->Hwnd());
    EnableWindow(GetDlgItem(window, panel::kUndoButton), TRUE);
    EnableWindow(GetDlgItem(window, panel::kRedoButton), FALSE);

    auto* snapshot = BeginBonePoseUndo(*model, selectedCount);
    int output = 0;
    for (int i = 0; i < boneCount; ++i) {
        if (selected[i] == 0)
            continue;
        auto& record = snapshot[output++];
        mikudancestudio::mdl::BoneRecord* bone = &bones[i];
        record.boneIndex = i;
        std::memcpy(record.position, bone->trans, sizeof(record.position));
        std::memcpy(record.rotation, bone->rotQuat, sizeof(record.rotation));
        record.poseEdited = editFlags != nullptr ? editFlags[i] : 0;
    }
}

} // namespace mikudancestudio
