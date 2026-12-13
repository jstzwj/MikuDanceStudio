#pragma once

#include "mikudancestudio/panel_controls.hpp"

namespace mikudancestudio {
class MMDApp;

namespace editor {
enum class HistorySource {
    Button,
    Shortcut
};
void ApplyHistory(MMDApp& app, HWND window, int command, HistorySource source);

inline void EnableUndo(HWND window) {
    EnableWindow(GetDlgItem(window, panel::kUndoButton), TRUE);
    EnableWindow(GetDlgItem(window, panel::kRedoButton), FALSE);
}
} // namespace editor
} // namespace mikudancestudio
