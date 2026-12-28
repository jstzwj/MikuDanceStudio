#pragma once

#include <Windows.h>
#include <initializer_list>

#include "mikudancestudio/panel_controls.hpp"

namespace mikudancestudio {

class MMDApp;

namespace panel {

struct SliderBinding {
    int slider;
    int edit;
    int minimum;
    int maximum;
    int brush;
    int tickInterval = 0;
    int morphLane = -1;
};

struct MorphRow {
    int combo;
    int previous;
    int next;
    int registerButton;
    SliderBinding weight;
};

inline constexpr MorphRow kMorphRows[] = {
    {kMorphCombo0,
     kMorphPreviousButton0,
     kMorphNextButton0,
     kRegisterMorphButton0,
     {kMorphSlider0, kMorphEdit0, 0, 100, 7, 0, 0}},
    {kMorphCombo1,
     kMorphPreviousButton1,
     kMorphNextButton1,
     kRegisterMorphButton1,
     {kMorphSlider1, kMorphEdit1, 0, 100, 6, 0, 1}},
    {kMorphCombo2,
     kMorphPreviousButton2,
     kMorphNextButton2,
     kRegisterMorphButton2,
     {kMorphSlider2, kMorphEdit2, 0, 100, 6, 0, 2}},
    {kMorphCombo3,
     kMorphPreviousButton3,
     kMorphNextButton3,
     kRegisterMorphButton3,
     {kMorphSlider3, kMorphEdit3, 0, 100, 7, 0, 3}},
};

void ShowMorphWeight(HWND window, const MorphRow& row, float weight);

inline constexpr SliderBinding kSliders[] = {
    {kFovSlider, kFovEdit, 1, 125, 9},
    {kLightColorSliderR, kLightColorEditR, 0, 255, 0},
    {kLightColorSliderG, kLightColorEditG, 0, 255, 1},
    {kLightColorSliderB, kLightColorEditB, 0, 255, 2},
    {kLightDirSliderX, kLightDirEditX, -100, 100, 3, 1000},
    {kLightDirSliderY, kLightDirEditY, -100, 100, 4, 1000},
    {kLightDirSliderZ, kLightDirEditZ, -100, 100, 5, 1000},
    kMorphRows[0].weight,
    kMorphRows[1].weight,
    kMorphRows[2].weight,
    kMorphRows[3].weight,
    {kFrameVolumeSlider, 0, 0, 100, 10},
    {kSelfShadowRangeSlider, kSelfShadowRangeEdit, 0, 9999, 8, 1000},
};

inline const SliderBinding* FindSlider(int id) {
    for (const auto& binding : kSliders)
        if (binding.slider == id || (binding.edit && binding.edit == id))
            return &binding;
    return nullptr;
}

inline void ClearOtherBoneTools(HWND window, int active) {
    // Keep the three button notifications in panel order. The select button
    // takes the active tool's place when clearing box, move or rotate.
    for (int id : {kBoxSelectRadio, kBoneMoveRadio, kBoneRotateRadio})
        CheckDlgButton(window, id == active ? kBoneSelectRadio : id, BST_UNCHECKED);
}

inline void ReplaceEditText(HWND window, int id, const char* text) {
    const HWND edit = GetDlgItem(window, id);
    SendMessageA(edit, EM_SETSEL, 0, GetWindowTextLengthA(edit));
    SendMessageA(edit, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(text));
}

} // namespace panel

void ApplyPanelFov(MMDApp& app);
void ShowCameraFov(MMDApp& app);
void RefreshCameraPanel(MMDApp& app);
void RefreshGravityControls(MMDApp& app, HWND dialog, bool initialize = false);

} // namespace mikudancestudio
