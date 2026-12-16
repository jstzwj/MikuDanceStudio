#pragma once

#include <Windows.h>
#include <cstdint>

namespace mikudancestudio {

class MMDApp;

void JumpToFrame(MMDApp& app, int frame);
void GoToEnteredFrame(MMDApp& app, HWND window);

} // namespace mikudancestudio
