#include "scene_fixture.hpp"
#include "../src/window/file_dialog.hpp"
#ifdef MDS_COMPARE_FILE_INPUT
#include "original_physics_module.hpp"
#include "reference_import.hpp"
#endif
#include <shellapi.h>
#include <shlobj.h>
#include <algorithm>
#include <tuple>
#include "mikudancestudio/menu_commands.h"
#include <commdlg.h>
#include <cwchar>
#include <delayimp.h>

namespace {
std::vector<std::wstring> fields;
bool saveDialog;
std::filesystem::path replacement;
int modelPromptButton;

struct DialogOptions {
    HWND owner;
    DWORD size, flags, index, capacity, titleCapacity;
    bool titleBuffer;
    std::wstring directory, title, extension, path;

    auto Values() const {
        return std::tie(owner, size, flags, index, capacity, titleCapacity, titleBuffer, directory,
                        title, extension, path);
    }
};
DialogOptions options{};
std::vector<std::wstring> prompts;
bool capturePrompts;
bool acceptChanges;

HDROP MakeDrop(std::initializer_list<const wchar_t*> files) {
    std::wstring paths;
    for (auto* path : files) {
        paths += path;
        paths.push_back(L'\0');
    }
    const auto bytes = (paths.size() + 1) * sizeof(wchar_t);
    auto memory = GlobalAlloc(GHND, sizeof(DROPFILES) + bytes);
    auto* data = static_cast<DROPFILES*>(GlobalLock(memory));
    Check(data != nullptr, "create file drop");
    data->pFiles = sizeof(DROPFILES);
    data->fWide = TRUE;
    std::memcpy(data + 1, paths.c_str(), bytes);
    GlobalUnlock(memory);
    return reinterpret_cast<HDROP>(memory);
}

BOOL CaptureDialog(OPENFILENAMEW* dialog, bool save) {
    options = {dialog->hwndOwner,
               dialog->lStructSize,
               dialog->Flags,
               dialog->nFilterIndex,
               dialog->nMaxFile,
               dialog->nMaxFileTitle,
               dialog->lpstrFileTitle != nullptr,
               dialog->lpstrInitialDir,
               dialog->lpstrTitle,
               dialog->lpstrDefExt,
               dialog->lpstrFile};
    saveDialog = save;
    fields.clear();
    for (const wchar_t* field = dialog->lpstrFilter; field && *field;
         field += std::wcslen(field) + 1)
        fields.emplace_back(field);
    if (replacement.empty())
        return FALSE;
    return wcscpy_s(dialog->lpstrFile, dialog->nMaxFile, replacement.c_str()) == 0;
}

void CheckAccessories(const wchar_t* label) {
    const std::vector<std::wstring> expected = {
        label,    L"*.x;*.vac",      L"x files(*.x)", L"*.x", L"vac files(*.vac)",
        L"*.vac", L"All Files(*.*)", L"*.*"};
    Check(!saveDialog && fields == expected, "accessory open dialog filter");
}

void CheckModelFilter() {
    const std::vector<std::wstring> expected = {L"All Model files(*.pmd,*.pmx)",
                                                L"*.pmd;*.pmx",
                                                L"Pmd files(*.pmd)",
                                                L"*.pmd",
                                                L"Pmx files(*.pmx)",
                                                L"*.pmx",
                                                L"All Files(*.*)",
                                                L"*.*"};
    Check(!saveDialog && fields == expected, "model open dialog filter");
}

void CheckFileCommand(WPARAM command, const wchar_t* label, const wchar_t* pattern, bool save) {
    fields.clear();
    CommandDispatch(nullptr, command);
    const std::vector<std::wstring> expected = {label, pattern, L"All Files(*.*)", L"*.*"};
    if (saveDialog != save || fields != expected)
        throw std::runtime_error("Incorrect file type list or dialog for command " +
                                 std::to_string(command));
}

void CheckBackgroundPictureFilter(bool english) {
    fields.clear();
    CommandDispatch(nullptr, MDS_CMD_LOAD_BACKGROUND_IMAGE);
    const std::vector<std::wstring> expected = {english ? L"All Picture files"
                                                        : L"全ての対応フォーマット",
                                                L"*.bmp;*.jpg;*.png;*.tga;*.dds;*.dib;*.pfm;*.hdr",
                                                L"Bmp files(*.bmp)",
                                                L"*.bmp",
                                                L"Jpeg files(*.jpg)",
                                                L"*.jpg",
                                                L"Png files(*.png)",
                                                L"*.png",
                                                L"Tga files(*.tga)",
                                                L"*.tga",
                                                L"Dds files(*.dds)",
                                                L"*.dds",
                                                L"DIB files(*.dib)",
                                                L"*.dib",
                                                L"pfm files(*.pfm)",
                                                L"*.pfm",
                                                L"HDR files(*.hdr)",
                                                L"*.hdr",
                                                L"All Files(*.*)",
                                                L"*.*"};
    Check(!saveDialog && fields == expected, "background picture open dialog filter");
}

void CheckCommands(Fixture& f) {
    f.app->CameraMode() = 0;
    auto& model = f.LoadModel(0, 1);
    f.app->SetSelectedModelSlot(0);
    model.boneSelection[0] = 1;
    model.boneKeys[0].allocated = 1;
    f.app->DirectSoundAvailable() = 1;
    f.app->SceneModified() = 0;
    for (bool english : {true, false}) {
        f.app->EnglishUI() = english;
        CheckFileCommand(MDS_CMD_OPEN_PROJECT, L"PolygonMovieMaker files(*.pmm)", L"*.pmm", false);
        CheckFileCommand(MDS_CMD_SAVE_PROJECT_AS, L"PolygonMovieMaker files(*.pmm)", L"*.pmm",
                         true);
        CheckFileCommand(MDS_CMD_LOAD_MOTION, L"Vocaloid Motion Data files(*.vmd)", L"*.vmd",
                         false);
        CheckFileCommand(MDS_CMD_SAVE_MOTION, L"Vocaloid Motion Data files(*.vmd)", L"*.vmd", true);
        CheckFileCommand(MDS_CMD_LOAD_POSE, L"Vocaloid Pose Data files(*.vpd)", L"*.vpd", false);
        CheckFileCommand(MDS_CMD_SAVE_POSE, L"Vocaloid Pose Data files(*.vpd)", L"*.vpd", true);
        CheckFileCommand(MDS_CMD_LOAD_WAVE, L"Wave files(*.wav)", L"*.wav", false);
        CheckBackgroundPictureFilter(english);

        fields.clear();
        CommandDispatch(nullptr, panel::kLoadModelButton);
        CheckModelFilter();

        fields.clear();
        CommandDispatch(nullptr, panel::kLoadAccessoryButton);
        CheckAccessories(english ? L"accessory files(*.x,*.vac)" : L"読込可能ファイル(*.x,*.vac)");

        CheckFileCommand(MDS_CMD_SAVE_ENHANCED_MODEL, L"Polygon Model files(*.pmd)", L"*.pmd",
                         true);
        CheckFileCommand(MDS_CMD_LOAD_ONI, L"oni files(*.oni)", L"*.oni", false);
        CheckFileCommand(MDS_CMD_LOAD_BACKGROUND_VIDEO, L"avi files(*.avi)", L"*.avi", false);
        CheckFileCommand(MDS_CMD_RENDER_VIDEO, L"AVI files(*.avi)", L"*.avi", true);
        CheckFileCommand(MDS_CMD_LOAD_LIP_SYNC, L"vsq files(*.vsq)", L"*.vsq", false);
    }
}

std::wstring WindowTitle(HWND window) {
    wchar_t title[512]{};
    GetWindowTextW(window, title, _countof(title));
    return title;
}

LRESULT CALLBACK ObserveLayout(HWND window, UINT message, WPARAM w, LPARAM l, UINT_PTR,
                               DWORD_PTR data) {
    if (message == WM_WINDOWPOSCHANGING) {
        auto* moves = reinterpret_cast<unsigned*>(data);
        ++moves[g_Block->WindowLayoutReady() != 0];
    }
    return DefSubclassProc(window, message, w, l);
}

void WriteHeader(const std::filesystem::path& path, std::string header) {
    header.resize(30);
    std::ofstream out(path, std::ios::binary);
    out.write(header.data(), header.size());
    Check(out.good(), "write test PMM header");
}

template <class Dispatch>
std::vector<std::wstring> ExerciseProjectCommands(Fixture& f, MMDAppState& state, Dispatch dispatch,
                                                  WNDPROC procedure) {
    const auto original = f.directory / L"current.pmm";
    const auto missing = f.directory / L"absent" / L"missing.pmm";
    const auto invalid = f.directory / L"UserFile" / L"invalid.pmm";
    std::filesystem::create_directories(invalid.parent_path());
    const wchar_t* previous = L"previous";
    const auto menu = GetMenu(f.window);
    CheckMenuItem(menu, MDS_CMD_TOGGLE_PREVIOUS_FOLDER, MF_CHECKED);
    capturePrompts = true;
    prompts.clear();
    const auto prepare = [&] {
        fields.clear();
        replacement.clear();
        SetWindowTextW(f.window, L"Original title");
        wcscpy_s(state.envFileName, original.c_str());
        wcscpy_s(state.dirUser, previous);
        state.windowLayoutReady = 1;
        state.enhancedModelDirty = 1;
        state.sceneModified = 1;
        state.enterKeyState = 0;
        std::memset(state.letterKeyState, 0, sizeof state.letterKeyState);
    };
    const auto unchanged = [&] {
        return original == state.envFileName && !std::wcscmp(previous, state.dirUser) &&
               state.windowLayoutReady && state.enhancedModelDirty &&
               WindowTitle(f.window) == L"Original title";
    };

    for (bool english : {false, true}) {
        state.englishUI = english;
        for (int flags : {1, 2, 3}) {
            prepare();
            state.sceneModified = flags & 1;
            state.enhancedModelDirty = (flags >> 1) & 1;
            const auto before = prompts.size();
            Check(procedure(f.window, WM_CLOSE, 0, 0) == 0 && IsWindow(f.window) &&
                      prompts.size() == before + 1 && state.sceneModified == (flags & 1) &&
                      state.enhancedModelDirty == (flags >> 1) && original == state.envFileName &&
                      WindowTitle(f.window) == L"Original title",
                  "cancel close leaves the active project intact");
        }
        Check(prompts.back() == prompts[prompts.size() - 2] &&
                  prompts.back() != prompts[prompts.size() - 3],
              "enhanced model warning takes precedence on close");

        prepare();
        state.sceneModified = state.enhancedModelDirty = 0;
        const auto before = prompts.size();
        dispatch(MDS_CMD_NEW_PROJECT);
        Check(prompts.size() == before + 1 && state.enterKeyState && !state.sceneModified &&
                  original == state.envFileName,
              "New confirms even a clean scene");

        prepare();
        dispatch(MDS_CMD_OPEN_PROJECT);
        Check(fields.empty() && unchanged() && state.sceneModified && state.enterKeyState,
              "declining Open before the picker keeps the current scene");
        acceptChanges = true;
        dispatch(MDS_CMD_OPEN_PROJECT);
        acceptChanges = false;
        Check(!fields.empty() && !saveDialog && unchanged() && state.sceneModified,
              "cancel Open after confirming unsaved changes");

        prepare();
        dispatch(MDS_CMD_SAVE_PROJECT_AS);
        Check(!fields.empty() && saveDialog && state.enterKeyState && unchanged() &&
                  state.sceneModified,
              "cancel Save As keeps the previous name and folder");
        prepare();
        state.envFileName[0] = 0;
        dispatch(MDS_CMD_SAVE_PROJECT);
        Check(!fields.empty() && saveDialog && state.enterKeyState && !state.envFileName[0] &&
                  state.sceneModified,
              "first Save delegates to Save As");

        prepare();
        wcscpy_s(state.envFileName, L"\\blocked.pmm");
        dispatch(MDS_CMD_SAVE_PROJECT);
        Check(fields.empty() && !state.enterKeyState && state.sceneModified &&
                  state.windowLayoutReady && WindowTitle(f.window) == L"Original title",
              "leading backslash is rejected before clearing the modified flag");

        prepare();
        replacement = missing;
        dispatch(MDS_CMD_SAVE_PROJECT_AS);
        Check(!fields.empty() && saveDialog && !state.sceneModified && state.enhancedModelDirty &&
                  missing == state.envFileName && missing.parent_path() == state.dirUser &&
                  state.windowLayoutReady && WindowTitle(f.window) == L"Original title",
              "Save As remembers the destination even when opening for write fails");
        state.sceneModified = 1;
        state.enterKeyState = 0;
        fields.clear();
        dispatch(MDS_CMD_SAVE_PROJECT);
        Check(fields.empty() && !state.enterKeyState && !state.sceneModified &&
                  state.windowLayoutReady && missing == state.envFileName,
              "Save retries the selected path without opening the picker");

        prepare();
        replacement = missing;
        acceptChanges = true;
        dispatch(MDS_CMD_OPEN_PROJECT);
        acceptChanges = false;
        Check(!fields.empty() && !saveDialog && !state.sceneModified && state.enhancedModelDirty &&
                  missing == state.envFileName && missing.parent_path() == state.dirUser &&
                  state.windowLayoutReady && WindowTitle(f.window) == L"Original title",
              "missing project clears the dirty flag before opening the file");

        for (const auto* header :
             {"invalid", "Polygon Movie maker 0002x", "!Polygon Movie maker 0003"}) {
            prepare();
            state.sceneModified = 0;
            WriteHeader(invalid, header);
            replacement = invalid;
            const auto count = prompts.size();
            dispatch(MDS_CMD_OPEN_PROJECT);
            Check(prompts.size() == count + 1 && !fields.empty() && !state.windowLayoutReady &&
                      state.enhancedModelDirty && invalid == state.envFileName &&
                      WindowTitle(f.window) == L"Original title" &&
                      std::filesystem::remove(invalid),
                  "bad header closes the file without resetting the scene");
        }
        Check(prompts.back() == prompts[prompts.size() - 2] &&
                  prompts.back() != prompts[prompts.size() - 3],
              "invalid signature and unsupported version have distinct warnings");
    }
    for (int flags : {0, 1, 3}) {
        const auto window = CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, 100, 100, nullptr,
                                          nullptr, nullptr, nullptr);
        Check(window != nullptr, "create temporary close target");
        state.hwnd = window;
        state.sceneModified = flags & 1;
        state.enhancedModelDirty = flags >> 1;
        const auto count = prompts.size();
        acceptChanges = true;
        const auto result = procedure(window, WM_CLOSE, 0, 0);
        acceptChanges = false;
        state.hwnd = f.window;
        Check(!result && !IsWindow(window) && prompts.size() == count + (flags != 0),
              "clean and confirmed close reach default window destruction");
    }
    replacement.clear();
    state.enhancedModelDirty = 0;
    capturePrompts = false;
    return prompts;
}

