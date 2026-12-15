#pragma once

#include <Windows.h>
#include <cstdint>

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
};

void PollFrameInput(MMDApp* app);
void ConsumeFrameInput(MMDApp* app);
void UpdateViewportDrag(MMDApp* app);
void UpdateBoneTools(MMDApp* app);
void DragPhysicsAxis(MMDApp* app, int axis, bool rotation);
void ConsumeKeyboardInput(MMDApp* app);
void ConsumeKeyboardInput(MMDApp* app, const KeyboardInputContext& input);
bool PumpPanelFocusChain(MMDApp* app, HWND focus);
void PumpInterpolationToggle(MMDApp* app, HWND focus, bool focusNotInPanelEdit);
void PumpDeleteRebuild(MMDApp* app, HWND focus, bool focusNotInPanelEdit);
void PumpTabCycle(MMDApp* app, HWND focus, bool focusNotInPanelEdit);
void PumpFullscreenKeys(MMDApp* app, HWND focus, bool focusNotInPanelEdit);
void PumpGlobalEnterRegister(MMDApp* app, HWND focus, bool focusNotInPanelEdit);
void PumpModelEnterRegister(MMDApp* app);
void PumpEscStop(MMDApp* app, bool focusNotInPanelEdit);
bool ViewportInputEnabled(const MMDApp& app);
bool IsEditingCameraFollowTarget(const MMDApp& app);
void SetCameraFollowHintHighlighted(MMDApp* app, bool highlighted);
void SetClientCursorPosition(HWND window, POINT point);
void ConsumeArrowKeyNavigation(MMDApp* app, const KeyboardInputContext& input);
void ConsumeNumpadViewPresets(MMDApp* app, const KeyboardInputContext& input);
void ConsumeRightButtonDrag(MMDApp* app);
void ConsumeMiddleButtonPan(MMDApp* app);
enum class PanSource { MiddleButton, Toolbar };
void PanViewport(MMDApp* app, PanSource source);
ViewportDragScalar PositionDragStep(const MMDApp& app);

void FineShadowModeNotice(MMDApp* app);
void RefreshAfterFrameApply(MMDApp* app);
} // namespace mikudancestudio
