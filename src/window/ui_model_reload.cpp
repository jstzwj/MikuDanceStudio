#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikudancestudio/menu_commands.h"
#include <Windows.h>
#include <commctrl.h>
#include <d3d9.h>

#include <cstdio>
#include <cstdint>

#include "../render/camera.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/model.hpp"
#include "../model/model_order.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "editor_state.hpp"
#include "frame_clipboard.hpp"
#include "menu_state.hpp"
#include "panel_input.hpp"
#include "window_commands.hpp"

namespace mikudancestudio {

void SetBoneSelectionMode(MMDApp& app, bool enabled) {
    const HWND window = app.MainWindow();
    panel::ClearOtherBoneTools(window, panel::kBoneSelectRadio);
    CheckDlgButton(window, panel::kBoneSelectRadio, enabled ? BST_CHECKED : BST_UNCHECKED);
    app.EditMode() = enabled ? ViewportEditMode::Bone : ViewportEditMode::None;
}

int editor::FindModelSlotByComboId(const MMDApp& app, int comboId) {
    return FindOrderedModel(app, ModelOrder::Draw, comboId);
}

namespace {

HWND MainControl(MMDApp* app, int id) {
    return GetDlgItem(static_cast<HWND>(app->Hwnd()), id);
}

struct PanelGroup {
    UiPanel panel;
    int firstControl;
    int collapse;
    int expand;

