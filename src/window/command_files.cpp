#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "file_dialog.hpp"

#include <algorithm>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/motion_files.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/ported_funcs.hpp"

namespace mikudancestudio::files {
namespace {
template <class Key> bool HasSelectedFrame(const Key* keys, std::size_t count) {
    return keys &&
           std::any_of(keys, keys + count, [](const Key& key) { return key.allocated != 0; });
}

template <class Key> bool HasSelectedGlobalFrame(const Key* keys) {
    return keys && std::any_of(keys, keys + mdl::kTimelineKeyCapacity,
                               [](const Key& key) { return key.selected != 0; });
}

bool CanSaveMotion(MMDApp& app) {
    if (app.CameraMode())
        return HasSelectedGlobalFrame(app.CameraKeys()) ||
               HasSelectedGlobalFrame(app.LightKeys()) || HasSelectedGlobalFrame(app.ShadowKeys());

    const auto* model = app.SelectedModel();
    return model && (HasSelectedFrame(model->boneKeys, mdl::kBoneKeyCapacity) ||
                     HasSelectedFrame(model->morphKeys, mdl::kMorphKeyCapacity) ||
                     HasSelectedFrame(model->displayKeys, mdl::kDisplayKeyCapacity));
}
} // namespace

bool ConfirmClose(MMDApp& app) {
    const bool enhanced = app.EnhancedModelDirty() != 0;
    if (!enhanced && !app.SceneModified())
        return true;

    constexpr UINT flags = MB_OKCANCEL | MB_TOPMOST;
    if (app.EnglishUI()) {
        const char* message =
            enhanced ? "There is a enhanced model not preserved by 'save enhanced model'.\n\n"
                       "Do you realy quit?"
                     : "There is a change point not preserved.\n\nDo you realy quit?";
        return MessageBoxA(app.MainWindow(), message, "quit", flags) == IDOK;
    }
    const wchar_t* message =
        enhanced
            ? L"'拡張モデル保存'していない拡張編集したモデルがあります\n\n終了してよろしいですか？"
            : L"保存していない変更点があります\n\n終了してよろしいですか？";
    return JapaneseMessage(app, message, L"終了", flags) == IDOK;
}

bool ConfirmOpenProject(MMDApp& app, bool topmost) {
    if (!app.SceneModified())
        return true;
    const UINT flags = MB_OKCANCEL | (topmost ? MB_TOPMOST : 0);
    if (app.EnglishUI())
        return MessageBoxA(app.MainWindow(),
                           "There is a change point not preserved.\n\nAre you OK?",
                           "open file data", flags) == IDOK;
    return JapaneseMessage(app,
                           L"保存していない変更点があります\n\nこのままロードしてよろしいですか？",
                           L"ファイルを開く", flags) == IDOK;
}

void NewProject(MMDApp& app) {
    app.state.enterKeyState = 1;
    const UINT flags = MB_OKCANCEL | MB_TOPMOST;
    const int result =
        app.EnglishUI()
            ? MessageBoxA(app.MainWindow(), "The existing state will be annulled.\n\nAre you OK?",
                          "new", flags)
            : JapaneseMessage(app, L"現在の状態は破棄されます\n\nよろしいですか？", L"新規作成",
                              flags);
    if (result == IDOK)
        ResetAppState(&app);
}

void OpenProject(MMDApp& app) {
    app.state.enterKeyState = 1;
    if (ConfirmOpenProject(app, true))
        Open(app, Type::Project);
}

void SaveProject(MMDApp& app) {
    app.LetterKeyState(LetterKey::S) = 1;
    if (*app.EnvFileName())
        SaveSceneFile(app);
    else
        SaveProjectAs(app);
}

void SaveProjectAs(MMDApp& app) {
    app.LetterKeyState(LetterKey::A) = 1;
    app.state.enterKeyState = 1;
    Path path;
    if (ChooseOutput(app, Output::Project, path)) {
        wcscpy_s(app.state.envFileName, path);
        SaveSceneFile(app);
    }
}

void SavePose(MMDApp& app) {
    if (app.CameraMode())
        return;
    const auto* model = app.SelectedModel();
    const bool selected = model && model->boneSelection &&
                          std::any_of(model->boneSelection, model->boneSelection + model->boneCount,
                                      [](unsigned char value) { return value != 0; });
    app.state.enterKeyState = 1;
    if (!selected) {
        if (app.EnglishUI())
            MessageBoxA(app.MainWindow(),
                        "Pose data will be saved only selected bone.\nPlease select bone.",
                        "save pose data", MB_TOPMOST);
        else
            JapaneseMessage(app,
                            L"ポーズデータは選択されたボーンのみがセーブされます\n"
                            L"ボーンの一部、もしくは全てを選択してください",
                            L"ポーズデータ保存", MB_TOPMOST);
        return;
    }
    Path path;
    if (ChooseOutput(app, Output::Pose, path))
        SaveVpdFile(app, path);
}

void SaveMotion(MMDApp& app) {
    app.LetterKeyState(LetterKey::L) = 1;
    app.state.enterKeyState = 1;
    if (!CanSaveMotion(app)) {
        if (app.EnglishUI())
            MessageBoxA(
                app.MainWindow(),
                "Motion data will be saved only selected frame point.\nPlease select frame point.",
                "save motion data", MB_TOPMOST);
        else
            JapaneseMessage(app,
                            L"モーションデータは選択されたフレームポイントがセーブされます\n"
                            L"フレームの一部、もしくは全てを選択してください",
                            L"モーションデータ保存", MB_TOPMOST);
        return;
    }
    Path path;
    if (ChooseOutput(app, Output::Motion, path))
        SaveVmdFile(app, path);
}
} // namespace mikudancestudio::files