void ConfirmNewProject(Fixture& f) {
    auto& app = *f.app;
    app.SceneModified() = app.EnhancedModelDirty() = 1;
    capturePrompts = acceptChanges = true;
    prompts.clear();
    CommandDispatch(nullptr, MDS_CMD_NEW_PROJECT);
    capturePrompts = acceptChanges = false;
    Check(prompts.size() == 1 && !app.SceneModified() && !app.EnhancedModelDirty() &&
              !*app.EnvFileName() && !app.ModelSlot(0) && app.CameraMode() && app.CameraKeys() &&
              app.LightKeys() && app.ShadowKeys() && app.GravityKeys() &&
              WindowTitle(f.window) == L"MikuDanceStudio",
          "confirmed New releases the model, resets tracks, name, title and both dirty flags");
}

void CheckProjectRecovery(Fixture& f) {
    auto& app = *f.app;
    Check(f.directory.native().size() < 244, "temporary directory fits PMM path");
    const auto longPath =
        f.directory / (std::wstring(244 - f.directory.native().size(), L'p') + L".pmm");
    replacement = longPath;
    CommandDispatch(nullptr, MDS_CMD_SAVE_PROJECT);
    const auto title = L"MikuDanceStudio [" + longPath.native() + L"]";
    Check(WindowTitle(f.window) == title && std::filesystem::file_size(longPath) > 1000,
          "first Save allows the full project path in the title");

    const auto floating =
        CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, 300, 300, nullptr, nullptr, nullptr, nullptr);
    Check(floating != nullptr, "create separate project window");
    app.FloatingWindow() = floating;
    app.SeparateWindowSidebarWidth() = 499;
    app.SceneModified() = 1;
    capturePrompts = acceptChanges = true;
    CommandDispatch(nullptr, MDS_CMD_OPEN_PROJECT);
    capturePrompts = acceptChanges = false;
    app.FloatingWindow() = nullptr;
    DestroyWindow(floating);
    Check(app.SeparateWindowSidebarWidth() == 499 && WindowTitle(f.window) == title &&
              !app.SceneModified() && app.WindowLayoutReady(),
          "Open keeps a separate window's sidebar width");

    const auto broken = f.directory / L"broken.pmm";
    replacement = broken;
    capturePrompts = true;
    for (const char* header : {"", "Polygon Movie maker 0002", "aaaaaaaaaaPolygon Movie maker"}) {
        std::ofstream(broken, std::ios::binary) << header;
        prompts.clear();
        CommandDispatch(nullptr, MDS_CMD_OPEN_PROJECT);
        Check(prompts.size() == 1 && !app.WindowLayoutReady() && WindowTitle(f.window) == title &&
                  broken == app.EnvFileName() && std::filesystem::remove(broken),
              "truncated or unterminated header cannot start a scene load");
    }
    capturePrompts = false;

    for (const char* header : {"Polygon Movie maker 0001", "Polygon Movie maker 0002"}) {
        WriteHeader(broken, header);
        app.EnhancedModelDirty() = 1;
        CommandDispatch(nullptr, MDS_CMD_OPEN_PROJECT);
        Check(!app.SceneModified() && !app.EnhancedModelDirty() && !*app.EnvFileName() &&
                  WindowTitle(f.window) == L"MikuDanceStudio" && app.CameraKeys() &&
                  std::filesystem::remove(broken),
              "truncation after a valid header resets the partial scene and closes the file");
    }
    replacement = longPath;
    CommandDispatch(nullptr, MDS_CMD_OPEN_PROJECT);
    replacement.clear();
    Check(app.WindowLayoutReady() && WindowTitle(f.window) == title && !app.SceneModified(),
          "valid Open recovers after cancelled loads");
}

