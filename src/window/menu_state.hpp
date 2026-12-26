#pragma once

#include <Windows.h>

#include "mikudancestudio/menu_commands.h"
#include "mikudancestudio/mmd_app.hpp"

namespace mikudancestudio::menu {

inline void Check(HMENU menu, UINT command, bool checked) {
    CheckMenuItem(menu, command, checked ? MF_CHECKED : MF_UNCHECKED);
}

inline void ToggleFlag(HWND window, UINT command, std::uint8_t& flag) {
    flag = !flag;
    Check(GetMenu(window), command, flag != 0);
}

inline void CheckFrameRate(HMENU menu, float limit) {
    if (limit == 1000.0f) {
        Check(menu, MDS_CMD_FPS_30, false);
        Check(menu, MDS_CMD_FPS_60, false);
        Check(menu, MDS_CMD_FPS_UNLIMITED, true);
    } else if (limit == 30.0f) {
        Check(menu, MDS_CMD_FPS_UNLIMITED, false);
        Check(menu, MDS_CMD_FPS_60, false);
        Check(menu, MDS_CMD_FPS_30, true);
    } else {
        Check(menu, MDS_CMD_FPS_30, false);
        Check(menu, MDS_CMD_FPS_UNLIMITED, false);
        Check(menu, MDS_CMD_FPS_60, true);
    }
}

inline void CheckCaptureMode(HMENU menu, ScreenCaptureMode mode) {
    Check(menu, MDS_CMD_SCREEN_CAPTURE_OFF, mode == ScreenCaptureMode::Disabled);
    Check(menu, MDS_CMD_SCREEN_CAPTURE_MODE_1, mode == ScreenCaptureMode::FullFrame);
    Check(menu, MDS_CMD_SCREEN_CAPTURE_MODE_2, mode == ScreenCaptureMode::CropFourByThree);
    Check(menu, MDS_CMD_SCREEN_CAPTURE_MODE_3,
          mode != ScreenCaptureMode::Disabled && mode != ScreenCaptureMode::FullFrame &&
              mode != ScreenCaptureMode::CropFourByThree);
}

inline void CheckPhysicsMode(HMENU menu, int mode) {
    Check(menu, MDS_CMD_PHYSICS_ON_OFF, mode == 2);
    Check(menu, MDS_CMD_PHYSICS_ALWAYS, mode == 1);
    Check(menu, MDS_CMD_PHYSICS_TRACE, mode > 2);
    Check(menu, MDS_CMD_PHYSICS_DISABLED, mode == 0);
}

inline void EnableModelEditing(HMENU menu, bool enabled) {
    constexpr UINT commands[] = {
        MDS_CMD_EDGE_THICKNESS,
        MDS_CMD_SELECT_ALL_BONE_FRAMES,
        MDS_CMD_SELECT_ALL_MORPH_FRAMES,
        MDS_CMD_SELECT_ALL_DISPLAY_FRAMES,
        MDS_CMD_LOAD_POSE,
        MDS_CMD_SAVE_POSE,
        MDS_CMD_CENTER_POSITION_BIAS,
        MDS_CMD_DELETE_UNUSED_FRAMES,
        MDS_CMD_MULTIPLY_BONE_FRAMES,
        MDS_CMD_MULTIPLY_MORPH_FRAMES,
    };
    const UINT state = enabled ? MF_ENABLED : MF_GRAYED;
    for (UINT id : commands)
        EnableMenuItem(menu, id, state);
    for (UINT id = MDS_CMD_LOAD_LIP_SYNC; id <= MDS_CMD_DELETE_EYEBROW_FRAMES; ++id)
        EnableMenuItem(menu, id, state);
    for (UINT id = MDS_CMD_SELECT_PHYSICS_BONES; id <= MDS_CMD_TOGGLE_FRAME_PHYSICS; ++id)
        EnableMenuItem(menu, id, state);
}

} // namespace mikudancestudio::menu
