#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikudancestudio/panel_controls.hpp"
#include <Windows.h>

#include <algorithm>

#include "panel_layout.hpp"
#include "mikudancestudio/bottom_panel_layout.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"

namespace mikudancestudio {

namespace {

void MoveCtrl(HWND parent, int id, int x, int y, int w, int h) {
    MoveWindow(GetDlgItem(parent, id), x, y, w, h, TRUE);
}

void LayoutTimelineControls(HWND hwnd, int side, int bottom) {
    const int center = side / 2;
    MoveCtrl(hwnd, panel::kUndoButton, center - 80, 21, 70, 24);
    MoveCtrl(hwnd, panel::kRedoButton, center + 10, 21, 70, 24);
    MoveCtrl(hwnd, panel::kPreviousFrameButton, center - 49, 67, 20, 24);
    MoveCtrl(hwnd, panel::kNextFrameButton, center + 29, 67, 20, 24);
    MoveCtrl(hwnd, panel::kPreviousKeyframeButton, center - 79, 69, 20, 22);
    MoveCtrl(hwnd, panel::kNextKeyframeButton, center + 59, 69, 20, 22);
    MoveCtrl(hwnd, panel::kCurrentFrameEdit, center - 27, 66, 54, 24);
    MoveCtrl(hwnd, panel::kLastFrameButton, side - 30, 69, 20, 22);
    MoveCtrl(hwnd, panel::kFirstFrameButton, 15, 69, 20, 22);

    MoveCtrl(hwnd, panel::kTimelineVScroll, side - 19, 162, 16, bottom - 410);
    MoveCtrl(hwnd, panel::kTimelineHScroll, 97, bottom - 247, side - 116, 16);
    MoveCtrl(hwnd, panel::kShowCurrentFrameButton, 8, bottom - 247, 80, 18);
    MoveCtrl(hwnd, panel::kSelectColumnButton, center + 15, bottom - 224, 50, 18);
    MoveCtrl(hwnd, panel::kDeleteFramesButton, center + 70, bottom - 224, 50, 18);
    MoveCtrl(hwnd, panel::kCopyFramesButton, center - 119, bottom - 224, 40, 18);
    MoveCtrl(hwnd, panel::kPasteButton, center - 76, bottom - 224, 40, 18);
    MoveCtrl(hwnd, panel::kReversePasteButton, center - 33, bottom - 224, 40, 18);
    MoveCtrl(hwnd, panel::kRangeStartEdit, center - 3, bottom - 201, 50, 14);
    MoveCtrl(hwnd, panel::kRangeStopEdit, center + 69, bottom - 201, 50, 14);
    MoveCtrl(hwnd, panel::kRegisterScopeCombo, center - 118, bottom - 193, 100, 400);
    MoveCtrl(hwnd, panel::kSelectRangeButton, center - 4, bottom - 181, 60, 18);
    MoveCtrl(hwnd, panel::kExpandShrinkButton, center + 60, bottom - 181, 60, 18);
}

void LayoutModelAndCameraControls(HWND hwnd, int bottom) {
    MoveCtrl(hwnd, panel::kCurveLinearButton, 144, bottom - 26, 63, 18);
    MoveCtrl(hwnd, panel::kCurvePasteButton, 144, bottom - 52, 63, 18);
    MoveCtrl(hwnd, panel::kCurveCopyButton, 144, bottom - 78, 63, 18);
    MoveCtrl(hwnd, panel::kInterpCurveCombo, 144, bottom - 135, 63, 120);
    MoveCtrl(hwnd, panel::kAutoInterpolationCheckbox, 144, bottom - 105, 13, 13);
    MoveCtrl(hwnd, panel::kMainComboModel, 225, bottom - 138, 125, 200);
    MoveCtrl(hwnd, panel::kLoadModelButton, 224, bottom - 112, 60, 21);
    MoveCtrl(hwnd, panel::kDeleteModelButton, 291, bottom - 112, 60, 21);
    MoveCtrl(hwnd, panel::kRegisterModelDisplayButton, 291, bottom - 35, 60, 28);
    MoveCtrl(hwnd, panel::kModelVisibleCheckbox, 225, bottom - 84, 13, 13);
    MoveCtrl(hwnd, panel::kShadowCheckbox, 267, bottom - 86, 40, 18);
    MoveCtrl(hwnd, panel::kAddBlendCheckbox, 310, bottom - 86, 41, 18);
    MoveCtrl(hwnd, panel::kEditExternalParentButton, 328, bottom - 62, 22, 22);
    MoveCtrl(hwnd, panel::kIkChainCombo, 225, bottom - 61, 100, 100);
    MoveCtrl(hwnd, panel::kIkOnRadio, 227, bottom - 36, 13, 13);
    MoveCtrl(hwnd, panel::kIkOffRadio, 227, bottom - 19, 13, 13);
    MoveCtrl(hwnd, panel::kResetCameraButton, 368, bottom - 139, 70, 23);
    MoveCtrl(hwnd, panel::kPerspectiveCheckbox, 443, bottom - 139, 65, 23);
    MoveCtrl(hwnd, panel::kFovEdit, 477, bottom - 111, 30, 14);
    MoveCtrl(hwnd, panel::kFovSlider, 363, bottom - 95, 151, 20);
    MoveCtrl(hwnd, panel::kRegisterCameraButton, 463, bottom - 40, 45, 33);
    MoveCtrl(hwnd, panel::kMainComboNormal, 368, bottom - 53, 90, 100);
    MoveCtrl(hwnd, panel::kBoneRegisterCombo, 368, bottom - 28, 90, 300);
    MoveCtrl(hwnd, panel::kExpandCameraPanelButton, 363, bottom - 155, 14, 14);
    MoveCtrl(hwnd, panel::kCollapseCameraPanelButton, 363, bottom - 155, 14, 14);
}

void LayoutLightControls(HWND hwnd, int bottom, int shift) {
    MoveCtrl(hwnd, panel::kLightColorSliderR, 514 - shift, bottom - 140, 136, 18);
    MoveCtrl(hwnd, panel::kLightColorEditR, 650 - shift, bottom - 140, 23, 14);
    MoveCtrl(hwnd, panel::kLightColorSliderG, 514 - shift, bottom - 122, 136, 18);
    MoveCtrl(hwnd, panel::kLightColorEditG, 650 - shift, bottom - 122, 23, 14);
    MoveCtrl(hwnd, panel::kLightColorSliderB, 514 - shift, bottom - 104, 136, 18);
    MoveCtrl(hwnd, panel::kLightColorEditB, 650 - shift, bottom - 104, 23, 14);
    MoveCtrl(hwnd, panel::kLightDirSliderX, 514 - shift, bottom - 84, 132, 20);
    MoveCtrl(hwnd, panel::kLightDirEditX, 646 - shift, bottom - 84, 27, 14);
    MoveCtrl(hwnd, panel::kLightDirSliderY, 514 - shift, bottom - 66, 132, 20);
    MoveCtrl(hwnd, panel::kLightDirEditY, 646 - shift, bottom - 66, 27, 14);
    MoveCtrl(hwnd, panel::kLightDirSliderZ, 514 - shift, bottom - 48, 132, 20);
    MoveCtrl(hwnd, panel::kLightDirEditZ, 646 - shift, bottom - 48, 27, 14);
    MoveCtrl(hwnd, panel::kRegisterLightButton, 590 - shift, bottom - 26, 75, 20);
    MoveCtrl(hwnd, panel::kResetLightButton, 524 - shift, bottom - 26, 50, 20);
    MoveCtrl(hwnd, panel::kExpandLightPanelButton, 501 - shift, bottom - 155, 14, 14);
    MoveCtrl(hwnd, panel::kCollapseLightPanelButton, 501 - shift, bottom - 155, 14, 14);
}

void LayoutShadowControls(HWND hwnd, int bottom, int shift) {
    MoveCtrl(hwnd, panel::kExpandSelfShadowPanelButton, 684 - shift, bottom - 155, 14, 14);
    MoveCtrl(hwnd, panel::kCollapseSelfShadowPanelButton, 684 - shift, bottom - 155, 14, 14);
    MoveCtrl(hwnd, panel::kEditOffCheckbox, 688 - shift, bottom - 135, 54, 22);
    MoveCtrl(hwnd, panel::kEditMode1Checkbox, 745 - shift, bottom - 135, 54, 22);
    MoveCtrl(hwnd, panel::kEditMode2Checkbox, 802 - shift, bottom - 135, 54, 22);
    MoveCtrl(hwnd, panel::kSelfShadowRangeSlider, 683 - shift, bottom - 80, 176, 25);
    MoveCtrl(hwnd, panel::kSelfShadowRangeEdit, 820 - shift, bottom - 100, 30, 14);
    MoveCtrl(hwnd, panel::kRegisterSelfShadowButton, 745 - shift, bottom - 36, 54, 30);
}

void LayoutAccessoryControls(HWND hwnd, int bottom, int shift) {
    MoveCtrl(hwnd, panel::kExpandAccessoryPanelButton, 864 - shift, bottom - 155, 14, 14);
    MoveCtrl(hwnd, panel::kCollapseAccessoryPanelButton, 864 - shift, bottom - 155, 14, 14);
    MoveCtrl(hwnd, panel::kAccessoryCombo, 868 - shift, bottom - 140, 125, 150);
    MoveCtrl(hwnd, panel::kLoadAccessoryButton, 867 - shift, bottom - 116, 60, 18);
    MoveCtrl(hwnd, panel::kDeleteAccessoryButton, 934 - shift, bottom - 116, 60, 18);
    MoveCtrl(hwnd, panel::kAccessoryVisibleCheckbox, 1000 - shift, bottom - 142, 13, 13);
    MoveCtrl(hwnd, panel::kAccessoryShadowCheckbox, 1000 - shift, bottom - 127, 13, 13);
    MoveCtrl(hwnd, panel::kAccessoryAddBlendCheckbox, 999 - shift, bottom - 113, 53, 17);
    MoveCtrl(hwnd, panel::kMainComboGround, 868 - shift, bottom - 95, 90, 100);
    MoveCtrl(hwnd, panel::kAttachBoneCombo, 962 - shift, bottom - 95, 90, 300);
    MoveCtrl(hwnd, panel::kAccPosXEdit, 877 - shift, bottom - 70, 48, 14);
    MoveCtrl(hwnd, panel::kAccPosYEdit, 940 - shift, bottom - 70, 48, 14);
    MoveCtrl(hwnd, panel::kAccPosZEdit, 1003 - shift, bottom - 70, 48, 14);
    MoveCtrl(hwnd, panel::kAccRotXEdit, 877 - shift, bottom - 50, 48, 14);
    MoveCtrl(hwnd, panel::kAccRotYEdit, 940 - shift, bottom - 50, 48, 14);
    MoveCtrl(hwnd, panel::kAccRotZEdit, 1003 - shift, bottom - 50, 48, 14);
    MoveCtrl(hwnd, panel::kAccScaleEdit, 877 - shift, bottom - 30, 48, 14);
    MoveCtrl(hwnd, panel::kAccOpacityEdit, 940 - shift, bottom - 30, 48, 14);
    MoveCtrl(hwnd, panel::kRegisterAccessoryButton, 995 - shift, bottom - 32, 58, 26);
}

void LayoutBoneControls(HWND hwnd, int bottom) {
    MoveCtrl(hwnd, panel::kExpandBonePanelButton, 363, bottom - 155, 14, 14);
    MoveCtrl(hwnd, panel::kCollapseBonePanelButton, 363, bottom - 155, 14, 14);
    MoveCtrl(hwnd, panel::kBoneSelectRadio, 366, bottom - 140, 60, 28);
    MoveCtrl(hwnd, panel::kBoneRotateRadio, 430, bottom - 140, 60, 28);
    MoveCtrl(hwnd, panel::kBoneMoveRadio, 494, bottom - 140, 60, 28);
    MoveCtrl(hwnd, panel::kBoxSelectRadio, 366, bottom - 105, 60, 24);
    MoveCtrl(hwnd, panel::kSelectAllBonesButton, 430, bottom - 105, 60, 24);
    MoveCtrl(hwnd, panel::kSelectUnregisteredBonesButton, 494, bottom - 105, 60, 24);
    MoveCtrl(hwnd, panel::kCopyBonePoseButton, 366, bottom - 70, 60, 24);
    MoveCtrl(hwnd, panel::kBonePasteButton, 430, bottom - 70, 60, 24);
    MoveCtrl(hwnd, panel::kBoneReversePasteButton, 494, bottom - 70, 60, 24);
    MoveCtrl(hwnd, panel::kPhysicsCheckbox, 500, bottom - 36, 48, 28);
    MoveCtrl(hwnd, panel::kResetBonePoseButton, 430, bottom - 32, 60, 24);
    MoveCtrl(hwnd, panel::kRegisterFrameButton, 366, bottom - 36, 60, 28);
}

void LayoutMorphControls(HWND hwnd, int bottom, int shift) {
    MoveCtrl(hwnd, panel::kExpandMorphPanelButton, 598 - shift, bottom - 155, 14, 14);
    MoveCtrl(hwnd, panel::kCollapseMorphPanelButton, 598 - shift, bottom - 155, 14, 14);
    MoveCtrl(hwnd, panel::kMorphCombo1, 618 - shift, bottom - 120, 92, 500);
    MoveCtrl(hwnd, panel::kMorphPreviousButton1, 602 - shift, bottom - 121, 16, 22);
    MoveCtrl(hwnd, panel::kMorphNextButton1, 710 - shift, bottom - 121, 16, 22);
    MoveCtrl(hwnd, panel::kMorphSlider1, 597 - shift, bottom - 100, 135, 25);
    MoveCtrl(hwnd, panel::kMorphEdit1, 642 - shift, bottom - 138, 28, 14);
    MoveCtrl(hwnd, panel::kMorphCombo0, 618 - shift, bottom - 50, 92, 500);
    MoveCtrl(hwnd, panel::kMorphPreviousButton0, 602 - shift, bottom - 51, 16, 22);
    MoveCtrl(hwnd, panel::kMorphNextButton0, 710 - shift, bottom - 51, 16, 22);
    MoveCtrl(hwnd, panel::kMorphSlider0, 597 - shift, bottom - 30, 135, 25);
    MoveCtrl(hwnd, panel::kMorphEdit0, 642 - shift, bottom - 68, 28, 14);
    MoveCtrl(hwnd, panel::kMorphCombo2, 749 - shift, bottom - 120, 92, 500);
    MoveCtrl(hwnd, panel::kMorphPreviousButton2, 733 - shift, bottom - 121, 16, 22);
    MoveCtrl(hwnd, panel::kMorphNextButton2, 841 - shift, bottom - 121, 16, 22);
    MoveCtrl(hwnd, panel::kMorphSlider2, 729 - shift, bottom - 100, 135, 25);
    MoveCtrl(hwnd, panel::kMorphEdit2, 773 - shift, bottom - 138, 28, 14);
    MoveCtrl(hwnd, panel::kMorphCombo3, 749 - shift, bottom - 50, 92, 500);
    MoveCtrl(hwnd, panel::kMorphPreviousButton3, 733 - shift, bottom - 51, 16, 22);
    MoveCtrl(hwnd, panel::kMorphNextButton3, 841 - shift, bottom - 51, 16, 22);
    MoveCtrl(hwnd, panel::kMorphSlider3, 729 - shift, bottom - 30, 135, 25);
    MoveCtrl(hwnd, panel::kMorphEdit3, 773 - shift, bottom - 68, 28, 14);
    MoveCtrl(hwnd, panel::kRegisterMorphButton1, 675 - shift, bottom - 141, 50, 19);
    MoveCtrl(hwnd, panel::kRegisterMorphButton0, 675 - shift, bottom - 71, 50, 19);
    MoveCtrl(hwnd, panel::kRegisterMorphButton3, 807 - shift, bottom - 71, 50, 19);
    MoveCtrl(hwnd, panel::kRegisterMorphButton2, 807 - shift, bottom - 141, 50, 19);
}

void LayoutPlaybackControls(HWND hwnd, int bottom, int shift) {
    MoveCtrl(hwnd, panel::kViewFrontButton, 886 - shift, bottom - 141, 38, 17);
    MoveCtrl(hwnd, panel::kViewBackButton, 925 - shift, bottom - 141, 37, 17);
    MoveCtrl(hwnd, panel::kViewTopButton, 963 - shift, bottom - 141, 37, 17);
    MoveCtrl(hwnd, panel::kViewLeftButton, 886 - shift, bottom - 121, 38, 17);
    MoveCtrl(hwnd, panel::kViewRightButton, 925 - shift, bottom - 121, 37, 17);
    MoveCtrl(hwnd, panel::kViewBottomButton, 963 - shift, bottom - 121, 37, 17);
    MoveCtrl(hwnd, panel::kPlayButton, 887 - shift, bottom - 63, 50, 24);
    MoveCtrl(hwnd, panel::kPlayStartFrameEdit, 888 - shift, bottom - 36, 50, 14);
    MoveCtrl(hwnd, panel::kPlayStopFrameEdit, 952 - shift, bottom - 36, 50, 14);
    MoveCtrl(hwnd, panel::kPlaybackLoopCheckbox, 952 - shift, bottom - 58, 13, 13);
    MoveCtrl(hwnd, panel::kCameraRefModelCheckbox, 902 - shift, bottom - 99, 13, 13);
    MoveCtrl(hwnd, panel::kCameraRefBoneCheckbox, 971 - shift, bottom - 99, 13, 13);
    MoveCtrl(hwnd, panel::kPlaybackReturnCheckbox, 952 - shift, bottom - 19, 13, 13);
    MoveCtrl(hwnd, panel::kPlaybackFromCurrentCheckbox, 888 - shift, bottom - 19, 13, 13);
    MoveCtrl(hwnd, panel::kFrameVolumeSlider, 1017 - shift, bottom - 63, 22, 57);
    MoveCtrl(hwnd, panel::kFollowCameraCheckbox, 1002 - shift, bottom - 141, 35, 37);
}

void LimitWindowSize(HWND window) {
    RECT bounds{};
    GetWindowRect(window, &bounds);
    if (bounds.right - bounds.left > 2560)
        SetWindowPos(window, nullptr, bounds.left, bounds.top, 2560, bounds.bottom - bounds.top,
                     SWP_SHOWWINDOW);
    GetWindowRect(window, &bounds);
    if (bounds.bottom - bounds.top > 1920)
        SetWindowPos(window, nullptr, bounds.left, bounds.top, bounds.right - bounds.left, 1920,
                     SWP_SHOWWINDOW);
}

void ResizeSidebar(MMDApp& app, int width) {
    if (app.FloatingWindow()) {
        app.SidebarWidth() = width - 3;
        RebuildTimelineTrackPanel(&app);
        return;
    }

#if defined(_M_X64)
    const float scaled = app.SidebarRatio() * width;
#else
    const double scaled = static_cast<double>(app.SidebarRatio()) * width;
#endif
    const int previous = app.SidebarWidth();
    app.SidebarWidth() = std::max(250, static_cast<int>(scaled));
    if (app.SidebarWidth() > previous)
        PanelPaint(&app);
}

} // namespace

void HandleWindowSize(MMDApp* app) {
    const HWND hwnd = app->MainWindow();
    if (!hwnd)
        return;
    LimitWindowSize(hwnd);
    RECT client{};
    GetClientRect(hwnd, &client);
    ResizeSidebar(*app, client.right);
    GetClientRect(hwnd, &client);
    const int bottom = client.bottom;
    LayoutTimelineControls(hwnd, app->SidebarWidth(), bottom);
    const auto layout = ComputeBottomPanelLayout(app, BottomPanelLayer::Controls);
    LayoutModelAndCameraControls(hwnd, bottom);
    LayoutLightControls(hwnd, bottom, layout.light);
    LayoutShadowControls(hwnd, bottom, layout.selfShadow);
    LayoutAccessoryControls(hwnd, bottom, layout.accessory);
    LayoutBoneControls(hwnd, bottom);
    LayoutMorphControls(hwnd, bottom, layout.morph);
    LayoutPlaybackControls(hwnd, bottom, layout.playback);

    RefreshVisibleControls(hwnd, panel::kLightColorSliderR, panel::kCollapseLightPanelButton);
    RefreshVisibleControls(hwnd, panel::kAccessoryCombo, panel::kCollapseAccessoryPanelButton);
    RefreshVisibleControls(hwnd, panel::kMorphCombo0, panel::kCollapseMorphPanelButton);
    RefreshVisibleControls(hwnd, panel::kViewFrontButton, panel::kPlaybackFromCurrentCheckbox);
    RefreshVisibleControls(hwnd, panel::kCameraRefBoneCheckbox, panel::kFollowCameraCheckbox);

    RefreshMainWindowViewport(app);
    LayoutViewportPanels(app);
}

void RelayoutSidebarControls(MMDApp* app) {
    const HWND hwnd = app->MainWindow();
    RECT client{};
    GetClientRect(hwnd, &client);
    LayoutTimelineControls(hwnd, app->SidebarWidth(), client.bottom);
    RefreshVisibleControls(hwnd, panel::kUndoButton, panel::kRedoButton);
    RefreshVisibleControls(hwnd, panel::kSelectRangeButton, panel::kRangeStopEdit);
    RefreshVisibleControls(hwnd, panel::kFirstFrameButton, panel::kLastFrameButton);
    RefreshVisibleControls(hwnd, panel::kRegisterScopeCombo, panel::kRegisterScopeCombo);
    RefreshMainWindowViewport(app);
    LayoutViewportPanels(app);
}

} // namespace mikudancestudio