void CheckFileEntryPoints(Fixture& f) {
    auto& app = *f.app;
    auto& paths = app.PathWorkspace();
    files::InitializeFolders(app);
    auto menu = CreateMenu();
    AppendMenuW(menu, MF_STRING | MF_CHECKED, MDS_CMD_TOGGLE_PREVIOUS_FOLDER, L"Previous");
    Check(SetMenu(f.window, menu), "install folder preference");
    const auto dispatch = [](int command) { CommandDispatch(nullptr, command); };
    const auto* previousModel = app.ModelSlot(0);
    ExerciseProjectCommands(f, app.state, dispatch, MainWndProc);
    Check(previousModel == app.ModelSlot(0) &&
              f.directory == std::filesystem::path(paths.projectDirectory).parent_path(),
          "open errors keep scene ownership and update the UserFile base");
    wcscpy_s(app.state.dirUser, L"UserFile");
    wcscpy_s(paths.projectDirectory, L"project base");
    wcscpy_s(paths.executableDirectory, L"application base");
    const auto checkRoots = [&] {
        Check(!std::wcscmp(paths.projectDirectory, L"project base") &&
                  !std::wcscmp(paths.executableDirectory, L"application base"),
              "picking a file preserves resolution roots");
    };

    const auto scene = f.directory / L"file test.PMM";
    const auto mixed = f.directory / L"file test.Pmm";
    app.SceneModified() = 1;
    app.EnvFileName()[0] = 0;
    CommandDispatch(nullptr, MDS_CMD_SAVE_PROJECT);
    Check(saveDialog && options.directory == L"UserFile" && app.SceneModified() &&
              !*app.EnvFileName(),
          "cancel first save without committing a path");
    replacement = scene;
    CommandDispatch(nullptr, MDS_CMD_SAVE_PROJECT_AS);
    replacement.clear();
    Check(scene == app.EnvFileName() && std::filesystem::file_size(scene) > 1000 &&
              !app.SceneModified() && f.directory == app.DirUser(),
          "save as commits file and previous folder");
    checkRoots();

    const auto title = L"MikuDanceStudio [" + scene.native() + L"]";
    Check(WindowTitle(f.window) == title && app.WindowLayoutReady(), "Save As updates the title");
    fields.clear();
    app.SceneModified() = 1;
    SetWindowTextW(f.window, L"before overwrite");
    std::filesystem::resize_file(scene, 0);
    dispatch(MDS_CMD_SAVE_PROJECT);
    Check(fields.empty() && std::filesystem::file_size(scene) > 1000 &&
              WindowTitle(f.window) == title && !app.SceneModified() && app.WindowLayoutReady(),
          "direct Save writes to the active file without a picker");

    app.DirectSoundAvailable() = 0;
    capturePrompts = true;
    prompts.clear();
    const auto audio = MakeDrop({L"unused.png", L"audio\\clip.Wav"});
    MainWndProc(f.window, WM_DROPFILES, reinterpret_cast<WPARAM>(audio), 0);
    capturePrompts = false;
    Check(prompts.size() == 1 && !std::wcscmp(app.WavePath(), L"audio\\clip.Wav") &&
              !std::wcscmp(app.DirWave(), L"audio") && app.SceneModified(),
          "dropped wave remembers its path before playback");
    checkRoots();
    app.DirectSoundAvailable() = 1;

    CheckMenuItem(menu, MDS_CMD_TOGGLE_PREVIOUS_FOLDER, MF_UNCHECKED);
    wcscpy_s(app.state.dirUser, L"unchanged");
    wcscpy_s(app.state.envFileName, mixed.c_str());
    files::OpenStartupFile(app);
    Check(app.SceneModified() && !std::wcscmp(app.DirUser(), L"unchanged"),
          "startup ignores mixed-case PMM");
    const auto quoted = L"\"" + scene.wstring() + L"\" ignored.vmd";
    wcscpy_s(app.state.envFileName, quoted.c_str());
    unsigned moves[2]{};
    const auto undo = GetDlgItem(f.window, panel::kUndoButton);
    Check(SetWindowSubclass(undo, ObserveLayout, 1, reinterpret_cast<DWORD_PTR>(moves)),
          "observe project layout");
    SetWindowTextW(f.window, L"before load");
    app.WindowLayoutReady() = 0;
    files::OpenStartupFile(app);
    RemoveWindowSubclass(undo, ObserveLayout, 1);
    Check(WindowTitle(f.window) == title && moves[0] > 0 && !moves[1],
          "PMM layout runs before the scene becomes ready");
    Check(scene == app.EnvFileName() && app.WindowLayoutReady() && !app.SceneModified() &&
              f.directory == app.DirUser(),
          "startup opens the quoted project and sets its folder unconditionally");

    app.WindowLayoutReady() = 0;
    wcscpy_s(app.state.dirUser, L"unchanged");
    MainWndProc(f.window, WM_DROPFILES, reinterpret_cast<WPARAM>(MakeDrop({mixed.c_str()})), 0);
    Check(app.WindowLayoutReady() && mixed.native() == app.EnvFileName() &&
              !std::wcscmp(app.DirUser(), L"unchanged"),
          "drop accepts mixed case and honors disabled folder memory");

    files::Path selected;
    for (const auto& [path, expected] :
         std::initializer_list<std::pair<const wchar_t*, const wchar_t*>>{
             {L"name.vmd", L""},
             {L"C:\\name.vmd", L"C:"},
             {L"C:\\motions\\", L"C:\\motions"},
             {L"dir/file.vmd", L""}}) {
        CheckMenuItem(menu, MDS_CMD_TOGGLE_PREVIOUS_FOLDER, MF_CHECKED);
        replacement = path;
        Check(files::ChooseOutput(app, files::Output::Motion, selected) &&
                  !std::wcscmp(app.DirMotion(), expected),
              "only the last backslash splits a remembered folder");
    }
    replacement.clear();
    ConfirmNewProject(f);
    CheckProjectRecovery(f);
    SetMenu(f.window, nullptr);
    DestroyMenu(menu);
}

