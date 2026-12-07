#include "scene_fixture.hpp"
#include "mikudancestudio/menu_commands.h"
#include <commdlg.h>
#include <cwchar>
#include <delayimp.h>

namespace {
std::vector<std::wstring> fields;
bool saveDialog;
std::filesystem::path replacement;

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

void CheckCommands(Fixture& f) {
    f.app->CameraMode() = 0;
    for (bool english : {true, false}) {
        f.app->EnglishUI() = english;
        fields.clear();
        CommandDispatch(nullptr, panel::kLoadAccessoryButton);
        CheckAccessories(english ? L"accessory files(*.x,*.vac)" : L"読込可能ファイル(*.x,*.vac)");

        fields.clear();
        CommandDispatch(nullptr, MDS_CMD_SAVE_ENHANCED_MODEL);
        Check(saveDialog &&
                  fields == std::vector<std::wstring>{L"Polygon Model files(*.pmd)", L"*.pmd",
                                                      L"All Files(*.*)", L"*.*"},
              "PMD save dialog filter");

        fields.clear();
        CommandDispatch(nullptr, MDS_CMD_LOAD_ONI);
        Check(!saveDialog && fields == std::vector<std::wstring>{L"oni files(*.oni)", L"*.oni",
                                                                 L"All Files(*.*)", L"*.*"},
              "ONI open dialog filter");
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

int main() {
    try {
        Fixture fixture(true);
        Check(fixture.ready, "create scene fixture");
        const HHOOK hook =
            SetWindowsHookExA(WH_CBT, CloseUnexpectedDialog, nullptr, GetCurrentThreadId());
        Check(hook != nullptr, "dismiss missing accessory notifications");
        CheckCommands(fixture);
        CheckMissingAccessories(fixture);
        UnhookWindowsHookEx(hook);
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
