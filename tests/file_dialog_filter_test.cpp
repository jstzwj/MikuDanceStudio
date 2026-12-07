#include "scene_fixture.hpp"
#include "mikudancestudio/menu_commands.h"
#include <commdlg.h>
#include <cwchar>
#include <delayimp.h>

namespace {
std::vector<std::wstring> fields;
bool saveDialog;
std::filesystem::path replacement;
int modelPromptButton;

BOOL CaptureDialog(OPENFILENAMEW* dialog, bool save) {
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
        argc == 2 ? LoadLibraryExW(argv[1], nullptr,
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
        CheckMissingAccessories(fixture);
        CheckModelReplacement(fixture);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        result = 1;
    }
    UnhookWindowsHookEx(hook);
    FreeLibrary(resources);
    return result;
}
