#include "scene_fixture.hpp"
#include "../src/window/file_dialog.hpp"
#ifdef MDS_COMPARE_FILE_INPUT
#include "original_physics_module.hpp"
#include "reference_import.hpp"
#endif
#include <shellapi.h>
#include <shlobj.h>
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

void CheckFileEntryPoints(Fixture& f) {
    auto& app = *f.app;
    auto& paths = app.PathWorkspace();
    files::InitializeFolders(app);
    auto menu = CreateMenu();
    AppendMenuW(menu, MF_STRING | MF_CHECKED, MDS_CMD_TOGGLE_PREVIOUS_FOLDER, L"Previous");
    Check(SetMenu(f.window, menu), "install folder preference");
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
    app.WindowLayoutReady() = 0;
    files::OpenStartupFile(app);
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
            SendMessageW(dialog, WM_COMMAND, GetDlgItem(dialog, IDCANCEL) ? IDCANCEL : IDOK, 0);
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
            // Cancelling the unsaved-project prompt leaves ownership with this fixture.
            GlobalFree(reinterpret_cast<HGLOBAL>(data));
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
