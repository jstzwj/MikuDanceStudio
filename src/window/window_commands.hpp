#pragma once

#include <Windows.h>
#include <cstdint>

namespace mikudancestudio {

class MMDApp;

void CmdFileMenu(MMDApp* app, HWND window, std::uint16_t id);
void CmdViewMenu(MMDApp* app, HWND window, std::uint16_t id);

// A control can consume a command without changing state. Only unrecognized
// IDs are eligible for combo box notifications.
bool HandleFrameEditControl(MMDApp* app, HWND window, std::uint16_t id);
bool HandlePanelControl(MMDApp* app, HWND window, std::uint16_t id);
bool HandlePanelVisibilityCommand(MMDApp& app, std::uint16_t id);
bool HandleFrameRegisterControl(MMDApp* app, HWND window, std::uint16_t id);
bool HandleViewportCommand(MMDApp& app, HWND window, std::uint16_t id);

void JumpToFrame(MMDApp& app, int frame);
void GoToEnteredFrame(MMDApp& app, HWND window);
void SetPhysicsFloor(MMDApp& app, bool enabled);
void ToggleInformation(MMDApp& app);
void ToggleCoordinateAxis(MMDApp& app);
void ToggleLowPower(MMDApp& app, HWND checkboxOwner);

} // namespace mikudancestudio
