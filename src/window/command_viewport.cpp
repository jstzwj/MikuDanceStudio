#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "window_commands.hpp"

#include <cstdlib>

#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/menu_commands.h"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "mikudancestudio/ported_funcs.hpp"

namespace mikudancestudio {

void JumpToFrame(MMDApp& app, int frame) {
    app.CurrentFrame() = frame;
    RefreshAfterFrameApply(&app);
    PostViewRefresh(&app);
    SetDlgItemInt(app.MainWindow(), panel::kCurrentFrameEdit, app.CurrentFrame(), TRUE);
}

void GoToEnteredFrame(MMDApp& app, HWND window) {
    char text[10]{};
    GetDlgItemTextA(window, panel::kGotoFrameEdit, text, sizeof text);
    const int frame = std::atoi(text);
    JumpToFrame(app, frame < 0 ? 0 : frame);
}

} // namespace mikudancestudio