void CheckMissingAccessories(Fixture& f) {
    const auto model = f.directory / L"model.pmd";
    const auto file = f.directory / L"original.x";
    WriteModel(model);
    WriteAccessory(file);
    const LegacyAccessory accessory{file, -1, 0};
    WriteLegacyScene(f.directory / L"v1.pmm", model, BrokenLegacyChain::None, &accessory);
    f.Reload(L"v1.pmm");
    f.Save(L"v2.pmm");

    replacement = f.directory / L"replacement.x";
    std::filesystem::rename(file, replacement);
    for (const auto* scene : {L"v1.pmm", L"v2.pmm"}) {
        for (bool english : {true, false}) {
            f.app->EnglishUI() = english;
            fields.clear();
            f.Reload(scene);
            CheckAccessories(english ? L"accessory file(*.x,*.vac)"
                                     : L"読込可能ファイル(*.x,*.vac)");
            const auto* loaded = f.app->AccessorySlot(3);
            Check(loaded && replacement == loaded->sourcePath, "load the chosen replacement");
        }
    }
    auto& app = *f.app;
    capturePrompts = true;
    for (const auto* scene : {L"v1.pmm", L"v2.pmm"}) {
        for (bool cancel : {true, false}) {
            replacement = cancel ? std::filesystem::path{} : f.directory / L"missing.x";
            wcscpy_s(app.state.envFileName, (f.directory / scene).c_str());
            prompts.clear();
            fields.clear();
            LoadSceneFile(app);
            Check(!prompts.empty() && !fields.empty() && !app.ModelSlot(0) &&
                      !app.AccessorySlot(3) && !app.SceneModified() && !*app.EnvFileName() &&
                      app.CameraKeys() && app.AccessoryKeys(3) &&
                      WindowTitle(f.window) == L"MikuDanceStudio",
                  "cancelled or unusable accessory replacement resets the partial scene");
        }
    }
    capturePrompts = false;
    replacement.clear();
}

