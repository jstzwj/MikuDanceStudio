#pragma once

#include <Windows.h>

namespace mikudancestudio {
class MMDApp;

int ReadPlaybackFrame(HWND window, int control);
void FinishPlaybackRange(MMDApp& app);

} // namespace mikudancestudio
