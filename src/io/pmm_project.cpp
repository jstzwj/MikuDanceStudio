#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <cstdio>
#include <cwchar>
#include <fcntl.h>
#include <optional>
#include <share.h>
#include <string_view>
#include <sys/stat.h>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/mme_bridge.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "../window/file_dialog.hpp"
#include "pmm_io_common.hpp"

namespace mikudancestudio {
namespace pmm_io {

ProjectFile::ProjectFile(const wchar_t* path, int flags)
    : error_(_wsopen_s(&fd_, path, flags | _O_BINARY, _SH_DENYNO, _S_IWRITE)) {
}

void ProjectFile::Close() {
    if (fd_ != -1) {
        _close(fd_);
        fd_ = -1;
    }
}

void SetProjectTitle(MMDApp& app) {
    constexpr wchar_t format[] = L"MikuDanceStudio [%s]";
    wchar_t title[_countof(app.state.envFileName) + _countof(format)];
    swprintf_s(title, format, app.EnvFileName());
    SetWindowTextW(app.MainWindow(), title);
}

} // namespace pmm_io

namespace {
void SetProjectDirectory(PathResolutionWorkspace& paths, std::wstring_view path) {
    const auto userFile = path.find(L"UserFile");
    if (userFile != path.npos)
        path = path.substr(0, userFile);
    else if (!path.empty() && path.back() != L'\\')
        path = {};
    if (path.empty())
        paths.projectDirectory[0] = L'\0';
    else
        wcsncpy_s(paths.projectDirectory, path.data(), path.size());
}

void OpenError(MMDApp& app, const char* english, const wchar_t* japanese) {
    if (app.EnglishUI())
        MessageBoxA(app.MainWindow(), english, "open file", MB_OK);
    else
        files::JapaneseMessage(app, japanese, L"ファイル読込", MB_OK);
}

enum class Operation {
    Open,
    Save
};

void FileError(MMDApp& app, Operation operation, int error) {
    const bool saving = operation == Operation::Save;
    if (app.EnglishUI()) {
        char message[64];
        sprintf_s(message, saving ? "Cannot save file:%d" : "Cannot open file:%d", error);
        MessageBoxA(app.MainWindow(), message, saving ? "save file" : "open file", MB_OK);
    } else {
        wchar_t message[64];
        swprintf_s(message,
                   saving ? L"ファイルが保存できません:%d" : L"ファイルが読み込めません:%d", error);
        files::JapaneseMessage(app, message, saving ? L"ファイル保存" : L"ファイル読込", MB_OK);
    }
}

std::optional<pmm_io::PmmStream> ReadVersion(MMDApp& app, int fd) {
    constexpr std::string_view signature = "Polygon Movie maker";
    char header[pmm_io::kHeaderSize + 1]{};
    const int count = _read(fd, header, pmm_io::kHeaderSize);
    const auto start = std::string_view(header).find(signature);
    if (start == signature.npos) {
        OpenError(app, "This isn't the data for Polygon Movie Maker!",
                  L"このファイルはPolygon Movie Maker用ファイルではありません");
        return std::nullopt;
    }

    // MMD skips one separator byte and compares all five bytes, including the NUL.
    const auto offset = start + signature.size() + 1;
    if (count == pmm_io::kHeaderSize && offset + 5 <= pmm_io::kHeaderSize) {
        const std::string_view version(header + offset, 5);
        if (version == std::string_view("0001", 5))
            return pmm_io::PmmStream::V1;
        if (version == std::string_view("0002", 5))
            return pmm_io::PmmStream::V2;
    }
    OpenError(app, "Cannot read this version of pmm!", L"このバージョンのpmmファイルは読めません");
    return std::nullopt;
}
} // namespace

void InitializeProjectPaths(MMDApp& app) {
    auto& paths = app.PathWorkspace();
    wcscpy_s(paths.executableDirectory, app.ExeDir());
    SetProjectDirectory(paths, paths.executableDirectory);
}

void LoadSceneFile(MMDApp& app) {
    app.SceneModified() = 0;
    pmm_io::ProjectFile file(app.EnvFileName(), _O_RDONLY);
    if (file.Error()) {
        FileError(app, Operation::Open, file.Error());
        return;
    }

    app.WindowLayoutReady() = 0;
    SetProjectDirectory(app.PathWorkspace(), app.EnvFileName());
    const auto version = ReadVersion(app, file.Descriptor());
    if (!version)
        return;

    const auto result = *version == pmm_io::PmmStream::V1 ? pmm_io::LoadSceneV1(app, file)
                                                          : pmm_io::LoadSceneV2(app, file);
    if (result != pmm_io::SceneReadResult::Loaded) {
        pmm_io::ResetFailedScene(app, result);
        return;
    }
    mme::NotifyPmmLoaded(&app);
    pmm_io::RefreshLoadedScene(app, *version);
}

void SaveSceneFile(MMDApp& app) {
    if (app.EnvFileName()[0] == L'\\') {
        if (app.EnglishUI())
            MessageBoxA(app.MainWindow(), "Cannot open save file", "save", MB_OK);
        else
            files::JapaneseMessage(app, L"そのフォルダにはセーブできません", L"save", MB_OK);
        return;
    }

    app.SceneModified() = 0;
    pmm_io::ProjectFile file(app.EnvFileName(), _O_WRONLY | _O_CREAT | _O_TRUNC);
    if (file.Error()) {
        FileError(app, Operation::Save, file.Error());
        return;
    }

    app.WindowLayoutReady() = 0;
    pmm_io::WriteSceneV2(app, file.Descriptor());
    file.Close();
    pmm_io::SetProjectTitle(app);
    MessageBeep(MB_ICONASTERISK);
    app.WindowLayoutReady() = 1;
    mme::NotifyPmmSaved(&app);
}

} // namespace mikudancestudio
