#pragma once

#include "mikudancestudio/panel_controls.hpp"
#include <Windows.h>
#include <commctrl.h>

namespace mikudancestudio::ui {

struct Column {
    enum class Anchor { Left, Center, Right };

    constexpr Column(int offset, Anchor anchor = Anchor::Left) : offset(offset), anchor(anchor) {}

    int Resolve(int sidebarWidth) const {
        if (anchor == Anchor::Center)
            return sidebarWidth / 2 + offset;
        if (anchor == Anchor::Right)
            return sidebarWidth + offset;
        return offset;
    }

    int offset;
    Anchor anchor;
};

constexpr Column FromCenter(int offset) {
    return {offset, Column::Anchor::Center};
}

constexpr Column FromRight(int offset) {
    return {offset, Column::Anchor::Right};
}

struct ControlSpec {
    int id;
    Column x;
    int y;
    int width;
    int height;
    DWORD style;
    const char* ansiClass;
    const char* ansiText;
    const wchar_t* wideButtonText = nullptr;
    DWORD extendedStyle = 0;

    HWND Create(HWND parent, HINSTANCE instance, int sidebarWidth) const;
};

constexpr DWORD Visible = WS_CHILD | WS_VISIBLE;
constexpr DWORD Disabled = Visible | WS_DISABLED;
constexpr DWORD Hidden = WS_CHILD;
constexpr DWORD Toggle = BS_AUTOCHECKBOX | BS_PUSHLIKE;

constexpr ControlSpec Button(int id, const wchar_t* text, Column x, int y, int w, int h,
                             DWORD style = Visible) {
    return {id, x, y, w, h, style, nullptr, nullptr, text};
}

constexpr ControlSpec Button(int id, const char* text, Column x, int y, int w, int h,
                             DWORD style = Visible) {
    return {id, x, y, w, h, style, "BUTTON", text};
}

constexpr ControlSpec Edit(int id, Column x, int y, int w, int h, DWORD style) {
    return {id, x, y, w, h, style, "EDIT", "", nullptr, WS_EX_STATICEDGE};
}

constexpr ControlSpec Combo(int id, Column x, int y, int w, int h, DWORD style = Visible) {
    return {id, x, y, w, h, style | WS_VSCROLL | CBS_DROPDOWNLIST, "COMBOBOX", ""};
}

constexpr ControlSpec Slider(int id, Column x, int y, int w, int h, DWORD style) {
    return {id, x, y, w, h, style, TRACKBAR_CLASSA, ""};
}

constexpr ControlSpec ScrollBar(int id, Column x, int y, int w, int h, DWORD style) {
    return {id, x, y, w, h, style, "SCROLLBAR", ""};
}

// Creation order also determines sibling order and the order of subclass installation.
inline constexpr ControlSpec kControls[] = {
    Button(panel::kUndoButton, L"元に戻す", FromCenter(-75), 24, 60, 18, Disabled),
    Button(panel::kRedoButton, L"やり直し", FromCenter(5), 24, 60, 18, Disabled),

    Edit(panel::kCurrentFrameEdit, FromCenter(-25), 66, 50, 20, Visible | ES_CENTER),
    Button(panel::kPreviousFrameButton, L"＜", FromCenter(-47), 66, 20, 20),
    Button(panel::kNextFrameButton, L"＞", FromCenter(27), 66, 20, 20),
    Button(panel::kPreviousKeyframeButton, ".<", FromCenter(-107), 68, 20, 22),
    Button(panel::kNextKeyframeButton, ">.", FromCenter(87), 68, 20, 22),
    Button(panel::kFirstFrameButton, "|<", FromCenter(-107), 68, 20, 22),
    Button(panel::kLastFrameButton, ">|", FromCenter(87), 68, 20, 22),

    ScrollBar(panel::kTimelineVScroll, 232, 250, 16, 300, Visible | SBS_VERT),
    ScrollBar(panel::kTimelineHScroll, 70, 400, 163, 16, Visible | SBS_HORZ),
    Button(panel::kShowCurrentFrameButton, L"現フレーム", 8, 640, 60, 18),
    Button(panel::kSelectColumnButton, L"縦選択", 140, 170, 50, 18),
    Button(panel::kDeleteFramesButton, L"削　除", 195, 170, 50, 18),
    Button(panel::kCopyFramesButton, L"コピー", 6, 170, 40, 18),
    Button(panel::kPasteButton, L"ﾍﾟｰｽﾄ", 49, 170, 40, 18, Disabled),
    Button(panel::kReversePasteButton, L"反転P", 92, 170, 40, 18, Disabled),

    Edit(panel::kRangeStartEdit, 10, 196, 50, 14, Visible | ES_CENTER),
    Edit(panel::kRangeStopEdit, 82, 196, 50, 14, Visible | ES_CENTER),
    Button(panel::kSelectRangeButton, L"範囲選択", 140, 195, 50, 18),
    Button(panel::kExpandShrinkButton, L"拡大縮小", 195, 195, 50, 18, Disabled),
    Combo(panel::kRegisterScopeCombo, 195, 195, 50, 18),

    Button(panel::kCurveLinearButton, L"線形補間", 144, 26, 60, 18, Disabled),
    Button(panel::kCurvePasteButton, L"ペースト", 144, 52, 60, 18, Disabled),
    Button(panel::kCurveCopyButton, L"コピー", 144, 78, 60, 18, Disabled),
    Combo(panel::kInterpCurveCombo, 144, 120, 80, 100),
    Button(panel::kAutoInterpolationCheckbox, "", 477, 50, 60, 14, Visible | BS_AUTOCHECKBOX),

    Combo(panel::kMainComboModel, 144, 120, 80, 100),
    Button(panel::kLoadModelButton, L"読　込", FromRight(12), 24, 60, 18),
    Button(panel::kDeleteModelButton, L"削　除", FromRight(76), 24, 60, 18, Disabled),
    Button(panel::kModelVisibleCheckbox, "", 477, 50, 60, 14, Disabled | BS_AUTOCHECKBOX),
    Button(panel::kShadowCheckbox, L"影", 477, 50, 60, 14, Disabled | Toggle),
    Button(panel::kAddBlendCheckbox, L"加算", 477, 50, 60, 14, Disabled | Toggle),
    Button(panel::kRegisterModelDisplayButton, L"登　録", FromRight(12), 24, 60, 18, Disabled),
    Button(panel::kEditExternalParentButton, L"外", FromRight(76), 24, 60, 18, Disabled),
    Combo(panel::kIkChainCombo, 144, 120, 80, 100, Disabled),
    Button(panel::kIkOnRadio, "", 144, 120, 80, 100, Disabled | BS_AUTORADIOBUTTON),
    Button(panel::kIkOffRadio, "", 144, 120, 80, 100, Disabled | BS_AUTORADIOBUTTON),

    Button(panel::kResetCameraButton, L"初期化", FromRight(12), 24, 60, 18),
    Button(panel::kPerspectiveCheckbox, L"パース", FromRight(12), 24, 60, 18, Visible | Toggle),
    Slider(panel::kFovSlider, FromRight(12), 24, 60, 18, Visible | TBS_HORZ),
    Button(panel::kRegisterCameraButton, L"登　録", FromRight(12), 24, 60, 18),
    Combo(panel::kMainComboNormal, 144, 120, 80, 100),
    Combo(panel::kBoneRegisterCombo, 144, 120, 80, 100),
    Edit(panel::kFovEdit, 10, 196, 50, 14, Visible | ES_CENTER),
    Button(panel::kExpandCameraPanelButton, L"＋", FromRight(12), 24, 60, 18, Hidden),
    Button(panel::kCollapseCameraPanelButton, L"－", FromRight(12), 24, 60, 18),

    Slider(panel::kLightColorSliderR, FromRight(12), 24, 60, 18, Visible | TBS_NOTICKS),
    Edit(panel::kLightColorEditR, 10, 196, 50, 14, Visible | ES_CENTER | ES_AUTOHSCROLL),
    Slider(panel::kLightColorSliderG, FromRight(12), 24, 60, 18, Visible | TBS_NOTICKS),
    Edit(panel::kLightColorEditG, 10, 196, 50, 14, Visible | ES_CENTER | ES_AUTOHSCROLL),
    Slider(panel::kLightColorSliderB, FromRight(12), 24, 60, 18, Visible | TBS_NOTICKS),
    Edit(panel::kLightColorEditB, 10, 196, 50, 14, Visible | ES_CENTER | ES_AUTOHSCROLL),
    Slider(panel::kLightDirSliderX, FromRight(12), 24, 60, 18, Visible | TBS_AUTOTICKS),
    Edit(panel::kLightDirEditX, 10, 196, 50, 14, Visible | ES_CENTER | ES_AUTOHSCROLL),
    Slider(panel::kLightDirSliderY, FromRight(12), 24, 60, 18, Visible | TBS_AUTOTICKS),
    Edit(panel::kLightDirEditY, 10, 196, 50, 14, Visible | ES_CENTER | ES_AUTOHSCROLL),
    Slider(panel::kLightDirSliderZ, FromRight(12), 24, 60, 18, Visible | TBS_AUTOTICKS),
    Edit(panel::kLightDirEditZ, 10, 196, 50, 14, Visible | ES_CENTER | ES_AUTOHSCROLL),
    Button(panel::kRegisterLightButton, L"登　 録", FromRight(12), 24, 60, 18),
    Button(panel::kResetLightButton, L"初期化", FromRight(12), 24, 60, 18),
    Button(panel::kExpandLightPanelButton, L"＋", FromRight(12), 24, 60, 18, Hidden),
    Button(panel::kCollapseLightPanelButton, L"－", FromRight(12), 24, 60, 18),
    Button(panel::kExpandAccessoryPanelButton, L"＋", FromRight(12), 24, 60, 18, Hidden),
    Button(panel::kCollapseAccessoryPanelButton, L"－", FromRight(12), 24, 60, 18),
    Button(panel::kExpandSelfShadowPanelButton, L"＋", FromRight(12), 24, 60, 18, Hidden),
    Button(panel::kCollapseSelfShadowPanelButton, L"－", FromRight(12), 24, 60, 18),

    Combo(panel::kAccessoryCombo, 144, 120, 80, 100),
    Button(panel::kLoadAccessoryButton, L"読　込", FromRight(12), 24, 60, 18),
    Button(panel::kDeleteAccessoryButton, L"削　除", FromRight(76), 24, 60, 18),
    Button(panel::kAccessoryVisibleCheckbox, "", FromRight(12), 24, 60, 18, Visible | BS_AUTOCHECKBOX),
    Button(panel::kAccessoryShadowCheckbox, "", FromRight(12), 24, 60, 18, Visible | BS_AUTOCHECKBOX),
    Button(panel::kAccessoryAddBlendCheckbox, L"加 算", FromRight(12), 24, 60, 18, Visible | Toggle),
    Combo(panel::kMainComboGround, 144, 120, 80, 100),
    Combo(panel::kAttachBoneCombo, 144, 120, 80, 100),
    Edit(panel::kAccPosXEdit, 10, 196, 50, 14, Visible | ES_CENTER | ES_AUTOHSCROLL),
    Edit(panel::kAccPosYEdit, 10, 196, 50, 14, Visible | ES_CENTER | ES_AUTOHSCROLL),
    Edit(panel::kAccPosZEdit, 10, 196, 50, 14, Visible | ES_CENTER | ES_AUTOHSCROLL),
    Edit(panel::kAccRotXEdit, 10, 196, 50, 14, Visible | ES_CENTER | ES_AUTOHSCROLL),
    Edit(panel::kAccRotYEdit, 10, 196, 50, 14, Visible | ES_CENTER | ES_AUTOHSCROLL),
    Edit(panel::kAccRotZEdit, 10, 196, 50, 14, Visible | ES_CENTER | ES_AUTOHSCROLL),
    Edit(panel::kAccScaleEdit, 10, 196, 50, 14, Visible | ES_CENTER | ES_AUTOHSCROLL),
    Edit(panel::kAccOpacityEdit, 10, 196, 50, 14, Visible | ES_CENTER | ES_AUTOHSCROLL),
    Button(panel::kRegisterAccessoryButton, L"登　 録", FromRight(12), 24, 60, 18),

    Button(panel::kViewFrontButton, L"正面", 407, 117, 40, 18),
    Button(panel::kViewBackButton, L"背面", 449, 117, 39, 18),
    Button(panel::kViewTopButton, L"上面", 490, 117, 39, 18),
    Button(panel::kViewLeftButton, L"左面", 407, 137, 40, 18),
    Button(panel::kViewRightButton, L"右面", 449, 137, 39, 18),
    Button(panel::kViewBottomButton, L"下面", 490, 137, 39, 18),

    Button(panel::kPlayButton, L"再　生", 415, 32, 50, 28, Visible | Toggle),
    Button(panel::kFollowCameraCheckbox, L"追従", FromRight(12), 24, 60, 18, Visible | Toggle),
    Edit(panel::kPlayStartFrameEdit, 412, 75, 50, 14, Visible | ES_CENTER),
    Edit(panel::kPlayStopFrameEdit, 482, 75, 50, 14, Visible | ES_CENTER),
    Button(panel::kPlaybackLoopCheckbox, "", 477, 27, 60, 14, Visible | BS_AUTOCHECKBOX),
    Button(panel::kCameraRefModelCheckbox, "", 477, 50, 60, 14, Visible | BS_AUTOCHECKBOX),
    Button(panel::kCameraRefBoneCheckbox, "", 500, 50, 60, 14, Visible | BS_AUTOCHECKBOX),
    Button(panel::kPlaybackReturnCheckbox, "", 477, 50, 60, 14, Visible | BS_AUTOCHECKBOX),
    Button(panel::kPlaybackFromCurrentCheckbox, "", 477, 50, 60, 14, Visible | BS_AUTOCHECKBOX),

    Button(panel::kBoneSelectRadio, L"選　択", 8, 20, 60, 28, Hidden | Toggle),
    Button(panel::kBoneRotateRadio, L"回　転", 72, 20, 60, 28, Hidden | Toggle),
    Button(panel::kBoneMoveRadio, L"移　動", 136, 20, 60, 28, Hidden | Toggle),
    Button(panel::kBoxSelectRadio, L"BOX選択", 8, 55, 60, 22, Hidden | Toggle),
    Button(panel::kSelectAllBonesButton, L"", 72, 55, 60, 22, Hidden),
    Button(panel::kSelectUnregisteredBonesButton, L"", 136, 55, 60, 22, Hidden),
    Button(panel::kCopyBonePoseButton, L"コピー", 8, 90, 60, 22, Hidden),
    Button(panel::kBonePasteButton, L"ペースト", 72, 90, 60, 22, Hidden),
    Button(panel::kBoneReversePasteButton, L"反転ﾍﾟｰｽﾄ", 136, 90, 60, 22, Hidden),
    Button(panel::kRegisterFrameButton, L"登　録", 30, 122, 60, 28, Hidden),
    Button(panel::kResetBonePoseButton, L"初期化", 118, 122, 60, 28, Hidden),
    Button(panel::kPhysicsCheckbox, L"物 理", 72, 20, 60, 28, Hidden | Toggle),
    Button(panel::kExpandBonePanelButton, L"＋", FromRight(12), 24, 60, 18, Hidden),
    Button(panel::kCollapseBonePanelButton, L"－", FromRight(12), 24, 60, 18, Hidden),
    Button(panel::kExpandMorphPanelButton, L"＋", FromRight(12), 24, 60, 18, Hidden),
    Button(panel::kCollapseMorphPanelButton, L"－", FromRight(12), 24, 60, 18, Hidden),

    Combo(panel::kMorphCombo1, 144, 120, 80, 100, Hidden),
    Slider(panel::kMorphSlider1, 204, 60, 94, 18, Hidden | TBS_HORZ),
    Edit(panel::kMorphEdit1, 10, 196, 50, 14, Hidden | ES_CENTER | ES_AUTOHSCROLL),
    Button(panel::kMorphPreviousButton1, "<<", 206, 105, 16, 16, Hidden),
    Button(panel::kMorphNextButton1, ">>", 206, 105, 16, 16, Hidden),

    Combo(panel::kMorphCombo0, 144, 120, 80, 100, Hidden),
    Slider(panel::kMorphSlider0, 204, 125, 94, 18, Hidden | TBS_HORZ),
    Edit(panel::kMorphEdit0, 10, 196, 50, 14, Hidden | ES_CENTER | ES_AUTOHSCROLL),
    Button(panel::kMorphPreviousButton0, "<<", 206, 105, 16, 16, Hidden),
    Button(panel::kMorphNextButton0, ">>", 206, 105, 16, 16, Hidden),

    Combo(panel::kMorphCombo2, 144, 120, 80, 100, Hidden),
    Slider(panel::kMorphSlider2, 306, 60, 94, 18, Hidden | TBS_HORZ),
    Edit(panel::kMorphEdit2, 10, 196, 50, 14, Hidden | ES_CENTER | ES_AUTOHSCROLL),
    Button(panel::kMorphPreviousButton2, "<<", 206, 105, 16, 16, Hidden),
    Button(panel::kMorphNextButton2, ">>", 206, 105, 16, 16, Hidden),

    Combo(panel::kMorphCombo3, 144, 120, 80, 100, Hidden),
    Slider(panel::kMorphSlider3, 306, 60, 94, 18, Hidden | TBS_HORZ),
    Edit(panel::kMorphEdit3, 10, 196, 50, 14, Hidden | ES_CENTER | ES_AUTOHSCROLL),
    Button(panel::kMorphPreviousButton3, "<<", 206, 105, 16, 16, Hidden),
    Button(panel::kMorphNextButton3, ">>", 206, 105, 16, 16, Hidden),

    Button(panel::kRegisterMorphButton1, L"登録", 230, 20, 60, 18, Hidden),
    Button(panel::kRegisterMorphButton0, L"登録", 230, 85, 60, 18, Hidden),
    Button(panel::kRegisterMorphButton2, L"登録", 332, 20, 60, 18, Hidden),
    Button(panel::kRegisterMorphButton3, L"登録", 332, 20, 60, 18, Hidden),

    Slider(panel::kFrameVolumeSlider, 12, 24, 60, 18, Visible | TBS_VERT),
    Button(panel::kEditOffCheckbox, L"影なし", 8, 20, 60, 28, Visible | Toggle),
    Button(panel::kEditMode1Checkbox, L"モード1", 8, 20, 60, 28, Visible | Toggle),
    Button(panel::kEditMode2Checkbox, L"モード2", 8, 20, 60, 28, Visible | Toggle),

    Slider(panel::kSelfShadowRangeSlider, FromRight(12), 24, 60, 18, Visible | TBS_AUTOTICKS),
    Edit(panel::kSelfShadowRangeEdit, 10, 196, 50, 14, Visible | ES_CENTER | ES_AUTOHSCROLL),
    Button(panel::kRegisterSelfShadowButton, L"登　録", 230, 85, 60, 18),
    Button(panel::kModelEditToggle, L"モデル編", 230, 20, 60, 18),

    Button(panel::kResetPositionXButton, "X", 230, 20, 60, 18),
    Button(panel::kResetPositionYButton, "Y", 230, 20, 60, 18),
    Button(panel::kResetPositionZButton, "Z", 230, 20, 60, 18),
    Button(panel::kResetRotationXButton, "X", 230, 20, 60, 18),
    Button(panel::kResetRotationYButton, "Y", 230, 20, 60, 18),
    Button(panel::kResetRotationZButton, "Z", 230, 20, 60, 18),
    Button(panel::kCameraDistanceButton, L"距離", 230, 20, 60, 18),

    Edit(panel::kReadoutPosXEdit, 10, 196, 50, 14, Visible | ES_RIGHT | ES_AUTOHSCROLL),
    Edit(panel::kReadoutPosYEdit, 10, 196, 50, 14, Visible | ES_RIGHT | ES_AUTOHSCROLL),
    Edit(panel::kReadoutPosZEdit, 10, 196, 50, 14, Visible | ES_RIGHT | ES_AUTOHSCROLL),
    Edit(panel::kReadoutRotXEdit, 10, 196, 50, 14, Visible | ES_RIGHT | ES_AUTOHSCROLL),
    Edit(panel::kReadoutRotYEdit, 10, 196, 50, 14, Visible | ES_RIGHT | ES_AUTOHSCROLL),
    Edit(panel::kReadoutRotZEdit, 10, 196, 50, 14, Visible | ES_RIGHT | ES_AUTOHSCROLL),
    Edit(panel::kReadoutDistEdit, 10, 196, 50, 14, Visible | ES_RIGHT | ES_AUTOHSCROLL),

    Button(panel::kInfoCheckbox, L"情　報", FromRight(12), 24, 60, 18, Visible | Toggle),
    Button(panel::kFrameVolumeCheckbox, L"省エネ", FromRight(12), 24, 60, 18, Visible | Toggle),
    Button(panel::kCoordAxisCheckbox, L"座標軸", FromRight(12), 24, 60, 18, Visible | Toggle),
    Button(panel::kSetGoToFrameButton, L"ｾｯﾄ", FromRight(12), 24, 60, 18),
    Edit(panel::kGotoFrameEdit, 10, 196, 50, 14, Visible | ES_CENTER),
    Button(panel::kGoToFrameButton, "Go", FromRight(12), 24, 60, 18),
    Button(panel::kSelfShadowCheckbox, L"美　影", FromRight(12), 24, 60, 18, Visible | Toggle),
};

constexpr const wchar_t* ButtonText(int id) {
    for (const auto& control : kControls)
        if (control.id == id)
            return control.wideButtonText;
    return nullptr;
}

} // namespace mikudancestudio::ui
