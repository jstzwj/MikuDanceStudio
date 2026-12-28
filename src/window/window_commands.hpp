#pragma once

#include <Windows.h>
#include <cstdint>
#include "mikudancestudio/ported_funcs.hpp"

namespace mikudancestudio {

class MMDApp;

// A recognized command consumes the message even when the active mode prevents an edit.
bool HandleFrameMenu(MMDApp& app, std::uint16_t id);
bool CmdFileMenu(MMDApp* app, HWND window, std::uint16_t id);
bool CmdViewMenu(MMDApp* app, HWND window, std::uint16_t id);
bool HandleFrameEditControl(MMDApp* app, HWND window, std::uint16_t id);
bool HandlePanelControl(MMDApp* app, HWND window, std::uint16_t id);
bool HandlePanelVisibilityCommand(MMDApp& app, std::uint16_t id);
bool HandleFrameRegisterControl(MMDApp* app, HWND window, std::uint16_t id);
bool HandleViewportCommand(MMDApp& app, HWND window, std::uint16_t id);

inline void RefreshFrameSelection(MMDApp& app) {
    PanelPaint(&app);
    SelectionReeval(&app);
}

void SetBoneSelectionMode(MMDApp& app, bool enabled);
void ToggleCameraTracking(MMDApp& app);
void ChangeCameraReference(MMDApp& app, int id);
void JumpNextKeyframe(MMDApp* app);
void JumpPrevKeyframe(MMDApp* app);
void JumpToFrame(MMDApp& app, int frame);
void GoToEnteredFrame(MMDApp& app, HWND window);
void SetPhysicsFloor(MMDApp& app, bool enabled);
void ToggleInformation(MMDApp& app);
void ToggleCoordinateAxis(MMDApp& app);
void ToggleModelTransparency(MMDApp& app);
void ToggleLowPower(MMDApp& app, HWND checkboxOwner);

} // namespace mikudancestudio