LRESULT CALLBACK AnswerLoadPrompt(int code, WPARAM window, LPARAM data) {
    if (code == HCBT_ACTIVATE && capturePrompts) {
        HWND dialog = reinterpret_cast<HWND>(window);
        if (GetDlgItem(dialog, IDOK)) {
            wchar_t caption[256]{}, message[512]{};
            GetWindowTextW(dialog, caption, _countof(caption));
            GetDlgItemTextW(dialog, 0xFFFF, message, _countof(message));
            prompts.emplace_back(std::wstring(caption) + L"\n" + message);
            SendMessageW(dialog, WM_COMMAND,
                         !acceptChanges && GetDlgItem(dialog, IDCANCEL) ? IDCANCEL : IDOK, 0);
            return CallNextHookEx(nullptr, code, window, data);
        }
    }
    if (code == HCBT_ACTIVATE && modelPromptButton) {
        if (HWND button = GetDlgItem(reinterpret_cast<HWND>(window), modelPromptButton)) {
            modelPromptButton = 0;
            PostMessageW(button, BM_CLICK, 0, 0);
            return CallNextHookEx(nullptr, code, window, data);
        }
    }
    return CloseUnexpectedDialog(code, window, data);
}

void CheckModelReplacement(Fixture& f) {
    const auto model = f.directory / L"scene-model.pmd";
    WriteModel(model);
    WriteLegacyScene(f.directory / L"model-v1.pmm", model);
    f.Reload(L"model-v1.pmm");
    f.Save(L"model-v2.pmm");

    replacement = f.directory / L"replacement.pmd";
    std::filesystem::rename(model, replacement);
    const auto checkReload = [&](const wchar_t* scene, int button) {
        for (bool english : {false, true}) {
            f.app->EnglishUI() = english;
            fields.clear();
            modelPromptButton = button;
            f.Reload(scene);
            Check(modelPromptButton == 0, "select a replacement in the PMM prompt");
            CheckModelFilter();
            const auto* loaded = f.app->ModelSlot(0);
            Check(loaded && replacement == loaded->path, "load the selected replacement model");
        }
    };

    constexpr int locateMissingModel = 0x2AF, replaceMismatchedModel = 0x2B0;
    checkReload(L"model-v1.pmm", 0);
    checkReload(L"model-v2.pmm", locateMissingModel);
    WriteModel(model, "renamed-child");
    checkReload(L"model-v2.pmm", replaceMismatchedModel);
    replacement.clear();
}

BOOL WINAPI CaptureOpen(OPENFILENAMEW* dialog) {
    return CaptureDialog(dialog, false);
}
BOOL WINAPI CaptureSave(OPENFILENAMEW* dialog) {
    return CaptureDialog(dialog, true);
}

