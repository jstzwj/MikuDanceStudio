#pragma once

namespace mikudancestudio {
class MMDApp;

namespace files {
using Path = wchar_t[256];

enum class Type {
    Project,
    Model,
    Accessory,
    Pose,
    Motion,
    Wave,
    Video,
    Picture,
    LipSync,
    OpenNI
};
enum class Output {
    Project,
    Model,
    Pose,
    Motion,
    Video,
    Picture
};

enum class FolderPolicy {
    FollowMenu,
    Startup,
    Keep
};

void InitializeFolders(MMDApp& app);
void RememberFolder(MMDApp& app, Type type, const wchar_t* path,
                    FolderPolicy policy = FolderPolicy::FollowMenu);

bool ChooseInput(MMDApp& app, Type type, Path& path);
bool ChooseOutput(MMDApp& app, Output output, Path& path);
bool LocateModel(MMDApp& app, Path& path);
bool LocateAccessory(MMDApp& app, Path& path);

int JapaneseMessage(MMDApp& app, const wchar_t* message, const wchar_t* caption, unsigned flags);
void NewProject(MMDApp& app);
void OpenProject(MMDApp& app);
void SaveProject(MMDApp& app);
void SaveProjectAs(MMDApp& app);
bool ConfirmClose(MMDApp& app);
void SavePose(MMDApp& app);
void SaveMotion(MMDApp& app);

bool ConfirmOpenProject(MMDApp& app, bool topmost);
void Open(MMDApp& app, Type type);
void OpenStartupFile(MMDApp& app);
} // namespace files
} // namespace mikudancestudio
