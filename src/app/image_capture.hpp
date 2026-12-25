#pragma once

namespace mikudancestudio {
class MMDApp;

bool StartImageCapture(MMDApp& app, const wchar_t* path);
void CancelImageCapture(MMDApp& app, bool deviceLost = false);
void AdvanceImageCapture(MMDApp& app);

} // namespace mikudancestudio