#ifdef MDS_COMPARE_FILE_INPUT
template <class Dispatch>
void CompareEnhancedSave(Fixture& f, MMDAppState& native, Dispatch dispatch) {
    auto& app = *f.app;
    auto& model = *app.SelectedModel();
    auto& material = model.materials[0];
    const auto savedMaterial = material;
    const std::wstring oldPath = model.path;
    const auto savedFolder = std::wstring(app.DirModel());
    // Fill the entire texture field, including its terminator.
    swprintf_s(material.texturePath, L"%lsmy_diff.png", model.modelDirectory);
    swprintf_s(material.spherePath, L"%lsmap.sph", model.modelDirectory);
    const auto target = f.directory / L"enhanced.pmd";
    const auto failed = f.directory / L"missing" / L"enhanced.pmd";
    for (const auto& output : {std::filesystem::path{}, target, failed}) {
        replacement = output;
        const auto run = [&](bool original) {
            wcscpy_s(model.path, oldPath.c_str());
            wcscpy_s(app.state.dirModel, savedFolder.c_str());
            app.EnhancedModelDirty() = 1;
            app.SceneModified() = 0;
            native = app.state;
            prompts.clear();
            if (original)
                dispatch(MDS_CMD_SAVE_ENHANCED_MODEL);
            else
                CommandDispatch(nullptr, MDS_CMD_SAVE_ENHANCED_MODEL);
            const auto& state = original ? native : app.state;
            Check(state.enhancedModelDirty == (output.empty() ? 1 : 0) &&
                      state.sceneModified == (output.empty() ? 0 : 1) &&
                      std::wstring(model.path) == (output == target ? target.native() : oldPath) &&
                      prompts.size() == (output == failed ? 1u : 0u),
                  "enhanced save cancellation, path and edit flags");
            std::string bytes;
            if (output == target) {
                std::ifstream file(output, std::ios::binary);
                bytes.assign(std::istreambuf_iterator<char>(file), {});
                Check(bytes.size() > 1000, "enhanced PMD was written");
                file.close();
                std::filesystem::remove(output);
            }
            return std::make_tuple(bytes, prompts, std::wstring(state.dirModel));
        };
        const auto expected = run(true);
        Check(run(false) == expected, "enhanced PMD bytes, folder and error match MMD");
    }
    // An invalid vertex reference must be rejected before the destination is truncated.
    std::ofstream(target, std::ios::binary) << "existing";
    auto& entry = model.morphs[1].vertexEntries[0];
    const auto vertex = entry.vertexIndex;
    entry.vertexIndex = model.vertexCount;
    prompts.clear();
    Check(SavePmdFile(model, target.c_str(), app.Renderer()) != 0 && prompts.size() == 1 &&
              oldPath == model.path && std::filesystem::file_size(target) == 8,
          "unrepresentable morph leaves previous file and model path intact");
    entry.vertexIndex = vertex;
    material = savedMaterial;
    wcscpy_s(model.path, oldPath.c_str());
    wcscpy_s(app.state.dirModel, savedFolder.c_str());
    app.EnhancedModelDirty() = app.SceneModified() = 0;
    replacement.clear();
    prompts.clear();
}

template <class Dispatch>
void CompareMotionFileCommands(Fixture& f, MMDAppState& native, WNDPROC nativeWindow,
                               Dispatch dispatch) {
    auto& app = *f.app;
    // Exercise the same missing inputs through the menu and WM_DROPFILES. The
    // editor can mark a project dirty even when no records reach the undo ring.
    for (const auto& [command, name] : {std::pair{MDS_CMD_LOAD_POSE, L"missing.vpd"},
                                        std::pair{MDS_CMD_LOAD_MOTION, L"missing.vmd"},
                                        std::pair{MDS_CMD_LOAD_LIP_SYNC, L"missing.vsq"}}) {
        for (bool drop : {false, true}) {
            const auto file = f.directory / name;
            const int undo = app.SelectedModel()->UndoCursor();
            const auto run = [&](bool original) {
                app.PhysicsResetPending() = app.SceneModified() = 0;
                app.CameraMode() = 0;
                app.EnglishUI() = 1;
                wcscpy_s(app.state.dirPose, L"poses");
                wcscpy_s(app.state.dirMotion, L"motions");
                native = app.state;
                prompts.clear();
                if (drop) {
                    const auto procedure = original ? nativeWindow : MainWndProc;
                    procedure(f.window, WM_DROPFILES,
                              reinterpret_cast<WPARAM>(MakeDrop({file.c_str()})), 0);
                } else {
                    replacement = file;
                    if (original)
                        dispatch(command);
                    else
                        CommandDispatch(nullptr, command);
                    replacement.clear();
                }
                const auto& state = original ? native : app.state;
                Check(app.SelectedModel()->UndoCursor() == undo, "missing input creates no undo");
                return std::make_tuple(prompts, state.sceneModified, state.physicsResetPending,
                                       std::wstring(state.dirPose), std::wstring(state.dirMotion));
            };
            const auto expected = run(true);
            Check(run(false) == expected,
                  "failed import dialog, folder and editor flags match MMD");
        }
    }
    const auto exportMotion = [&](bool original) {
        replacement = f.directory / L"missing" / L"motion.vmd";
        app.SceneModified() = 0;
        wcscpy_s(app.state.dirMotion, L"motions");
        native = app.state;
        prompts.clear();
        if (original)
            dispatch(MDS_CMD_SAVE_MOTION);
        else
            CommandDispatch(nullptr, MDS_CMD_SAVE_MOTION);
        replacement.clear();
        const auto& state = original ? native : app.state;
        Check(prompts.size() == 1 && !state.sceneModified,
              "failed motion save preserves edit state");
        return std::make_pair(prompts, std::wstring(state.dirMotion));
    };
    const auto expected = exportMotion(true);
    Check(exportMotion(false) == expected, "motion save error and folder match MMD");

    const std::wstring longFolder = L"folder\\" + std::wstring(270, L'd');
    const auto pose = longFolder + L"\\absent.vpd";
    wcscpy_s(app.state.dirPose, L"previous");
    native = app.state;
    for (const auto procedure : {nativeWindow, static_cast<WNDPROC>(MainWndProc)})
        procedure(f.window, WM_DROPFILES, reinterpret_cast<WPARAM>(MakeDrop({pose.c_str()})), 0);
    Check(longFolder == native.dirPose && longFolder == app.DirPose(),
          "dropped motion paths keep their full directory beyond the dialog limit");
    app.PhysicsResetPending() = 0;
    prompts.clear();
}

