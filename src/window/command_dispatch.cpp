#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "window_commands.hpp"

#include <algorithm>
#include <cstring>
#include <string>

#include "mikudancestudio/accessory_layout.hpp"
#include "mikudancestudio/menu_commands.h"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "editor_state.hpp"
#include "panel_input.hpp"

namespace mikudancestudio {
namespace {

bool DispatchCommand(MMDApp& app, std::uint16_t id) {
    const HWND window = app.MainWindow();
    if (id >= MDS_CMD_EXIT && id <= MDS_CMD_PASTE_AT_DIFFERENT_FRAME) {
        CmdFileMenu(&app, window, id);
        return true;
    }
    if (id >= MDS_CMD_MULTIPLY_BONE_FRAMES && id <= MDS_CMD_RESET_BONE_CAMERA_ROTATION) {
        CmdViewMenu(&app, window, id);
        return true;
    }
    if (id >= panel::kUndoButton && id <= panel::kMainComboNormal)
        return HandleFrameEditControl(&app, window, id);
    if (id >= panel::kCollapseCameraPanelButton && id <= panel::kExpandSelfShadowPanelButton &&
        HandlePanelVisibilityCommand(app, id))
        return true;
    if (id >= panel::kBoneRegisterCombo && id <= panel::kPhysicsCheckbox)
        return HandlePanelControl(&app, window, id);
    if (id >= panel::kModelEditToggle && id <= panel::kCoordAxisCheckbox)
        return HandleViewportCommand(app, window, id);
    if (id >= panel::kRegisterFrameButton && id <= panel::kExpandSelfShadowPanelButton)
        return HandleFrameRegisterControl(&app, window, id);
    return false;
}

template <class Record>
int SelectedItemByName(HWND combo, const Record* items, std::uint32_t count) {
    const auto selection = SendMessageA(combo, CB_GETCURSEL, 0, 0);
    if (!items || selection == CB_ERR)
        return -1;
    const auto length = SendMessageA(combo, CB_GETLBTEXTLEN, selection, 0);
    if (length == CB_ERR)
        return -1;
    std::string text(length + 1, '\0');
    if (SendMessageA(combo, CB_GETLBTEXT, selection, reinterpret_cast<LPARAM>(text.data())) ==
        CB_ERR)
        return -1;
    for (std::uint32_t i = 0; i < count; ++i) {
        if (std::strcmp(items[i].nameEn, text.c_str()) == 0 ||
            std::strcmp(items[i].name, text.c_str()) == 0)
            return static_cast<int>(i);
    }
    return -1;
}

void PopulateBoneCombo(const MMDApp& app, HWND combo, int slot) {
    const auto& model = *app.ModelSlot(slot);
    for (std::uint32_t i = 0; i < model.boneCount; ++i) {
        const auto& bone = model.boneTable[i];
        if (bone.type == mdl::BoneType::FixedAxis || bone.type < mdl::BoneType::InertTip) {
            const auto* name = app.state.englishUI ? bone.nameEn : bone.name;
            SendMessageA(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
        }
    }
    SendMessageA(combo, CB_SETCURSEL, 0, 0);
}

int SelectedParentBone(const MMDApp& app, HWND combo, int slot) {
    if (slot < 0 || slot >= kModelSlotCount)
        return -1;
    const auto* model = app.ModelSlot(slot);
    return model ? SelectedItemByName(combo, model->boneTable, model->boneCount) : -1;
}

void SelectCameraParent(MMDApp& app, int selection) {
    const HWND bones = GetDlgItem(app.MainWindow(), panel::kBoneRegisterCombo);
    SendMessageA(bones, CB_RESETCONTENT, 0, 0);
    if (selection > 0) {
        const int slot = editor::FindModelSlotByComboId(app, selection);
        if (slot >= 0) {
            if (app.CameraParentModel() < 0) {
                std::fill_n(app.CameraPosition(), 3, 0.0f);
                std::fill_n(app.CameraRotation(), 3, 0.0f);
            }
            app.CameraParentModel() = slot;
            PopulateBoneCombo(app, bones, slot);
            app.CameraParentBone() = 0;
        }
    } else {
        const int parent = app.CameraParentModel();
        if (parent >= 0) {
            const auto& bone = app.ModelSlot(parent)->boneTable[app.CameraParentBone()];
            const double x = bone.position[0], y = bone.position[1], z = bone.position[2];
            for (int i = 0; i < 3; ++i) {
                app.CameraPosition()[i] =
                    static_cast<float>(y * bone.matInit[4 + i] + x * bone.matInit[i] +
                                       z * bone.matInit[8 + i] + bone.matInit[12 + i]);
            }
            app.CameraDistance() = -20.0f;
            std::fill_n(app.CameraRotation(), 3, 0.0f);
        }
        SendMessageA(bones, CB_RESETCONTENT, 0, 0);
        app.CameraParentModel() = -1;
    }
    SelectTimelineTrack(GlobalTimelineTrack::Camera);
    PostViewRefresh(&app);
}

void SelectAccessoryParent(MMDApp& app, mdl::AccessoryRecord& accessory, int selection) {
    const HWND bones = GetDlgItem(app.MainWindow(), panel::kAttachBoneCombo);
    SendMessageA(bones, CB_RESETCONTENT, 0, 0);
    if (selection <= 0) {
        accessory.parentModel = -1;
        return;
    }
    const int slot = editor::FindModelSlotByComboId(app, selection);
    if (slot >= 0) {
        accessory.parentModel = slot;
        PopulateBoneCombo(app, bones, slot);
        accessory.parentBone = 0;
        SelectAccessoryTimelineTrack(app.SelectedAccessorySlot());
    }
}

void SelectAccessory(MMDApp& app, int selection) {
    for (int slot = 0; slot < mdl::kAccessorySlotCount; ++slot) {
        auto* accessory = app.AccessorySlot(slot);
        if (!accessory || accessory->order != selection)
            continue;

        app.ClearGlobalTimelineTrackSelection();
        for (int i = 0; i < mdl::kAccessorySlotCount; ++i)
            if (auto* other = app.AccessorySlot(i))
                other->rowSelected = 0;
        app.SelectedAccessorySlot() = static_cast<std::uint8_t>(slot);
        accessory->rowSelected = 1;
        SyncAccessoryEditPanel(&app);
        break;
    }
    RebuildTimelineTrackPanel(&app);
    InvalidateSelectionReadouts(&app);
}

void SelectMorph(MMDApp& app, HWND combo, const panel::MorphRow& row) {
    auto* model = app.SelectedModel();
    if (!model)
        return;
    const int index = SelectedItemByName(combo, model->morphs, model->morphCount);
    if (index < 0)
        return;
    model->selectedMorphs[row.weight.morphLane] = index;
    panel::ShowMorphWeight(app.MainWindow(), row, model->morphs[index].value);
    for (int i = 0; i < model->facialFrameCount; ++i) {
        auto& frame = model->displayFrames[i];
        frame.selected = frame.targetIndex == index;
    }
    RebuildTimelineTrackPanel(&app);
    InvalidateSelectionReadouts(&app);
}

void HandleComboSelection(MMDApp& app, HWND combo) {
    const HWND window = app.MainWindow();
    // MMD returns focus even for an unrecognized sender. Never match a
    // missing child to the null handle used by keyboard accelerators.
    const int source = combo ? GetDlgCtrlID(combo) : 0;
    const int id = combo && combo == GetDlgItem(window, source) ? source : 0;
    const auto selection = [combo] {
        return static_cast<int>(SendMessageA(combo, CB_GETCURSEL, 0, 0));
    };
    switch (id) {
    case panel::kMainComboModel:
        if (app.EnglishNameDialog())
            return;
        ApplyModelComboSelection(&app);
        break;
    case panel::kIkChainCombo: {
        const auto* model = app.SelectedModel();
        const int index = selection();
        if (model && model->ikChains && index >= 0 &&
            static_cast<unsigned>(index) < model->ikChainCount)
            CheckRadioButton(window, panel::kIkOnRadio, panel::kIkOffRadio,
                             model->ikChains[index].enabled ? panel::kIkOnRadio
                                                            : panel::kIkOffRadio);
        break;
    }
    case panel::kAccessoryCombo:
        SelectAccessory(app, selection());
        break;
    case panel::kMainComboNormal:
        SelectCameraParent(app, selection());
        break;
    case panel::kBoneRegisterCombo: {
        const int index = SelectedParentBone(app, combo, app.CameraParentModel());
        if (index >= 0) {
            app.CameraParentBone() = index;
            SelectTimelineTrack(GlobalTimelineTrack::Camera);
        }
        break;
    }
    case panel::kMainComboGround: {
        auto* accessory = app.AccessorySlot(app.SelectedAccessorySlot());
        if (!accessory)
            return;
        SelectAccessoryParent(app, *accessory, selection());
        break;
    }
    case panel::kAttachBoneCombo: {
        auto* accessory = app.AccessorySlot(app.SelectedAccessorySlot());
        if (accessory) {
            const int index = SelectedParentBone(app, combo, accessory->parentModel);
            if (index >= 0) {
                accessory->parentBone = index;
                SelectAccessoryTimelineTrack(app.SelectedAccessorySlot());
            }
        }
        break;
    }
    case panel::kInterpCurveCombo:
        SelectionReeval(&app);
        break;
    case panel::kRegisterScopeCombo:
        if (auto* model = app.SelectedModel())
            model->frameRegistrationSelection = selection();
        break;
    default:
        for (const auto& row : panel::kMorphRows) {
            if (row.combo == id) {
                SelectMorph(app, combo, row);
                break;
            }
        }
        break;
    }
    SetFocus(window);
}

} // namespace

void CommandDispatch(HWND sender, WPARAM command) {
    if (DispatchCommand(*g_Block, LOWORD(command)))
        return;
    if (HIWORD(command) == CBN_SELCHANGE)
        HandleComboSelection(*g_Block, sender);
}

} // namespace mikudancestudio