    void UpdateVisibility(MMDApp& app, bool active) const {
        const bool visible = active && app.PanelExpanded(panel);
        for (int id = firstControl; id <= collapse; ++id)
            ShowWindow(MainControl(&app, id), visible ? SW_SHOWNORMAL : SW_HIDE);
        ShowWindow(MainControl(&app, expand), active && !visible ? SW_SHOWNORMAL : SW_HIDE);
    }
};

constexpr PanelGroup kCameraPanels[] = {
    {UiPanel::Camera, panel::kPerspectiveCheckbox, panel::kCollapseCameraPanelButton,
     panel::kExpandCameraPanelButton},
    {UiPanel::Light, panel::kLightColorSliderR, panel::kCollapseLightPanelButton,
     panel::kExpandLightPanelButton},
    {UiPanel::Accessory, panel::kAccessoryCombo, panel::kCollapseAccessoryPanelButton,
     panel::kExpandAccessoryPanelButton},
    {UiPanel::SelfShadow, panel::kSelfShadowRangeSlider, panel::kCollapseSelfShadowPanelButton,
     panel::kExpandSelfShadowPanelButton},
};

constexpr PanelGroup kModelPanels[] = {
    {UiPanel::Bone, panel::kBoneSelectRadio, panel::kCollapseBonePanelButton,
     panel::kExpandBonePanelButton},
    {UiPanel::Morph, panel::kMorphCombo0, panel::kCollapseMorphPanelButton,
     panel::kExpandMorphPanelButton},
};

void RefreshEditCommands(MMDApp& app) {
    const HWND window = app.MainWindow();
    const HMENU menu = GetMenu(window);
    const bool camera = app.CameraMode() != 0;
    menu::EnableModelEditing(menu, !camera);
    editor::RefreshPasteAtFrameMenu(app);
    for (UINT id = MDS_CMD_SELECT_ALL_CAMERA_FRAMES; id <= MDS_CMD_MULTIPLY_CAMERA_FRAMES; ++id)
        EnableMenuItem(menu, id, camera ? MF_ENABLED : MF_GRAYED);

    EnableWindow(GetDlgItem(window, panel::kExpandShrinkButton), !camera);
    if (!camera)
        EnableWindow(GetDlgItem(window, panel::kPasteButton), FALSE);
    RefreshPasteButtons(app, window);
}

void SetPhysicsMenuState(HWND hwnd, UINT state) {
    HMENU menu = GetMenu(hwnd);
    HMENU submenu = GetSubMenu(menu, 7);
    MENUITEMINFOA info{};
    info.cbSize = sizeof(info);
    info.fMask = MIIM_STATE;
    info.fState = state;
    SetMenuItemInfoA(submenu, 2, TRUE, &info);
    DrawMenuBar(hwnd);
}

} // namespace

bool HandlePanelVisibilityCommand(MMDApp& app, std::uint16_t id) {
    const auto apply = [&](const auto& groups) {
        for (const auto& group : groups) {
            if (id == group.expand || id == group.collapse) {
                app.PanelExpanded(group.panel) = id == group.expand;
                return true;
            }
        }
        return false;
    };
    if (!apply(kCameraPanels) && !apply(kModelPanels))
        return false;
    PostModelReload2(&app);
    HandleWindowSize(&app);
    InvalidateRect(app.MainWindow(), nullptr, FALSE);
    return true;
}

void PostModelReload2(MMDApp* app) {
    const bool cameraMode = app->CameraMode() != 0;
    for (const auto& group : kCameraPanels)
        group.UpdateVisibility(*app, cameraMode);

    const bool modelSelected =
        SendMessageA(MainControl(app, panel::kMainComboModel), CB_GETCURSEL, 0, 0) != 0;
    if (!modelSelected)
        SendMessageA(MainControl(app, panel::kIkChainCombo), CB_SETCURSEL, 0, 0);
    for (int id = panel::kDeleteModelButton; id <= panel::kIkOffRadio; ++id)
        EnableWindow(MainControl(app, id), modelSelected);

    for (const auto& group : kModelPanels)
        group.UpdateVisibility(*app, !cameraMode);

    // 0x40DC3A..0x40DC6D: until the bone-copy buffer contains records,
    // paste and reverse-paste remain disabled.  A successful copy command
    // enables both controls and stores the record count at 0x9DA24.
    if (!cameraMode && app->PanelExpanded(UiPanel::Morph) != 0 &&
        app->BonePoseClipboardCount() == 0) {
        EnableWindow(MainControl(app, panel::kBonePasteButton), FALSE);
        EnableWindow(MainControl(app, panel::kBoneReversePasteButton), FALSE);
    }

    HWND viewportWindow = app->state.floatingWindow;
    if (viewportWindow == nullptr)
        viewportWindow = static_cast<HWND>(app->Hwnd());

    if (cameraMode) {
        EnableWindow(MainControl(app, panel::kUndoButton), FALSE);
        EnableWindow(MainControl(app, panel::kRedoButton), FALSE);
        if (app->EnglishUI() != 0) {
            SetWindowTextA(MainControl(app, panel::kViewBottomButton), "btm");
            SetWindowTextA(GetDlgItem(viewportWindow, panel::kModelEditToggle), "To model");
        } else {
            SetWindowTextW(MainControl(app, panel::kViewBottomButton), L"\x4e0b\x9762");
            SetWindowTextW(GetDlgItem(viewportWindow, panel::kModelEditToggle),
                           L"\x30e2\x30c7\x30eb\x7de8");
        }
        ShowWindow(GetDlgItem(viewportWindow, panel::kCameraDistanceButton), SW_SHOW);
        ShowWindow(GetDlgItem(viewportWindow, panel::kReadoutDistEdit), SW_SHOW);
        return;
    }

    auto* model = app->SelectedModel();
    // undoDirty/redoDirty (x64 model+0x3558/+0x3559, 0x7FF7CB447074/86):
    // Flags enabling the undo/redo buttons.
    EnableWindow(MainControl(app, panel::kUndoButton), model->undoDirty != 0);
    EnableWindow(MainControl(app, panel::kRedoButton), model->redoDirty != 0);
    if (app->EnglishUI() != 0) {
        SetWindowTextA(MainControl(app, panel::kViewBottomButton), "camer");
        SetWindowTextA(GetDlgItem(viewportWindow, panel::kModelEditToggle), "To camera");
    } else {
        SetWindowTextW(MainControl(app, panel::kViewBottomButton), L"\x30ab\x30e1\x30e9");
        SetWindowTextW(GetDlgItem(viewportWindow, panel::kModelEditToggle),
                       L"\x30ab\x30e1\x30e9\x7de8");
    }
    ShowWindow(GetDlgItem(viewportWindow, panel::kCameraDistanceButton), SW_HIDE);
    ShowWindow(GetDlgItem(viewportWindow, panel::kReadoutDistEdit), SW_HIDE);
}

void RebuildModelModePanel(MMDApp* app) { // 0x44D610
    app->CameraMode() = 0;
    HWND combo = MainControl(app, panel::kInterpCurveCombo);
    SendMessageA(combo, CB_DELETESTRING, 5, 0);
    SendMessageA(combo, CB_DELETESTRING, 4, 0);
    SendMessageA(combo, CB_SETCURSEL, 3, 0);

    if (app->state.coordinateSystem == ViewportCoordinates::Accessory)
        app->state.coordinateSystem = ViewportCoordinates::Local;

    if (app->state.followCameraEnabled != 0) {
        app->ViewOffsetX() = 0.0f;
        app->ViewOffsetY() = 0.0f;
        RefreshGlobalTracks(app);
    }

    app->CameraAttachmentTransformSuppressed() = 0;
    PostModelReload(app);
    SelectionReeval(app);

    if (app->state.followCameraEnabled == 0) {
        D3DLIGHT9& light = app->SceneLight();
        D3DVECTOR& direction = *reinterpret_cast<D3DVECTOR*>(app->LightDirection());
        direction.x = -0.5f; // 0x44D711
        direction.y = -1.0f; // 0x44D71D
        direction.z = 0.5f;  // 0x44D726
        // 0x44D738..0x44D765: Specular.rgb = 0.602, Direction = the
        // 0x9E174 triple, Ambient.rgb copied from Specular, and Specular.a
        // (0x9E1A0) keeps the old Position.x dword read at 0x44D750 - the
        // struct copy `Specular = Ambient` used here before gave Specular.a
        // the old Ambient.a instead.
        const float oldPositionX = light.Position.x; // 0x44D750
        light.Specular.r = 0.602f;                   // 0x44D738
        light.Specular.g = 0.602f;                   // 0x44D73B
        light.Specular.b = 0.602f;                   // 0x44D741
        light.Direction = direction;                 // 0x44D73E..762
        light.Ambient.r = light.Specular.r;          // 0x44D74D
        light.Ambient.g = light.Specular.g;          // 0x44D759
        light.Ambient.b = light.Specular.b;          // 0x44D762
        light.Specular.a = oldPositionX;             // 0x44D765

        IDirect3DDevice9* device = app->Renderer()->device;
        device->SetLight(0, &light);
    }
}

void RebuildCameraModePanel(MMDApp* app) { // 0x44D780
    // Rebuild the camera-mode transform combo exactly as the original does.
    // Item four is the model-mode "all" entry; the three camera entries are
    // appended in its place.
    app->CameraMode() = 1;
    HWND combo = MainControl(app, panel::kInterpCurveCombo);
    SendMessageA(combo, CB_DELETESTRING, 4, 0);
    if (app->EnglishUI() != 0) {
        SendMessageA(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("distance"));
        SendMessageA(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("view angle"));
        SendMessageA(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("all"));
    } else {
        SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"\x8ddd\x96e2"));
        SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"\x8996\x91ce\x89d2"));
        SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"\x3059\x3079\x3066"));
    }

    app->ViewOffsetX() = 0.0f;
    app->ViewOffsetY() = 0.0f;
    SelectionReeval(app);
    RefreshGlobalTracks(app);

    ResetCameraBasis(*app);
}

