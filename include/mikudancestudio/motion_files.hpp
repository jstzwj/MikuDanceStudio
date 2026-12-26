#pragma once

namespace mikudancestudio {
class MMDApp;

bool LoadVpdFile(MMDApp& app, const wchar_t* path);
bool SaveVpdFile(MMDApp& app, const wchar_t* path);
int LoadVmdMotion(MMDApp& app, const wchar_t* path);
void SaveVmdFile(MMDApp& app, const wchar_t* path);
void LoadVsqFile(MMDApp& app, const wchar_t* path);

} // namespace mikudancestudio