void CompareOriginal(Fixture& f, const wchar_t* path) {
    OriginalPhysicsModule image(path);
    ReferenceImport open(image, "GetOpenFileNameW", reinterpret_cast<FARPROC>(CaptureOpen));
    ReferenceImport save(image, "GetSaveFileNameW", reinterpret_cast<FARPROC>(CaptureSave));
    auto** global = image.Function<MMDAppState**>(sizeof(void*) == 8 ? 0x1445F8 : 0x14593C);
    auto* saved = *global;
    auto& app = *f.app;
    auto native = std::make_unique<MMDAppState>();
    *global = native.get();
    const auto nativeWindow = image.Function<WNDPROC>(sizeof(void*) == 8 ? 0xDBBF0 : 0xC3A10);
    auto dispatch = [&](int command) {
#ifdef _M_X64
        image.Function<void (*)(HWND, WPARAM)>(0x3F550)(nullptr, command);
#else
        using Command = void(__thiscall*)(MMDAppState*, HWND, WPARAM);
        image.Function<Command>(0x7E8A0)(native.get(), nullptr, command);
#endif
    };
    constexpr int commands[] = {MDS_CMD_OPEN_PROJECT,
                                MDS_CMD_SAVE_PROJECT_AS,
                                MDS_CMD_LOAD_MOTION,
                                MDS_CMD_SAVE_MOTION,
                                MDS_CMD_LOAD_POSE,
                                MDS_CMD_SAVE_POSE,
                                MDS_CMD_LOAD_WAVE,
                                MDS_CMD_LOAD_BACKGROUND_IMAGE,
                                panel::kLoadModelButton,
                                panel::kLoadAccessoryButton,
                                MDS_CMD_SAVE_ENHANCED_MODEL,
                                MDS_CMD_LOAD_ONI,
                                MDS_CMD_LOAD_BACKGROUND_VIDEO,
                                MDS_CMD_RENDER_VIDEO,
                                MDS_CMD_LOAD_LIP_SYNC,
                                MDS_CMD_RENDER_IMAGE};
    auto menu = CreateMenu();
    AppendMenuW(menu, MF_STRING, MDS_CMD_TOGGLE_PREVIOUS_FOLDER, L"Previous");
    Check(SetMenu(f.window, menu), "install file menu");
    auto floating =
        CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, nullptr, nullptr);
    Check(floating != nullptr, "create floating window");
    wcscpy_s(app.state.dirModel, L"models");
    wcscpy_s(app.state.dirUser, L"projects");
    wcscpy_s(app.state.dirPose, L"poses");
    wcscpy_s(app.state.dirMotion, L"motions");
    wcscpy_s(app.state.dirAccs, L"accessories");
    wcscpy_s(app.state.dirWave, L"waves");
    wcscpy_s(app.state.dirBg, L"backgrounds");
    unsigned comparisons = 0;
    int mismatches = 0;
    capturePrompts = true;
    for (int mode = 0; mode < 8; ++mode) {
        app.EnglishUI() = mode & 1;
        app.FloatingWindow() = (mode & 2) ? floating : nullptr;
        CheckMenuItem(menu, MDS_CMD_TOGGLE_PREVIOUS_FOLDER, (mode & 4) ? MF_CHECKED : MF_UNCHECKED);
        for (int command : commands) {
            app.state.enterKeyState = 0;
            std::memset(app.state.letterKeyState, 0, sizeof app.state.letterKeyState);
            *native = app.state;
            fields.clear();
            dispatch(command);
            const auto expected = options;
            const auto filter = fields;
            const bool saveExpected = saveDialog;
            fields.clear();
            CommandDispatch(nullptr, command);
            if (filter.empty() || fields != filter || saveDialog != saveExpected ||
                options.Values() != expected.Values() ||
                app.state.enterKeyState != native->enterKeyState ||
                std::memcmp(app.state.letterKeyState, native->letterKeyState,
                            sizeof native->letterKeyState)) {
                std::fprintf(stderr, "file dialog mismatch for command %d, mode %d\n", command,
                             mode);
                ++mismatches;
            }
            ++comparisons;
        }
    }
    app.FloatingWindow() = nullptr;
    Check(!mismatches && prompts.empty(), "dialog parameters and keys match MMD");
    CompareEnhancedSave(f, *native, dispatch);
    CompareMotionFileCommands(f, *native, nativeWindow, dispatch);
    for (bool english : {true, false}) {
        app.EnglishUI() = english;
        app.CameraMode() = 1;
        app.SceneModified() = 1;
        *native = app.state;
        const auto checkPrompt = [&](int command) {
            prompts.clear();
            dispatch(command);
            const auto original = prompts;
            prompts.clear();
            CommandDispatch(nullptr, command);
            Check(original.size() == 1 && original == prompts, "file command prompt matches MMD");
        };
        checkPrompt(MDS_CMD_NEW_PROJECT);
        checkPrompt(MDS_CMD_LOAD_ONI);
        checkPrompt(MDS_CMD_OPEN_PROJECT);
        app.DirectSoundAvailable() = native->directSoundAvailable = 0;
        checkPrompt(MDS_CMD_LOAD_WAVE);
        auto& model = *app.ModelSlot(0);
        app.CameraMode() = native->optflag[0] = 0;
        model.boneSelection[0] = 0;
        checkPrompt(MDS_CMD_SAVE_POSE);
        model.boneSelection[0] = 1;
        app.CameraMode() = native->optflag[0] = 1;
        checkPrompt(MDS_CMD_SAVE_MOTION);

        // A failed PMM open still records the chosen path. Use a nonexistent file in the fixture.
        const auto missing = f.directory / L"missing.pmm";
        replacement = missing;
        app.SceneModified() = native->sceneModified = 0;
        checkPrompt(MDS_CMD_OPEN_PROJECT);
        replacement.clear();
        Check(missing == native->envFileName && missing == app.EnvFileName() &&
                  f.directory == native->dirUser && f.directory == app.DirUser(),
              "project name and remembered folder on open failure");

        app.SceneModified() = native->sceneModified = 0;
        const auto drop = [&](bool original) {
            prompts.clear();
            HDROP data = MakeDrop({L"ignored.pMm", L"pose.Vpd", L"lyric.VSQ", L"capture.oni",
                                   L"folder\\clip.Wav", L"folder.Pmm\\test.Vpd", L"unreached.vpd"});
            const auto procedure = original ? nativeWindow : MainWndProc;
            const auto result =
                procedure(f.window, WM_DROPFILES, reinterpret_cast<WPARAM>(data), 0);
            Check(!result, "WM_DROPFILES result");
            // The original returns early on cancellation without releasing the drop.
            if (original)
                GlobalFree(reinterpret_cast<HGLOBAL>(data));
            else
                Check(GlobalFlags(reinterpret_cast<HGLOBAL>(data)) == GMEM_INVALID_HANDLE,
                      "cancelled drop releases its handle");
            return prompts;
        };
        const auto expected = drop(true);
        const auto actual = drop(false);
        Check(!std::wcscmp(native->dirWave, app.DirWave()) &&
                  !std::wcscmp(native->wavPath, app.WavePath()) && app.SceneModified() &&
                  native->sceneModified,
              "wave path, folder and dirty state match MMD");
        Check(expected.size() == 5 && expected == actual,
              "drop prompts and cancellation match MMD");
    }
    const auto missingPicture = [&](WNDPROC proc) {
        prompts.clear();
        HDROP data =
            MakeDrop({L"first\\missing.Bmp", L"second\\missing.Jpg", L"other\\ignored.png"});
        proc(f.window, WM_DROPFILES, reinterpret_cast<WPARAM>(data), 0);
        return prompts;
    };
    const auto expected = missingPicture(nativeWindow);
    const auto actual = missingPicture(MainWndProc);
    Check(expected.size() == 2 && expected == actual && !std::wcscmp(app.DirBg(), L"first") &&
              !std::wcscmp(native->dirBg, app.DirBg()),
          "JPEG drops leave the BMP directory intact");
    *native = app.state;
    const auto originalPrompts = ExerciseProjectCommands(f, *native, dispatch, nativeWindow);
    const auto portPrompts = ExerciseProjectCommands(
        f, app.state, [](int command) { CommandDispatch(nullptr, command); }, MainWndProc);
    Check(originalPrompts == portPrompts, "project confirmation and failure messages match MMD");
    ConfirmNewProject(f);
    const auto output = f.directory / L"fresh.pmm";
    wcscpy_s(app.state.wavPath, L"audio\\clip.wav");
    app.SceneModified() = app.EnhancedModelDirty() = 1;
    *native = app.state;
    std::memcpy(native->reservedLightDirection, app.LightDirection(),
                sizeof native->reservedLightDirection);
    std::memcpy(native->reservedLightColor, app.LightColor(), sizeof native->reservedLightColor);
    const auto saveNew = [&](MMDAppState& state, auto saveCommand, const wchar_t* product) {
        fields.clear();
        replacement = output;
        saveCommand(MDS_CMD_SAVE_PROJECT);
        replacement.clear();
        Check(!fields.empty() && saveDialog && output == state.envFileName &&
                  !state.sceneModified && state.enhancedModelDirty && state.windowLayoutReady &&
                  WindowTitle(f.window) == product + (L" [" + output.native() + L"]"),
              "successful Save on a new scene");
        std::ifstream file(output, std::ios::binary);
        std::string bytes(std::istreambuf_iterator<char>(file), {});
        file.close();
        Check(bytes.size() > 1000 && std::filesystem::remove(output),
              "save closes the output file");
        // Only the bytes through the first NUL belong to a fixed-width PMM string.
        const auto clearPadding = [&](size_t start, size_t width) {
            const auto end = bytes.find('\0', start);
            Check(start + width <= bytes.size() && end < start + width,
                  "terminated PMM text field");
            std::fill(bytes.begin() + end + 1, bytes.begin() + start + width, '\0');
        };
        clearPadding(0, 30);
        // With no models, accessories or nonzero frames the paths have fixed positions.
        constexpr size_t wave = 274;
        constexpr size_t video = wave + 256 + 12;
        constexpr size_t picture = video + 256 + 4 + 12;
        clearPadding(wave, 256);
        clearPadding(video, 256);
        clearPadding(picture, 256);
        return bytes;
    };
    const auto reference = saveNew(*native, dispatch, L"MikuMikuDance");
    const auto port = saveNew(
        app.state, [](int command) { CommandDispatch(nullptr, command); }, L"MikuDanceStudio");
    Check(native->enterKeyState == app.state.enterKeyState &&
              !std::memcmp(native->letterKeyState, app.state.letterKeyState,
                           sizeof native->letterKeyState),
          "first save key state matches MMD");
    if (reference != port) {
        const auto mismatch =
            std::mismatch(reference.begin(), reference.end(), port.begin(), port.end());
        throw std::runtime_error("first save differs from MMD at byte " +
                                 std::to_string(mismatch.first - reference.begin()));
    }
    *global = saved;
    capturePrompts = false;
    SetMenu(f.window, nullptr);
    DestroyMenu(menu);
    DestroyWindow(floating);
    std::printf("%u file dialogs, command prompts and multi-file drops match MMD\n", comparisons);
}
#endif

