#pragma once

namespace mikudancestudio {

class MMDApp;

void TraceOperationInput(MMDApp* app, const char* phase);
bool LineCaptureSwitchReady();
void ActivateRefreshedVbCapture();
void HoldPresentCaptureFence();

} // namespace mikudancestudio
