#pragma once

#include "mikudancestudio/menu_commands.h"
#include "mikudancestudio/mmd_app.hpp"

namespace mikudancestudio::editor {

void TogglePlayback(MMDApp& app);
int FindModelSlotByComboId(const MMDApp& app, int comboId);
bool SavePendingPose(mdl::ModelRecord& model, int frame);

inline void RefreshPasteAtFrameMenu(MMDApp& app) {
    const auto& copied = app.ClipboardCounts();
    const bool enabled = app.CameraMode() ? copied.accessories != 0 : copied.bones != 0;
    EnableMenuItem(GetMenu(app.MainWindow()), MDS_CMD_PASTE_AT_DIFFERENT_FRAME,
                   enabled ? MF_ENABLED : MF_GRAYED);
}

} // namespace mikudancestudio::editor