FARPROC WINAPI ResolveFileDialog(unsigned event, PDelayLoadInfo info) {
    if (event == dliNotePreGetProcAddress && info->dlp.fImportByName) {
        if (std::strcmp(info->dlp.szProcName, "GetOpenFileNameW") == 0)
            return reinterpret_cast<FARPROC>(CaptureOpen);
        if (std::strcmp(info->dlp.szProcName, "GetSaveFileNameW") == 0)
            return reinterpret_cast<FARPROC>(CaptureSave);
    }
    return nullptr;
}
} // namespace

// Inspect the OPENFILENAMEW at the Win32 call without displaying a file picker.
extern "C" const PfnDliHook __pfnDliNotifyHook2 = ResolveFileDialog;

int wmain(int argc, wchar_t** argv) {
    HMODULE resources =
        (argc == 2 || argc == 4)
            ? LoadLibraryExW(argv[1], nullptr,
                             LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE)
            : nullptr;
    if (!resources)
        return 1;
    const HHOOK hook = SetWindowsHookExA(WH_CBT, AnswerLoadPrompt, nullptr, GetCurrentThreadId());
    int result = 0;
    try {
        Fixture fixture(true);
        Check(fixture.ready, "create scene fixture");
        Check(hook != nullptr, "answer scene load prompts");
        fixture.app->HInstance() = resources;
        CheckCommands(fixture);
#ifdef MDS_COMPARE_FILE_INPUT
        if (argc == 4 && std::wcscmp(argv[2], L"--original") == 0) {
            CompareOriginal(fixture, argv[3]);
        } else
#endif
        {
            CheckFileEntryPoints(fixture);
            CheckMissingAccessories(fixture);
            CheckModelReplacement(fixture);
        }
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        result = 1;
    }
    UnhookWindowsHookEx(hook);
    FreeLibrary(resources);
    return result;
}
