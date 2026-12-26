#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <cstdint>
#include <cstdio>
#include "mikudancestudio/menu_commands.h"

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "model_slot.hpp"
#include "mikudancestudio/panel_controls.hpp"

namespace mikudancestudio {
namespace {

#include "model_labels.inc"

}

void LoadModelFile(MMDApp* app, const wchar_t* path) {
    HWND hwnd = static_cast<HWND>(app->Hwnd());
    int slot = 0;
    while (app->ModelSlot(slot) != nullptr) {
        ++slot;
        if (slot >= kModelSlotCount) {
            app->state.enterKeyState = 1;
            char text[256];
            if (app->EnglishUI() == 0) {
                sprintf_s(text, 0x100, kMsgModelLimitJp, kModelSlotCount);
                MessageBoxA(hwnd, text, kTitleAddModelJp, 0);
            } else {
                sprintf_s(text, 0x100, "you cannot add models over %d!", kModelSlotCount);
                MessageBoxA(hwnd, text, "add model", 0);
            }
            return;
        }
    }

    auto& model = app->ModelSlot(slot);
    PendingModel pending(model);
    if (!pending.Load(*app, path, true))
        return;
    pending.Commit();
    app->SceneModified() = 1;
    const char* name = app->EnglishUI() == 0 ? model->name : model->nameEn;
    model->comboSelIndex = static_cast<std::uint8_t>(SendMessageA(
        GetDlgItem(hwnd, panel::kMainComboModel), CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name)));
    SendMessageA(GetDlgItem(hwnd, panel::kMainComboGround), CB_ADDSTRING, 0,
                 reinterpret_cast<LPARAM>(name));
    SendMessageA(GetDlgItem(hwnd, panel::kMainComboNormal), CB_ADDSTRING, 0,
                 reinterpret_cast<LPARAM>(name));
    model->comboSelIndex2 = model->comboSelIndex;
    SendMessageA(GetDlgItem(hwnd, panel::kMainComboModel), CB_SETCURSEL, model->comboSelIndex, 0);
    app->state.mainModelComboSelection = model->comboSelIndex;
    app->SetSelectedModelSlot(static_cast<std::uint8_t>(slot));
    model->displayState = app->state.characterTransparentMode;

    if (app->CameraMode() != 0) {
        RebuildModelModePanel(app);
        app->CameraMode() = 0;
        RebuildTimelineTrackPanel(app);
        PostModelReload2(app);
        HandleWindowSize(app);
        InvalidateRect(hwnd, nullptr, FALSE);
    } else {
        RebuildTimelineTrackPanel(app);
    }

    SendMessageA(GetDlgItem(hwnd, panel::kBoxSelectRadio), BM_SETCHECK, 0, 0);
    SendMessageA(GetDlgItem(hwnd, panel::kBoneMoveRadio), BM_SETCHECK, 0, 0);
    SendMessageA(GetDlgItem(hwnd, panel::kBoneRotateRadio), BM_SETCHECK, 0, 0);
    SendMessageA(GetDlgItem(hwnd, panel::kBoneSelectRadio), BM_SETCHECK, 1, 0);
    SendMessageA(GetDlgItem(hwnd, panel::kShadowCheckbox), BM_SETCHECK, 1, 0);
    app->EditMode() = ViewportEditMode::Bone;

    HMENU menu = GetMenu(hwnd);
    constexpr UINT modelCommands[] = {MDS_CMD_EDGE_THICKNESS,
                                      MDS_CMD_SELECT_ALL_BONE_FRAMES,
                                      MDS_CMD_SELECT_ALL_MORPH_FRAMES,
                                      MDS_CMD_SELECT_ALL_DISPLAY_FRAMES,
                                      MDS_CMD_LOAD_POSE,
                                      MDS_CMD_SAVE_POSE,
                                      MDS_CMD_CENTER_POSITION_BIAS,
                                      MDS_CMD_DELETE_UNUSED_FRAMES,
                                      MDS_CMD_MULTIPLY_BONE_FRAMES,
                                      MDS_CMD_MULTIPLY_MORPH_FRAMES,
                                      MDS_CMD_MODEL_DRAW_ORDER,
                                      MDS_CMD_MODEL_CALCULATION_ORDER};
    for (UINT item : modelCommands)
        EnableMenuItem(menu, item, MF_ENABLED);
    for (UINT item = MDS_CMD_LOAD_LIP_SYNC; item <= MDS_CMD_DELETE_EYEBROW_FRAMES; ++item)
        EnableMenuItem(menu, item, MF_ENABLED);
    for (UINT item = MDS_CMD_SELECT_PHYSICS_BONES; item <= MDS_CMD_TOGGLE_FRAME_PHYSICS; ++item)
        EnableMenuItem(menu, item, MF_ENABLED);
    for (UINT item = MDS_CMD_SELECT_ALL_CAMERA_FRAMES; item <= MDS_CMD_MULTIPLY_CAMERA_FRAMES;
         ++item)
        EnableMenuItem(menu, item, MF_GRAYED);
    EnableWindow(GetDlgItem(hwnd, panel::kExpandShrinkButton), 1);

    MENUITEMINFOA mii{};
    mii.cbSize = sizeof(mii);
    mii.fMask = MIIM_STATE;
    mdl::ModelRecord* curModel = app->SelectedModel();
    mii.fState = curModel->physicsMode == 2 ? (MFS_GRAYED | MFS_DISABLED) : 0;
    SetMenuItemInfoA(GetSubMenu(GetMenu(hwnd), 7), 2, TRUE, &mii);
    DrawMenuBar(hwnd);

    EnableWindow(GetDlgItem(hwnd, panel::kPasteButton), 0);
    const auto& clipboard = app->ClipboardCounts();
    if (clipboard.morphs || clipboard.displays || clipboard.bones)
        EnableWindow(GetDlgItem(hwnd, panel::kPasteButton), TRUE);
    EnableWindow(GetDlgItem(hwnd, panel::kReversePasteButton), clipboard.bones != 0);
    InvalidateSelectionReadouts(app);
}

} // namespace mikudancestudio
