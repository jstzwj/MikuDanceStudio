#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikudancestudio/menu_commands.h"
#include <Windows.h>
#include <commctrl.h> // TBM_SETPOS
#include <d3d9.h>

#include <btBulletDynamicsCommon.h>

#include <cstdint>
#include <cstdio>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/scene_ownership.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "../model/global_key_track.hpp"

namespace mikudancestudio {
namespace {

void CloseDialog(HWND& dialog) {
    if (dialog)
        DestroyWindow(dialog);
    dialog = nullptr;
}

void ReplaceEditText(HWND parent, int id, const char* text) {
    const HWND edit = GetDlgItem(parent, id);
    SendMessageA(edit, EM_SETSEL, 0, GetWindowTextLengthA(edit));
    SendMessageA(edit, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(text));
}

void ResetProjectCombos(HWND hwnd, bool english) {
    const auto add = [=](int id, const char* en, const wchar_t* jp) {
        if (english)
            SendDlgItemMessageA(hwnd, id, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(en));
        else
            SendDlgItemMessageW(hwnd, id, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(jp));
    };

    SendDlgItemMessageA(hwnd, panel::kIkChainCombo, CB_RESETCONTENT, 0, 0);
    SendDlgItemMessageA(hwnd, panel::kRegisterScopeCombo, CB_RESETCONTENT, 0, 0);
    add(panel::kRegisterScopeCombo, "camera", L"カメラ");
    add(panel::kRegisterScopeCombo, "light", L"照明");
    add(panel::kRegisterScopeCombo, "s shadow", L"セルフ影");
    add(panel::kRegisterScopeCombo, "gravity", L"重力");
    SendDlgItemMessageA(hwnd, panel::kRegisterScopeCombo, CB_SETCURSEL, 0, 0);

    SendDlgItemMessageA(hwnd, panel::kMainComboModel, CB_RESETCONTENT, 0, 0);
    add(panel::kMainComboModel, "camera/light/accessory", L"ｶﾒﾗ･照明･ｱｸｾｻﾘ");
    SendDlgItemMessageA(hwnd, panel::kMainComboModel, CB_SETCURSEL, 0, 0);
    SendDlgItemMessageA(hwnd, panel::kMainComboGround, CB_RESETCONTENT, 0, 0);
    SendDlgItemMessageA(hwnd, panel::kMainComboNormal, CB_RESETCONTENT, 0, 0);
    add(panel::kMainComboGround, "ground", L"地面");
    add(panel::kMainComboNormal, "non", L"なし");

    for (int id : {panel::kAttachBoneCombo, panel::kBoneRegisterCombo, panel::kAccessoryCombo,
                   panel::kMorphCombo0, panel::kMorphCombo1, panel::kMorphCombo2,
                   panel::kMorphCombo3, panel::kInterpCurveCombo})
        SendDlgItemMessageA(hwnd, id, CB_RESETCONTENT, 0, 0);
    add(panel::kInterpCurveCombo, "x axis move", L"Ｘ移動");
    add(panel::kInterpCurveCombo, "y axis move", L"Ｙ移動");
    add(panel::kInterpCurveCombo, "z axis move", L"Ｚ移動");
    add(panel::kInterpCurveCombo, "rotation", L"回　転");
    add(panel::kInterpCurveCombo, "distance", L"距　離");
    add(panel::kInterpCurveCombo, "view angle", L"視野角");
    add(panel::kInterpCurveCombo, "all", L"すべて");
    SendDlgItemMessageA(hwnd, panel::kInterpCurveCombo, CB_SETCURSEL, 3, 0);
}

void ResetEditingControls(MMDApp* app) {
    const HWND hwnd = app->MainWindow();
    ResetProjectCombos(hwnd, app->EnglishUI() != 0);
    // Set the defaults directly. Simulated clicks would re-enter the command handlers.
    SendDlgItemMessageA(hwnd, panel::kShadowCheckbox, BM_SETCHECK, BST_UNCHECKED, 0);
    SendDlgItemMessageA(hwnd, panel::kAddBlendCheckbox, BM_SETCHECK, BST_UNCHECKED, 0);
    SendDlgItemMessageA(hwnd, panel::kAccessoryAddBlendCheckbox, BM_SETCHECK, BST_UNCHECKED, 0);
    ReplaceEditText(hwnd, panel::kCurrentFrameEdit, "0");
    static const int kDisable[] = {panel::kCurveCopyButton,
                                   panel::kUndoButton,
                                   panel::kRedoButton,
                                   panel::kBonePasteButton,
                                   panel::kBoneReversePasteButton,
                                   panel::kPasteButton,
                                   panel::kReversePasteButton};
    for (int id : kDisable)
        EnableWindow(GetDlgItem(hwnd, id), FALSE);
    ReplaceEditText(hwnd, panel::kRangeStartEdit, "");
    ReplaceEditText(hwnd, panel::kRangeStopEdit, "");
    ReplaceEditText(hwnd, panel::kPlayStartFrameEdit, "");
    ReplaceEditText(hwnd, panel::kPlayStopFrameEdit, "");
    for (int id = panel::kAccPosXEdit; id <= panel::kAccScaleEdit; ++id)
        ReplaceEditText(hwnd, id, "");
    ClearTimelineAndCurveDCs(app);

    const HMENU menu = GetMenu(hwnd);
    CheckMenuItem(menu, MDS_CMD_TOGGLE_COORDINATE_AXIS, MF_CHECKED);
    CheckMenuItem(menu, MDS_CMD_TOGGLE_GROUND_SHADOW, MF_CHECKED);
    CheckMenuItem(menu, MDS_CMD_FPS_60, MF_CHECKED);
    CheckMenuItem(menu, MDS_CMD_FPS_30, MF_UNCHECKED);
    CheckMenuItem(menu, MDS_CMD_FPS_UNLIMITED, MF_UNCHECKED);
    CheckMenuItem(menu, MDS_CMD_SCREEN_CAPTURE_OFF, MF_CHECKED);
    CheckMenuItem(menu, MDS_CMD_SCREEN_CAPTURE_MODE_1, MF_UNCHECKED);
    CheckMenuItem(menu, MDS_CMD_SCREEN_CAPTURE_MODE_2, MF_UNCHECKED);
    CheckMenuItem(menu, MDS_CMD_SCREEN_CAPTURE_MODE_3, MF_UNCHECKED);
    CheckMenuItem(menu, MDS_CMD_TOGGLE_GROUND_SHADOW_TRANSPARENCY, MF_CHECKED);
    app->EditMode() = ViewportEditMode::None;
    static const int kEditModeButtons[] = {panel::kBoneSelectRadio, panel::kBoxSelectRadio,
                                           panel::kBoneMoveRadio, panel::kBoneRotateRadio};
    for (int id : kEditModeButtons)
        SendDlgItemMessageA(hwnd, id, BM_SETCHECK, BST_UNCHECKED, 0);
    static const std::uint32_t kGray[] = {
        MDS_CMD_ACCESSORY_SETTINGS, MDS_CMD_PASTE_AT_DIFFERENT_FRAME, MDS_CMD_MODEL_DRAW_ORDER,
        MDS_CMD_MODEL_CALCULATION_ORDER};
    for (std::uint32_t id : kGray)
        EnableMenuItem(GetMenu(hwnd), id, MF_GRAYED);

    app->state.waveEnabled = 0;
    CloseSceneVideo(*app);
    app->state.fpsOverlayEnabled = 0;
    CheckMenuItem(GetMenu(hwnd), MDS_CMD_TOGGLE_INFORMATION, MF_UNCHECKED);
    SendMessageA(GetDlgItem(app->FloatingWindow() != nullptr ? app->FloatingWindow() : hwnd,
                            panel::kInfoCheckbox),
                 BM_SETCHECK, BST_UNCHECKED, 0);
    app->state.groundGridEnabled = 1;
    CheckMenuItem(GetMenu(hwnd), MDS_CMD_TOGGLE_COORDINATE_AXIS, MF_CHECKED);
    SendMessageA(GetDlgItem(app->FloatingWindow() != nullptr ? app->FloatingWindow() : hwnd,
                            panel::kCoordAxisCheckbox),
                 BM_SETCHECK, BST_CHECKED, 0);
    app->state.groundShadowEnabled = 1;
    CheckMenuItem(GetMenu(hwnd), MDS_CMD_TOGGLE_GROUND_SHADOW, MF_CHECKED);
}

void CreateDefaultTracks(MMDApp* app) {
    AllocateGlobalTimelineTracks(*app);
    AllocateAccessoryTracks(*app);
    auto* camera = app->CameraKeys();
    camera[0].distance = -45.0f;
    camera[0].eye[1] = 10.0f;
    camera[0].perspective = 0;
    camera[0].fov = 30;
    camera[0].parentBone = 0;
    for (std::size_t rec = 0; rec < mdl::kTimelineKeyCapacity; ++rec) {
        camera[rec].parentModel = -1;
        mdl::ResetCameraInterpolation(camera[rec]);
    }

    app->CameraFov() = 30.0f;
    app->ResetSceneLight();
    auto* device = app->Renderer()->device;
    device->SetLight(0, &app->SceneLight());
    device->LightEnable(0, TRUE);
    auto& lightKey = app->LightKeys()[0];
    lightKey.color[0] = 0.602f;
    lightKey.color[1] = 0.602f;
    lightKey.color[2] = 0.602f;
    lightKey.direction[0] = -0.5f;
    lightKey.direction[1] = -1.0f;
    lightKey.direction[2] = 0.5f;
    app->ShadowKeys()[0].mode = static_cast<std::uint8_t>(app->Renderer()->postProcessEnabled != 0);
    app->ShadowKeys()[0].distance = 0.01125f;
    auto& gravity = app->GravityKeys()[0];
    gravity.noiseEnabled = 0;
    gravity.noise = 10;
    gravity.acceleration = 9.8f;
    gravity.direction[1] = -1.0f;
}

void ResetViewControls(MMDApp* app) {
    const HWND hwnd = app->MainWindow();
    app->state.aviBackgroundEnabled = 0;
    app->state.pictureBackgroundEnabled = 0;
    app->state.characterTransparentMode = 0;
    CheckMenuItem(GetMenu(hwnd), MDS_CMD_TOGGLE_MODEL_TRANSPARENCY, MF_UNCHECKED);
    CheckMenuItem(GetMenu(hwnd), MDS_CMD_TOGGLE_BACKGROUND_VIDEO, MF_UNCHECKED);
    CheckMenuItem(GetMenu(hwnd), MDS_CMD_TOGGLE_BACKGROUND_IMAGE, MF_UNCHECKED);
    SetWindowTextA(hwnd, "MikuDanceStudio");
    app->EnvFileName()[0] = L'\0';
    app->PanelExpanded(UiPanel::Camera) = 1;
    app->PanelExpanded(UiPanel::Light) = 1;
    app->PanelExpanded(UiPanel::Accessory) = 1;
    app->PanelExpanded(UiPanel::Bone) = 1;
    app->PanelExpanded(UiPanel::Morph) = 1;
    app->PanelExpanded(UiPanel::SelfShadow) = 1;
    app->CameraPerspective() = 0;
    SendDlgItemMessageA(hwnd, panel::kPerspectiveCheckbox, BM_SETCHECK, BST_CHECKED, 0);
    app->CameraPosition()[0] = 0.0f;
    app->CameraPosition()[1] = 10.0f;
    app->CameraPosition()[2] = 0.0f;
    app->state.boneAxisRows = BoneAxisRows::Both;
    app->CameraReferenceMode() = CameraAttachmentReference::None;
    SendDlgItemMessageA(hwnd, panel::kCameraRefModelCheckbox, BM_SETCHECK, BST_UNCHECKED, 0);
    SendDlgItemMessageA(hwnd, panel::kCameraRefBoneCheckbox, BM_SETCHECK, BST_UNCHECKED, 0);
    app->PlaybackLoopEnabled() = 0;
    SendDlgItemMessageA(hwnd, panel::kPlaybackLoopCheckbox, BM_SETCHECK, BST_UNCHECKED, 0);
    app->state.playbackReturnsToStartFrame = 0;
    SendDlgItemMessageA(hwnd, panel::kPlaybackReturnCheckbox, BM_SETCHECK, BST_UNCHECKED, 0);
    app->state.viewportToolHovered = 0;
    app->CameraFov() = 45.0f;
    SendDlgItemMessageA(hwnd, panel::kAccessoryShadowCheckbox, BM_SETCHECK, BST_UNCHECKED, 0);
    SendDlgItemMessageA(hwnd, panel::kAccessoryVisibleCheckbox, BM_SETCHECK, BST_UNCHECKED, 0);
    app->FpsLimit() = 60.0f;

    constexpr int colorEdits[] = {panel::kLightColorEditR, panel::kLightColorEditG,
                                  panel::kLightColorEditB};
    constexpr int directionEdits[] = {panel::kLightDirEditX, panel::kLightDirEditY,
                                      panel::kLightDirEditZ};
    constexpr int colorSliders[] = {panel::kLightColorSliderR, panel::kLightColorSliderG,
                                    panel::kLightColorSliderB};
    constexpr int directionSliders[] = {panel::kLightDirSliderX, panel::kLightDirSliderY,
                                        panel::kLightDirSliderZ};
    char text[64];
    for (int i = 0; i < 3; ++i) {
        sprintf_s(text, "%3d", static_cast<int>(app->LightColor()[i] * 256.0));
        SetDlgItemTextA(hwnd, colorEdits[i], text);
    }
    for (int i = 0; i < 3; ++i) {
        sprintf_s(text, "%+3.1f", app->LightDirection()[i]);
        SetDlgItemTextA(hwnd, directionEdits[i], text);
    }
    sprintf_s(text, "%3d", static_cast<int>(app->CameraFov()));
    SetDlgItemTextA(hwnd, panel::kFovEdit, text);
    SendDlgItemMessageA(hwnd, panel::kFovSlider, TBM_SETPOS, TRUE,
                        static_cast<int>(app->CameraFov()));
    for (int i = 0; i < 3; ++i)
        SendDlgItemMessageA(hwnd, colorSliders[i], TBM_SETPOS, TRUE,
                            static_cast<int>(app->LightColor()[i] * 256.0));
    for (int i = 0; i < 3; ++i)
        SendDlgItemMessageA(hwnd, directionSliders[i], TBM_SETPOS, TRUE,
                            static_cast<int>(app->LightDirection()[i] * 100.0));
}

void ResetProjectMenu(HWND hwnd) {
    static const std::uint32_t kEnable[] = {
        MDS_CMD_SELECT_ALL_CAMERA_FRAMES,      MDS_CMD_SELECT_ALL_LIGHT_FRAMES,
        MDS_CMD_SELECT_ALL_SELF_SHADOW_FRAMES, MDS_CMD_SELECT_ALL_GRAVITY_FRAMES,
        MDS_CMD_SELECT_ALL_ACCESSORY_FRAMES,   MDS_CMD_MULTIPLY_CAMERA_FRAMES};
    for (std::uint32_t id : kEnable)
        EnableMenuItem(GetMenu(hwnd), id, MF_ENABLED);
    static const std::uint32_t kModelCommands[] = {MDS_CMD_EDGE_THICKNESS,
                                                   MDS_CMD_SELECT_ALL_BONE_FRAMES,
                                                   MDS_CMD_SELECT_ALL_MORPH_FRAMES,
                                                   MDS_CMD_SELECT_ALL_DISPLAY_FRAMES,
                                                   MDS_CMD_LOAD_POSE,
                                                   MDS_CMD_SAVE_POSE,
                                                   MDS_CMD_CENTER_POSITION_BIAS,
                                                   MDS_CMD_DELETE_UNUSED_FRAMES,
                                                   MDS_CMD_MULTIPLY_BONE_FRAMES,
                                                   MDS_CMD_MULTIPLY_MORPH_FRAMES};
    for (std::uint32_t id : kModelCommands)
        EnableMenuItem(GetMenu(hwnd), id, MF_GRAYED);
    for (std::uint32_t id = MDS_CMD_LOAD_LIP_SYNC; id <= MDS_CMD_DELETE_EYEBROW_FRAMES; ++id)
        EnableMenuItem(GetMenu(hwnd), id, MF_GRAYED);
    for (std::uint32_t id = MDS_CMD_SELECT_PHYSICS_BONES; id <= MDS_CMD_TOGGLE_FRAME_PHYSICS; ++id)
        EnableMenuItem(GetMenu(hwnd), id, MF_GRAYED);

    MENUITEMINFOA item{};
    item.cbSize = sizeof item;
    item.fMask = MIIM_STATE;
    item.fState = MFS_DISABLED | MFS_GRAYED;
    SetMenuItemInfoA(GetSubMenu(GetMenu(hwnd), 7), 2, TRUE, &item);
    DrawMenuBar(hwnd);
}

} // namespace

void ResetAppState(MMDApp* app) {
    HWND hwnd = app->MainWindow();
    app->SceneModified() = 0;

    CheckMenuItem(GetMenu(hwnd), MDS_CMD_PHYSICS_ON_OFF, MF_CHECKED);
    CheckMenuItem(GetMenu(hwnd), MDS_CMD_PHYSICS_ALWAYS, MF_UNCHECKED);
    CheckMenuItem(GetMenu(hwnd), MDS_CMD_PHYSICS_TRACE, MF_UNCHECKED);
    CheckMenuItem(GetMenu(hwnd), MDS_CMD_PHYSICS_DISABLED, MF_UNCHECKED);
    app->GravityMagnitude() = 9.8f;
    PhysicsScene* scene = app->Physics();
    app->PlaybackPhysicsMode() = 2;
    app->state.gravityNoiseTimer = 0.0f;
    app->GravityNoiseEnabled() = 0;
    app->GravityDirection()[0] = 0.0f;
    app->GravityNoise() = 10;
    app->state.rigidBodyDisplayEnabled = 0;
    app->GravityDirection()[1] = -1.0f;
    app->GravityDirection()[2] = 0.0f;
    scene->world->setGravity(btVector3(0.0f, -98.0f, 0.0f));
    app->SelectGlobalTimelineTrack(GlobalTimelineTrack::Camera);
    ResetCameraAttachment(*app);
    app->ClearPanelRowFlags();

    CloseDialog(app->GravitySettingDialog());
    CloseDialog(app->FrameCopyOrPhysicsDialog());
    CloseDialog(app->EnglishNameDialog());
    CloseDialog(app->EdgeThicknessDialog());
    app->EnhancedModelDirty() = 0;
    app->state.mainModelComboSelection = 0;
    HWND parent = app->FloatingWindow();
    if (parent == nullptr)
        parent = hwnd;
    SetWindowTextA(GetDlgItem(parent, panel::kGotoFrameEdit), "0");

    app->ShadowDistance() = 0.01125f;
    app->SelfShadowMode() = 1;
    app->state.modelOutlineColorRed = 0;
    app->state.modelOutlineColorGreen = 0;
    app->state.modelOutlineColorBlue = 0;
    ClearVideoBackground(*app);

    if (app->CameraMode() == 0) {
        SendDlgItemMessageA(hwnd, panel::kIkChainCombo, CB_RESETCONTENT, 0, 0);
        SendDlgItemMessageA(hwnd, panel::kRegisterScopeCombo, CB_RESETCONTENT, 0, 0);
        SendDlgItemMessageA(hwnd, panel::kModelVisibleCheckbox, BM_SETCHECK, BST_UNCHECKED, 0);
        RebuildCameraModePanel(app);
        app->CameraMode() = 1;
        PostModelReload2(app);
        HandleWindowSize(app);
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    app->ViewOffsetX() = 0.0f;
    app->ViewOffsetY() = 0.0f;
    app->state.accessoryRenderSplitOrder = 1;
    app->CurrentFrame() = 0;
    app->CameraDistance() = -45.0f;
    app->ViewToolDragOperation() = ViewportToolAction::None;
    app->ViewportToolOperation() = ViewportToolAction::None;
    app->InteractionDragMode() = ViewportDragMode::None;
    app->CameraRotation()[0] = 0.0f;
    app->BoneBoxSelectionActive() = 0;
    app->CameraRotation()[1] = 0.0f;
    app->ReleaseClipboardBuffers();
    app->CameraRotation()[2] = 0.0f;
    app->state.timelineStartFrame = 0;
    app->LastRegisteredFrame() = 0;
    app->CaptureMode() = ScreenCaptureMode::Disabled;
    app->state.projectedShadowBlendEnabled = 1;

    ReleaseSceneModels(*app);
    ReleaseGlobalTimelineTracks(*app);
    ReleaseAccessoriesAndTracks(*app);

    ResetEditingControls(app);
    CreateDefaultTracks(app);
    DrawMenuBar(hwnd);
    ResetViewControls(app);
    ResetProjectMenu(hwnd);

    RebuildTimelineTrackPanel(app);
    PanelPaint(app);
    SelectionReeval(app);
    ReloadModels(app);
    RefreshLightPanel(app);
    RefreshSelfShadowPanel(app);
    ApplyGravityTrack(app);
    PostModelReload2(app);
    PostViewRefresh(app);
    InvalidateRect(hwnd, nullptr, FALSE);
}

} // namespace mikudancestudio
