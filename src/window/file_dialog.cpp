#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "file_dialog.hpp"

#include <Windows.h>
#include <commdlg.h>
#include <cwchar>
#include <initializer_list>

#include "mikudancestudio/accessory_file_filters.hpp"
#include "mikudancestudio/charset_conv.hpp"
#include "mikudancestudio/menu_commands.h"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model_file_filter.hpp"

namespace mikudancestudio::files {
namespace {
#define MDS_BACKGROUND_PICTURE_FILTER_TYPES                                                        \
    L"*.bmp;*.jpg;*.png;*.tga;*.dds;*.dib;*.pfm;*.hdr\0"                                           \
    L"Bmp files(*.bmp)\0*.bmp\0"                                                                   \
    L"Jpeg files(*.jpg)\0*.jpg\0"                                                                  \
    L"Png files(*.png)\0*.png\0"                                                                   \
    L"Tga files(*.tga)\0*.tga\0"                                                                   \
    L"Dds files(*.dds)\0*.dds\0"                                                                   \
    L"DIB files(*.dib)\0*.dib\0"                                                                   \
    L"pfm files(*.pfm)\0*.pfm\0"                                                                   \
    L"HDR files(*.hdr)\0*.hdr\0"                                                                   \
    L"All Files(*.*)\0*.*\0"
constexpr wchar_t kBackgroundPictureFilterEn[] =
    L"All Picture files\0" MDS_BACKGROUND_PICTURE_FILTER_TYPES;
constexpr wchar_t kBackgroundPictureFilterJp[] =
    L"全ての対応フォーマット\0" MDS_BACKGROUND_PICTURE_FILTER_TYPES;
#undef MDS_BACKGROUND_PICTURE_FILTER_TYPES
#define MDS_PICTURE_FILTER_PATTERNS                                                                \
    L"*.bmp;*.jpg;*.png;*.dds;*.dib;*.pfm;*.hdr\0"                                                 \
    L"Bmp files(*.bmp)\0*.bmp\0"                                                                   \
    L"Jpeg files(*.jpg)\0*.jpg\0"                                                                  \
    L"Png files(*.png)\0*.png\0"                                                                   \
    L"Dds files(*.dds)\0*.dds\0"                                                                   \
    L"DIB files(*.dib)\0*.dib\0"                                                                   \
    L"pfm files(*.pfm)\0*.pfm\0"                                                                   \
    L"HDR files(*.hdr)\0*.hdr\0"                                                                   \
    L"All Files(*.*)\0*.*\0"
constexpr wchar_t kFilterPicEn[] = L"All picture format\0" MDS_PICTURE_FILTER_PATTERNS;
constexpr wchar_t kFilterPicJp[] = L"全ての対応フォーマット"
                                   L"\0" MDS_PICTURE_FILTER_PATTERNS;
#undef MDS_PICTURE_FILTER_PATTERNS
constexpr wchar_t kProjectFilter[] = L"PolygonMovieMaker files(*.pmm)\0*.pmm\0"
                                     L"All Files(*.*)\0*.*\0";
constexpr wchar_t kMotionFilter[] = L"Vocaloid Motion Data files(*.vmd)\0*.vmd\0"
                                    L"All Files(*.*)\0*.*\0";
constexpr wchar_t kPoseFilter[] = L"Vocaloid Pose Data files(*.vpd)\0*.vpd\0"
                                  L"All Files(*.*)\0*.*\0";

using Directory = wchar_t[1000];
struct Folder {
    const wchar_t* initial;
    Directory* previous;
};

Folder FolderFor(MMDApp& app, Type type) {
    auto& state = app.state;
    switch (type) {
    case Type::Model:
        return {L"UserFile\\Model", &state.dirModel};
    case Type::Accessory:
        return {L"UserFile\\Accessory", &state.dirAccs};
    case Type::Pose:
        return {L"UserFile\\Pose", &state.dirPose};
    case Type::Motion:
        return {L"UserFile\\Motion", &state.dirMotion};
    case Type::Wave:
        return {L"UserFile\\Wave", &state.dirWave};
    case Type::Video:
    case Type::Picture:
        return {L"UserFile\\BackGround", &state.dirBg};
    case Type::LipSync:
        return {L"UserFile\\Vsq", nullptr};
    case Type::OpenNI:
        return {L"UserFile", nullptr};
    case Type::Project:
        return {L"UserFile", &state.dirUser};
    }
    return {};
}

bool UsePreviousFolder(MMDApp& app) {
    return (GetMenuState(GetMenu(app.MainWindow()), MDS_CMD_TOGGLE_PREVIOUS_FOLDER, MF_BYCOMMAND) &
            MF_CHECKED) != 0;
}

struct Dialog {
    const wchar_t* filter;
    const wchar_t* extension;
    const wchar_t* title;
};

Dialog InputDialog(Type type, bool english) {
    switch (type) {
    case Type::Project:
        return {kProjectFilter, L"pmm", english ? L"open file data" : L"ファイルを開く"};
    case Type::Model:
        return {kModelFileFilter, L"pmd;pmx", english ? L"load model" : L"ファイルを開く"};
    case Type::Accessory:
        return {english ? kAccessoryFilterEn : kAccessoryFilterJp, L"x",
                english ? L"open file" : L"ファイルを開く"};
    case Type::Pose:
        return {kPoseFilter, L"vpd", english ? L"load pose data" : L"ポーズデータ読込"};
    case Type::Motion:
        return {kMotionFilter, L"vmd", english ? L"load motion data" : L"モーションデータ読込"};
    case Type::Wave:
        return {L"Wave files(*.wav)\0*.wav\0All Files(*.*)\0*.*\0", L"wav",
                english ? L"open WAVE File" : L"WAVE Fileを開く"};
    case Type::Video:
        return {L"avi files(*.avi)\0*.avi\0All Files(*.*)\0*.*\0", L"avi",
                english ? L"load AVI file" : L"AVIデータ読込"};
    case Type::Picture:
        return {english ? kBackgroundPictureFilterEn : kBackgroundPictureFilterJp, L"bmp",
                english ? L"load picture data" : L"背景画像データ読込"};
    case Type::LipSync:
        return {L"vsq files(*.vsq)\0*.vsq\0All Files(*.*)\0*.*\0", L"vsq",
                english ? L"load vsq data" : L"vsqデータ読込"};
    case Type::OpenNI:
        return {L"oni files(*.oni)\0*.oni\0All Files(*.*)\0*.*\0", L"oni",
                english ? L"open file data" : L"ファイルを開く"};
    }
    return {};
}

enum class Mode {
    Open,
    Save
};
bool ShowDialog(MMDApp& app, const Dialog& dialog, Type folderType, Path& path, Mode mode,
                bool requestTitle = true) {
    const auto folder = FolderFor(app, folderType);
    const bool save = mode == Mode::Save;
    Path fileTitle{};
    path[0] = L'\0';
    OPENFILENAMEW ofn{};
#if defined(_M_IX86)
    ofn.lStructSize = OPENFILENAME_SIZE_VERSION_400;
#else
    ofn.lStructSize = sizeof ofn;
#endif
    ofn.hwndOwner = !save && app.FloatingWindow() ? app.FloatingWindow() : app.MainWindow();
    ofn.lpstrFilter = dialog.filter;
    ofn.nFilterIndex = save ? 1 : 0;
    ofn.lpstrFile = path;
    ofn.nMaxFile = _countof(path);
    ofn.Flags = save ? OFN_OVERWRITEPROMPT | OFN_HIDEREADONLY : OFN_FILEMUSTEXIST;
    ofn.lpstrInitialDir =
        folder.previous && UsePreviousFolder(app) ? *folder.previous : folder.initial;
    ofn.lpstrDefExt = dialog.extension;
    ofn.lpstrFileTitle = requestTitle ? fileTitle : nullptr;
    ofn.nMaxFileTitle = _countof(fileTitle);
    ofn.lpstrTitle = dialog.title;
    return (save ? GetSaveFileNameW(&ofn) : GetOpenFileNameW(&ofn)) != FALSE;
}

bool Locate(MMDApp& app, Type type, Path& path) {
    SetCurrentDirectoryW(app.ExeDir());
    auto dialog = InputDialog(type, app.EnglishUI() != 0);
    if (type == Type::Accessory && app.EnglishUI())
        dialog.filter = kMissingAccessoryFilterEn;
    if (!ShowDialog(app, dialog, type, path, Mode::Open))
        return false;
    RememberFolder(app, type, path);
    return true;
}
} // namespace

// MMD passes CP932 bytes to MessageBoxA even on systems with a different ANSI code page.
int JapaneseMessage(MMDApp& app, const wchar_t* message, const wchar_t* caption, unsigned flags) {
    char text[512]{}, title[128]{};
    WideToSjis(app.Renderer(), text, message, sizeof text);
    WideToSjis(app.Renderer(), title, caption, sizeof title);
    return MessageBoxA(app.MainWindow(), text, title, flags);
}

void InitializeFolders(MMDApp& app) {
    for (Type type : {Type::Model, Type::Accessory, Type::Picture, Type::Wave, Type::Pose,
                      Type::Motion, Type::Project}) {
        const auto folder = FolderFor(app, type);
        wcscpy_s(*folder.previous, folder.initial);
    }
}

void RememberFolder(MMDApp& app, Type type, const wchar_t* path, FolderPolicy policy) {
    const auto folder = FolderFor(app, type);
    if (!folder.previous || policy == FolderPolicy::Keep)
        return;
    if (policy == FolderPolicy::FollowMenu && !UsePreviousFolder(app))
        return;

    // Startup extracts the directory locally, before the previous-folder menu is initialized.
    auto& directory =
        policy == FolderPolicy::Startup ? *folder.previous : app.PathWorkspace().selectedDirectory;
    wcscpy_s(directory, path);
    auto* separator = std::wcsrchr(directory, L'\\');
    if (separator)
        *separator = L'\0';
    else
        directory[0] = L'\0';
    if (policy != FolderPolicy::Startup)
        wcscpy_s(*folder.previous, directory);
}

bool ChooseInput(MMDApp& app, Type type, Path& path) {
    SetCurrentDirectoryW(app.ExeDir());
    if (type == Type::Model || type == Type::LipSync)
        app.state.enterKeyState = 1;
    return ShowDialog(app, InputDialog(type, app.EnglishUI() != 0), type, path, Mode::Open,
                      type != Type::Model);
}

bool LocateModel(MMDApp& app, Path& path) {
    return Locate(app, Type::Model, path);
}

bool LocateAccessory(MMDApp& app, Path& path) {
    return Locate(app, Type::Accessory, path);
}

bool ChooseOutput(MMDApp& app, Output output, Path& path) {
    SetCurrentDirectoryW(app.ExeDir());
    const bool english = app.EnglishUI() != 0;
    auto save = [&](Type folder, const Dialog& dialog) {
        if (!ShowDialog(app, dialog, folder, path, Mode::Save))
            return false;
        RememberFolder(app, folder, path);
        return true;
    };
    switch (output) {
    case Output::Project:
        return save(Type::Project,
                    {kProjectFilter, L"pmm", english ? L"save file" : L"ファイルを保存する"});
    case Output::Pose:
        return save(Type::Pose,
                    {kPoseFilter, L"vpd", english ? L"save pose data" : L"ポーズデータ保存"});
    case Output::Motion:
        return save(Type::Motion, {kMotionFilter, L"vmd",
                                   english ? L"save motion data" : L"モーションデータ保存"});
    case Output::Model:
        return save(Type::Model, {L"Polygon Model files(*.pmd)\0*.pmd\0All Files(*.*)\0*.*\0",
                                  L"pmd", english ? L"save enhanced model" : L"拡張モデル保存"});
    case Output::Video:
        return save(Type::Project, {L"AVI files(*.avi)\0*.avi\0All Files(*.*)\0*.*\0", L"avi",
                                    english ? L"output AVI file" : L"AVI出力"});
    case Output::Picture:
        return save(Type::Project, {english ? kFilterPicEn : kFilterPicJp, L"bmp",
                                    english ? L"render to picture file" : L"画像ファイル出力"});
    }
    return false;
}
} // namespace mikudancestudio::files
