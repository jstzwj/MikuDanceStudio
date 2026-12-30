#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikudancestudio/panel_controls.hpp"
#include "model_selectors.hpp"
#include <Windows.h>

#include <cstdint>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "../model/model_order.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "ui_controls.hpp"

namespace mikudancestudio {
namespace {

struct TextEntry {
    int id;
    const char* en;
    const wchar_t* jp = ui::ButtonText(id);
};

// English texts in original call order (0x441AD0 EN branch).
constexpr TextEntry kEnTexts[] = {
    {panel::kUndoButton, "undo"},
    {panel::kRedoButton, "redo"},
    {panel::kPreviousFrameButton, "<"},
    {panel::kNextFrameButton, ">"},
    {panel::kShowCurrentFrameButton, "current"},
    {panel::kSelectColumnButton, "v-sel"},
    {panel::kDeleteFramesButton, "delete"},
    {panel::kCopyFramesButton, "copy"},
    {panel::kPasteButton, "paste"},
    {panel::kReversePasteButton, "revers"},
    {panel::kSelectRangeButton, "range-sel"},
    {panel::kExpandShrinkButton, "expand"},
    {panel::kCurveLinearButton, "liner"},
    {panel::kCurvePasteButton, "paste"},
    {panel::kCurveCopyButton, "copy"},
    {panel::kLoadModelButton, "load"},
    {panel::kDeleteModelButton, "delete"},
    {panel::kShadowCheckbox, "shadow", L"ｾﾙﾌ影"},
    {panel::kAddBlendCheckbox, "Add-syn"},
    {panel::kEditExternalParentButton, "OP"},
    {panel::kRegisterModelDisplayButton, "register"},
    {panel::kResetCameraButton, "reset"},
    {panel::kPerspectiveCheckbox, "perspect"},
    {panel::kRegisterCameraButton, "register"},
    {panel::kExpandCameraPanelButton, "+"},
    {panel::kCollapseCameraPanelButton, "-"},
    {panel::kResetLightButton, "reset"},
    {panel::kRegisterLightButton, "register"},
    {panel::kEditOffCheckbox, "off"},
    {panel::kEditMode1Checkbox, "mode1"},
    {panel::kEditMode2Checkbox, "mode2"},
    {panel::kRegisterSelfShadowButton, "register"},
    {panel::kExpandLightPanelButton, "+"},
    {panel::kCollapseLightPanelButton, "-"},
    {panel::kExpandAccessoryPanelButton, "+"},
    {panel::kCollapseAccessoryPanelButton, "-"},
    {panel::kLoadAccessoryButton, "load"},
    {panel::kDeleteAccessoryButton, "delete"},
    {panel::kAccessoryAddBlendCheckbox, "Add-syn"},
    {panel::kRegisterAccessoryButton, "register"},
    {panel::kViewFrontButton, "front"},
    {panel::kViewBackButton, "back"},
    {panel::kViewTopButton, "top"},
    {panel::kViewLeftButton, "left"},
    {panel::kViewRightButton, "right"},
    {panel::kViewBottomButton, "btm"},
    {panel::kPlayButton, "play"},
    {panel::kFollowCameraCheckbox, "track"},
    {panel::kBoneSelectRadio, "select"},
    {panel::kBoneRotateRadio, "rotate"},
    {panel::kBoneMoveRadio, "move"},
    {panel::kBoxSelectRadio, "BOX-sel"},
    {panel::kSelectAllBonesButton, "select all", L"全て選択"},
    {panel::kSelectUnregisteredBonesButton, "unregisted", L"未登録選"},
    {panel::kCopyBonePoseButton, "copy"},
    {panel::kBonePasteButton, "paste"},
    {panel::kBoneReversePasteButton, "revers"},
    {panel::kRegisterFrameButton, "register"},
    {panel::kPhysicsCheckbox, "physics"},
    {panel::kResetBonePoseButton, "reset"},
    {panel::kExpandBonePanelButton, "+"},
    {panel::kCollapseBonePanelButton, "-"},
    {panel::kExpandMorphPanelButton, "+"},
    {panel::kCollapseMorphPanelButton, "-"},
    {panel::kExpandSelfShadowPanelButton, "+"},
    {panel::kCollapseSelfShadowPanelButton, "-"},
    {panel::kRegisterMorphButton1, "register", L"登　録"},
    {panel::kRegisterMorphButton0, "register", L"登　録"},
    {panel::kRegisterMorphButton2, "register", L"登　録"},
    {panel::kRegisterMorphButton3, "register", L"登　録"},
    {panel::kCameraDistanceButton, "dist"},
    {panel::kInfoCheckbox, "info"},
    {panel::kFrameVolumeCheckbox, "low pow"},
    {panel::kCoordAxisCheckbox, "axis"},
    {panel::kSetGoToFrameButton, "set"},
    {panel::kSelfShadowCheckbox, "Fshadow"},
};

HWND Dlg(MMDApp* app, int id) {
    return GetDlgItem(static_cast<HWND>(app->Hwnd()), id);
}

static_assert([] {
    for (const auto& entry : kEnTexts)
        if (!entry.jp)
            return false;
    return true;
}(), "Each translated control needs a Japanese caption");

} // namespace

void LocalizeUI(MMDApp* app) {
    auto& s = *app;
    const bool english = s.EnglishUI() != 0;     // 658252
    const bool cameraMode = s.CameraMode() != 0; // 760

    HWND interpolationChannelCombo = Dlg(app, panel::kInterpCurveCombo);
    SendMessageA(interpolationChannelCombo, CB_RESETCONTENT, 0, 0);

    if (english) {
        for (const TextEntry& t : kEnTexts)
            SetWindowTextA(Dlg(app, t.id), t.en);
        SetWindowTextA(Dlg(app, panel::kModelEditToggle), cameraMode ? "To model" : "camera");
        SendMessageA(interpolationChannelCombo, CB_ADDSTRING, 0, (LPARAM) "x axis move");
        SendMessageA(interpolationChannelCombo, CB_ADDSTRING, 0, (LPARAM) "y axis move");
        SendMessageA(interpolationChannelCombo, CB_ADDSTRING, 0, (LPARAM) "z axis move");
        SendMessageA(interpolationChannelCombo, CB_ADDSTRING, 0, (LPARAM) "rotation");
        if (cameraMode) {
            SendMessageA(interpolationChannelCombo, CB_ADDSTRING, 0, (LPARAM) "distance");
            SendMessageA(interpolationChannelCombo, CB_ADDSTRING, 0, (LPARAM) "view angle");
        }
        SendMessageA(interpolationChannelCombo, CB_ADDSTRING, 0, (LPARAM) "all");
    } else {
        for (const TextEntry& t : kEnTexts)
            SetWindowTextW(Dlg(app, t.id), t.jp);
        SetWindowTextW(Dlg(app, panel::kModelEditToggle), cameraMode ? L"モデル編" : L"カメラ編");
        // JP combo strings verified byte-exact against the push sequence
        // 0x442909..0x442991 of the original: X translation(0x52D3D4) Y translation(0x52D3CC)
        // Z translation(0x52D3C4) rotation(0x52D470, full-width space) [distance(0x52D3BC)
        // view angle(0x52D3B4) in camera mode] all(0x52D3AC).
        SendMessageW(interpolationChannelCombo, CB_ADDSTRING, 0,
                     (LPARAM)L"Ｘ移動"); // 0x52D3D4
        SendMessageW(interpolationChannelCombo, CB_ADDSTRING, 0,
                     (LPARAM)L"Ｙ移動"); // 0x52D3CC
        SendMessageW(interpolationChannelCombo, CB_ADDSTRING, 0,
                     (LPARAM)L"Ｚ移動"); // 0x52D3C4
        SendMessageW(interpolationChannelCombo, CB_ADDSTRING, 0,
                     (LPARAM)L"回　転"); // 0x52D470
        if (cameraMode) {
            SendMessageW(interpolationChannelCombo, CB_ADDSTRING, 0,
                         (LPARAM)L"距　離"); // 0x52D3BC
            SendMessageW(interpolationChannelCombo, CB_ADDSTRING, 0,
                         (LPARAM)L"視野角"); // 0x52D3B4
        }
        SendMessageW(interpolationChannelCombo, CB_ADDSTRING, 0,
                     (LPARAM)L"すべて"); // 0x52D3AC
    }
    SendMessageA(interpolationChannelCombo, CB_SETCURSEL, 3, 0);

    // model-slot language flag sweep (20 x 5 slots at this+1920); the x64
    // twin sub_7FF7CB438E70 sweeps all 255 slots (mov r8d, 0FFh ... dec r8
    // at 0x7FF7CB43A4E0), storing the app language byte into model+0x3560
    // (= englishUI, x64 store at 0x7FF7CB43A4F5; x86 twin 12740 - the
    // same typed field on both ABIs, never a raw offset).
    for (int i = 0; i < kModelSlotCount; ++i) {
        mdl::ModelRecord* slot = s.ModelSlot(i);
        if (slot != nullptr)
            slot->englishUI = static_cast<unsigned char>(english);
    }
    if (s.Audio() != nullptr)
        s.Audio()->englishUI = static_cast<unsigned char>(english);

    InvalidateRect(static_cast<HWND>(s.Hwnd()), nullptr, FALSE);
    RebuildTimelineTrackPanel(app);   // 0x42F1E0
    InvalidateSelectionReadouts(app); // 0x40D070

    if (cameraMode) {
        HWND combo434 = Dlg(app, panel::kRegisterScopeCombo);
        SendMessageA(combo434, CB_DELETESTRING, 0, 0);
        SendMessageA(combo434, CB_DELETESTRING, 0, 0);
        SendMessageA(combo434, CB_DELETESTRING, 0, 0);
        if (english) {
            SendMessageA(combo434, CB_INSERTSTRING, 0, (LPARAM) "gravity");
            SendMessageA(combo434, CB_INSERTSTRING, 0, (LPARAM) "s shadow");
            SendMessageA(combo434, CB_INSERTSTRING, 0, (LPARAM) "light");
            SendMessageA(combo434, CB_INSERTSTRING, 0, (LPARAM) "camera");
        } else {
            // JP strings verified byte-exact: gravity(0x52D3A4) self-shadow(0x52D398)
            // lighting(0x52D390) camera(0x52B784).
            SendMessageW(combo434, CB_INSERTSTRING, 0,
                         (LPARAM)L"重力"); // 0x52D3A4
            SendMessageW(combo434, CB_INSERTSTRING, 0,
                         (LPARAM)L"セルフ影"); // 0x52D398
            SendMessageW(combo434, CB_INSERTSTRING, 0,
                         (LPARAM)L"照明"); // 0x52D390
            SendMessageW(combo434, CB_INSERTSTRING, 0,
                         (LPARAM)L"カメラ"); // 0x52B784
        }
        SendMessageA(combo434, CB_SETCURSEL, 0, 0);
    } else {
        PostLoadInit(s.SelectedModel()); // 0x49C850
    }

    const HWND models = Dlg(app, panel::kMainComboModel);
    const HWND ground = Dlg(app, panel::kMainComboGround);
    const HWND parent = Dlg(app, panel::kMainComboNormal);
    const auto modelRow = SendMessageA(models, CB_GETCURSEL, 0, 0);
    const auto groundRow = SendMessageA(ground, CB_GETCURSEL, 0, 0);
    const auto parentRow = SendMessageA(parent, CB_GETCURSEL, 0, 0);
    panel::ResetModelSelectors(s.MainWindow(), english);

    for (int order = 1; order < kModelSlotCount; ++order) {
        const int slot = FindOrderedModel(s, ModelOrder::Draw, order);
        if (slot < 0)
            continue;
        const auto* model = s.ModelSlot(slot);
        LPARAM name = reinterpret_cast<LPARAM>(english ? model->nameEn : model->name);
        SendMessageA(models, CB_ADDSTRING, 0, name);
        SendMessageA(ground, CB_ADDSTRING, 0, name);
        SendMessageA(parent, CB_ADDSTRING, 0, name);
    }

    SendMessageA(models, CB_SETCURSEL, modelRow, 0);
    SendMessageA(ground, CB_SETCURSEL, groundRow, 0);
    SendMessageA(parent, CB_SETCURSEL, parentRow, 0);
}

} // namespace mikudancestudio
