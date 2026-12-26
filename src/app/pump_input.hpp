#pragma once

#include <Windows.h>
#include <cstdint>
#include "mikudancestudio/keyboard_state.hpp"

namespace mikudancestudio {
class MMDApp;

#if defined(_M_X64)
using ViewportDragScalar = float;
#else
using ViewportDragScalar = double; // x87 retains intermediate precision until the store.
#endif

// Focus is sampled before the panel traversal. SetFocus and synchronous
// commands may change live focus; later keys still consume this snapshot.
struct KeyboardInputContext {
    HWND focus{};
    bool focusNotInPanelEdit{};

    bool AllowsMainWindowCommands(const MMDApp& app) const;
    bool HasFocus(const MMDApp& app) const;
    bool AllowsShortcuts(const MMDApp& app) const;
};

void PollFrameInput(MMDApp* app);
void ConsumeFrameInput(MMDApp* app);
void UpdateViewportDrag(MMDApp* app);
void UpdateBoneTools(MMDApp* app);
void DragPhysicsAxis(MMDApp* app, int axis, bool rotation);
void ConsumeKeyboardInput(MMDApp* app);
void ConsumeKeyboardInput(MMDApp* app, const KeyboardInputContext& input);
bool PumpPanelFocusChain(MMDApp* app, HWND focus);
void PumpInterpolationToggle(MMDApp* app, const KeyboardInputContext& input);
void PumpDeleteRebuild(MMDApp* app, const KeyboardInputContext& input);
void PumpTabCycle(MMDApp* app, const KeyboardInputContext& input);
void PumpFullscreenKeys(MMDApp* app, const KeyboardInputContext& input);
void PumpGlobalEnterRegister(MMDApp* app, const KeyboardInputContext& input);
void PumpEscStop(MMDApp* app, const KeyboardInputContext& input);
bool ViewportInputEnabled(const MMDApp& app);
bool IsEditingCameraFollowTarget(const MMDApp& app);
void SetCameraFollowHintHighlighted(MMDApp* app, bool highlighted);
void SetClientCursorPosition(HWND window, POINT point);
void ConsumeArrowKeyNavigation(MMDApp* app, const KeyboardInputContext& input);
void ConsumeNumpadViewPresets(MMDApp* app, const KeyboardInputContext& input);
void ConsumeRightButtonDrag(MMDApp* app);
void ConsumeMiddleButtonPan(MMDApp* app);
enum class PanSource {
    MiddleButton,
    Toolbar
};
void PanViewport(MMDApp* app, PanSource source);
ViewportDragScalar PositionDragStep(const MMDApp& app);

void FineShadowModeNotice(MMDApp* app);
void RefreshAfterFrameApply(MMDApp* app);
} // namespace mikudancestudio