void ApplyModelComboSelection(MMDApp* app) { // 0x44D940
    HWND hwnd = static_cast<HWND>(app->Hwnd());
    const int selection = static_cast<int>(
        SendMessageA(GetDlgItem(hwnd, panel::kMainComboModel), CB_GETCURSEL, 0, 0));
    if (selection == 0) {
        if (app->CameraMode() == 0) {
            SendMessageA(GetDlgItem(hwnd, panel::kIkChainCombo), CB_RESETCONTENT, 0, 0);
            HWND frameCombo = GetDlgItem(hwnd, panel::kRegisterScopeCombo);
            SendMessageA(frameCombo, CB_RESETCONTENT, 0, 0);
            if (app->EnglishUI() != 0) {
                static constexpr const char* kNames[] = {
                    "camera",
                    "light",
                    "s shadow",
                    "gravity",
                };
                for (const char* name : kNames) {
                    SendMessageA(frameCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
                }
            } else {
                static constexpr const wchar_t* kNames[] = {
                    L"\x30ab\x30e1\x30e9",
                    L"\x7167\x660e",
                    L"\x30bb\x30eb\x30d5\x5f71",
                    L"\x91cd\x529b",
                };
                for (const wchar_t* name : kNames) {
                    SendMessageW(frameCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
                }
            }

            HWND accessoryCombo = GetDlgItem(hwnd, panel::kAccessoryCombo);
            const int count = static_cast<int>(SendMessageA(accessoryCombo, CB_GETCOUNT, 0, 0));
            for (int index = 0; index < count; ++index) {
                char name[100]{};
                SendMessageA(accessoryCombo, CB_GETLBTEXT, index, reinterpret_cast<LPARAM>(name));
                SendMessageA(frameCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
            }
            SendMessageA(frameCombo, CB_SETCURSEL, 0, 0);
            SendMessageA(GetDlgItem(hwnd, panel::kModelVisibleCheckbox), BM_SETCHECK, BST_UNCHECKED,
                         0);
            RebuildCameraModePanel(app);
            app->CameraMode() = 1;
            PostModelReload2(app);
            HandleWindowSize(app);
            app->EditMode() = ViewportEditMode::None;
            InvalidateRect(hwnd, nullptr, FALSE);
        }

        RefreshEditCommands(*app);
        SendMessageA(GetDlgItem(hwnd, panel::kShadowCheckbox), BM_SETCHECK, BST_UNCHECKED, 0);
        SendMessageA(GetDlgItem(hwnd, panel::kAddBlendCheckbox), BM_SETCHECK, BST_UNCHECKED, 0);
        HWND optionWindow = app->EdgeThicknessDialog();
        if (optionWindow != nullptr) {
            DestroyWindow(optionWindow);
            app->EdgeThicknessDialog() = nullptr;
        }
        SetPhysicsMenuState(hwnd, MFS_DISABLED);
    } else {
        if (app->state.coordinateSystem == ViewportCoordinates::Accessory)
            app->state.coordinateSystem = ViewportCoordinates::Local;

        const int selectedSlot = editor::FindModelSlotByComboId(*app, selection);
        if (selectedSlot >= 0) {
            app->SetSelectedModelSlot(static_cast<std::uint8_t>(selectedSlot));
            mdl::ModelRecord* model = app->ModelSlot(selectedSlot);
            PostLoadInit(model);
            model->skeletonCalibration.legLength = -1.0f;
            model->skeletonCalibration.heightScale = 90.0f;
            model->skeletonCalibration.heightOffset = 11.5f;
            model->skeletonCalibration.legIkXOffset = 1.0f;
        }

        if (app->CameraMode() != 0) {
            RebuildModelModePanel(app);
            app->CameraMode() = 0;
            PostModelReload2(app);
            HandleWindowSize(app);
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (app->CameraParentModel() >= 0 && app->state.followCameraEnabled != 0) {
            const int oldSelection = app->state.mainModelComboSelection;
            int oldSlot = 0;
            if (oldSelection != 0) {
                const int found = editor::FindModelSlotByComboId(*app, oldSelection);
                if (found >= 0)
                    oldSlot = found;
            }
            const int trackedSlot = app->CameraParentModel();
            if (oldSlot == trackedSlot || app->SelectedModelSlot() == trackedSlot) {
                app->ViewOffsetX() = 0.0f;
                app->CameraAttachmentTransformSuppressed() = 0;
                app->ViewOffsetY() = 0.0f;
                ReloadModels(app);
                PostModelReload(app);
            }
        }

        app->state.mainModelComboSelection = selection;
        SetBoneSelectionMode(*app, true);

        RefreshEditCommands(*app);
        mdl::ModelRecord* model = app->SelectedModel();
        HWND optionWindow = app->EdgeThicknessDialog();
        if (optionWindow != nullptr && model != nullptr) {
            char text[256]{};
            sprintf_s(text, "%3.2f", model->edgeScale);
            HWND edit = GetDlgItem(optionWindow, panel::kEdgeThicknessEdit);
            SendMessageA(edit, EM_SETSEL, 0, GetWindowTextLengthA(edit));
            SendMessageA(edit, EM_REPLACESEL, 0, reinterpret_cast<LPARAM>(text));
            SendMessageA(GetDlgItem(optionWindow, panel::kEdgeThicknessSlider), TBM_SETPOS, TRUE,
                         static_cast<LPARAM>(model->edgeScale * 100.0f));
        }
        SetPhysicsMenuState(hwnd, model != nullptr && model->physicsMode == 2 ? MFS_DISABLED
                                                                              : MFS_ENABLED);
    }

    if (app->CameraMode() != 0) {
        EnableWindow(GetDlgItem(hwnd, panel::kUndoButton), FALSE);
        EnableWindow(GetDlgItem(hwnd, panel::kRedoButton), FALSE);
    } else {
        mdl::ModelRecord* model = app->SelectedModel();
        EnableWindow(GetDlgItem(hwnd, panel::kUndoButton),
                     model != nullptr && model->undoDirty != 0);
        EnableWindow(GetDlgItem(hwnd, panel::kRedoButton),
                     model != nullptr && model->redoDirty != 0);
    }
    RebuildTimelineTrackPanel(app);
    InvalidateSelectionReadouts(app);
}

} // namespace mikudancestudio
