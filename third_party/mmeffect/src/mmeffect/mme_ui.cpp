#include "mme_resources.h"
#include "mme_ui.h"

#include <cstring>
#include <map>
#include <string>
#include <vector>

#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif
#include <gdiplus.h>

#include "mme_dlg.h"
#include "mme_globals.h"
#include "mme_log.h"
#include "mme_util.h"
#include "emm_manager.h"
#include "effect_engine.h"
#include "material_bind.h"
#include "mme_context.h"

namespace mme {

HINSTANCE g_hInst = nullptr;

LRESULT ThreadHook::routeDialog(HWND dialog, int code, WPARAM action, LPARAM data) const
{
    auto* message = reinterpret_cast<MSG*>(data);
    if (dialog && code >= 0 && action == PM_REMOVE && message &&
        message->message >= WM_KEYFIRST && message->message <= WM_UNICHAR &&
        IsDialogMessageA(dialog, message)) {
        message->message = WM_NULL;
        message->lParam = 0;
        message->wParam = 0;
    }
    return CallNextHookEx(handle_, code, action, data);
}

namespace {

EnglishModeFn englishMode = nullptr;
ULONG_PTR gdiplusToken = 0;
WNDPROC mainProcedure = nullptr;
HWND drawnWindow = nullptr;
WNDPROC drawnProcedure = nullptr;
HMENU effectMenu = nullptr;
ThreadHook keyboardHook;

HWND g_logWindow = nullptr;
ThreadHook logHook;

enum Command : UINT {
    ChangeLanguage = 260,
    AutoReload = 40001,
    ShowLog = 40002,
    AboutEffect = 40003,
    ReloadAll = 40004,
    MapEffects = 40005,
    EnableEffect = 40006,
    AutoSave = 40022,
};

void WriteIniBool(const char* key, bool value)
{
    if (g_iniPath.empty()) {
        return;
    }
    WritePrivateProfileStringA("System", key, value ? "true" : "false",
                               g_iniPath.c_str());
}

void CheckCommand(UINT command, bool checked)
{
    CheckMenuItem(effectMenu, command, MF_BYCOMMAND | (checked ? MF_CHECKED : MF_UNCHECKED));
}

bool ToggleCommand(UINT command)
{
    const bool checked = !(GetMenuState(effectMenu, command, MF_BYCOMMAND) & MF_CHECKED);
    CheckCommand(command, checked);
    return checked;
}

void MmeLogMirrorCallback(const char* joinedText)
{
    if (g_logWindow == nullptr || joinedText == nullptr) {
        return;
    }
    HWND edit = GetDlgItem(g_logWindow, 1001);
    if (edit == nullptr) {
        return;
    }
    int len = GetWindowTextLengthA(edit);
    SendMessageA(edit, EM_SETSEL, static_cast<WPARAM>(len), static_cast<LPARAM>(len));
    SendMessageA(edit, EM_REPLACESEL, 0, reinterpret_cast<LPARAM>(joinedText));
}

LRESULT CALLBACK MmeLogGetMessageProc(int code, WPARAM wParam, LPARAM lParam)
{
    return logHook.routeDialog(g_logWindow, code, wParam, lParam);
}

void MmeLogApplyLayout(HWND dlg, LONG width, LONG height)
{
    HWND edit = GetDlgItem(dlg, 1001);
    HWND close = GetDlgItem(dlg, IDCANCEL);
    if (edit != nullptr) {
        MoveWindow(edit, 8, 8, width - 16, height - 42, TRUE);
    }
    if (close != nullptr) {
        MoveWindow(close, width / 2 - 38, height - 29, 76, 23, TRUE);
    }
}

INT_PTR CALLBACK MmeLogDlgProc(HWND dlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_INITDIALOG: {
        g_logWindow = dlg;
        logHook.install(WH_GETMESSAGE, MmeLogGetMessageProc);
        MmeLogMirrorCallback(MmeGetLogDialogText());
        MmeSetLogMirror(MmeLogMirrorCallback);
        HICON icon = LoadIconA(g_hInst, MAKEINTRESOURCEA(IDI_MME_APP));
        if (icon != nullptr) {
            SendMessageA(dlg, WM_SETICON, 0, (LPARAM)icon);
            SendMessageA(dlg, WM_SETICON, 1, (LPARAM)icon);
        }
        RECT rc;
        GetWindowRect(dlg, &rc);
        MmeLogApplyLayout(dlg, rc.right - rc.left, rc.bottom - rc.top);
        return TRUE;
    }
    case WM_SIZE:
        MmeLogApplyLayout(dlg, static_cast<LONG>(LOWORD(lParam)),
                          static_cast<LONG>(HIWORD(lParam)));
        return TRUE;
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC: {
        HDC dc = reinterpret_cast<HDC>(wParam);
        SetTextColor(dc, RGB(0, 0, 0));
        SetBkColor(dc, RGB(255, 255, 255));
        return reinterpret_cast<INT_PTR>(GetStockObject(WHITE_BRUSH));
    }
    case WM_COMMAND:
        if (LOWORD(wParam) == IDOK || LOWORD(wParam) == IDCANCEL) {
            DestroyWindow(dlg);
            return TRUE;
        }
        break;
    case WM_DESTROY:
        logHook.reset();
        MmeSetLogMirror(nullptr);
        if (g_logWindow == dlg) {
            g_logWindow = nullptr;
        }
        return 0;
    default:
        break;
    }
    return FALSE;
}

void MmeUiOpenLogWindow()
{
    if (g_logWindow != nullptr) {
        SetFocus(g_logWindow);
        return;
    }
    g_logWindow = CreateDialogParamA(g_hInst, MAKEINTRESOURCEA(IDD_MME_LOG), g_mainWindow,
                                     MmeLogDlgProc, 0);
    if (g_logWindow == nullptr) {
        return;
    }
    HWND edit = GetDlgItem(g_logWindow, 1001);
    LRESULT lines = SendMessageA(edit, EM_GETLINECOUNT, 0, 0);
    SendMessageA(edit, EM_LINESCROLL, 0, static_cast<LPARAM>(lines));
    ShowWindow(g_logWindow, SW_SHOW);
    UpdateWindow(g_logWindow);
    SetFocus(g_logWindow);
}

LRESULT CALLBACK MmeKeyboardHookProc(int code, WPARAM key, LPARAM flags)
{
    // The previous-state and transition bits exclude repeats and key releases.
    if (code >= 0 && key == 'E' && GetAsyncKeyState(VK_CONTROL) < 0 &&
        GetAsyncKeyState(VK_SHIFT) < 0 && !(flags & 0xc0000000u) && g_mainWindow)
        PostMessageA(g_mainWindow, WM_COMMAND, EnableEffect, 0);
    return CallNextHookEx(keyboardHook.get(), code, key, flags);
}

bool InstallMenu(bool changingLanguage)
{
    HMENU bar = GetMenu(g_mainWindow);
    if (!bar)
        return true;

    if (englishMode) {
        g_uiJapaneseFlag = !englishMode();
    } else {
        // The host labels command 260 with the language it will switch to.
        char title[32]{};
        if (!GetMenuStringA(bar, ChangeLanguage, title, sizeof(title), MF_BYCOMMAND))
            return false;
        g_uiJapaneseFlag = std::strstr(title, "English") != nullptr;
    }
    if (changingLanguage)
        g_uiJapaneseFlag = !g_uiJapaneseFlag;

    const int resource = g_uiJapaneseFlag ? IDR_MME_MENU_JP : IDR_MME_MENU_EN;
    char title[] = "MMEffect";
    MENUITEMINFOA item{};
    item.cbSize = sizeof(item);
    item.fMask = MIIM_FTYPE | MIIM_STRING | MIIM_SUBMENU | MIIM_ID;
    item.fType = MFT_RIGHTJUSTIFY;
    item.wID = g_uiJapaneseFlag ? 101 : 107;
    item.dwTypeData = title;
    item.cch = sizeof(title) - 1;
    item.hSubMenu = LoadMenuA(g_hInst, MAKEINTRESOURCEA(resource));
    if (!item.hSubMenu)
        return false;
    if (!InsertMenuItemA(bar, 100, TRUE, &item)) {
        DestroyMenu(item.hSubMenu);
        return false;
    }
    effectMenu = item.hSubMenu;
    CheckCommand(AutoReload, g_autoReload);
    CheckCommand(AutoSave, g_emmAutoSave);
    DrawMenuBar(g_mainWindow);
    return true;
}

void RemoveMenuPopup()
{
    HMENU popup = std::exchange(effectMenu, nullptr);
    if (!popup)
        return;
    // Only remove our popup. The host may also use IDs 101 and 107.
    HMENU bar = GetMenu(g_mainWindow);
    for (int i = 0; i < GetMenuItemCount(bar); ++i) {
        if (GetSubMenu(bar, i) == popup) {
            DeleteMenu(bar, i, MF_BYPOSITION);
            DrawMenuBar(g_mainWindow);
            break;
        }
    }
}

void ShowAbout()
{
    MSGBOXPARAMSA box{};
    box.cbSize = sizeof(box);
    box.hwndOwner = g_mainWindow;
    box.hInstance = g_hInst;
    box.lpszText = "MikuMikuEffect ver0.37 in MikuMikuDance\n(by "
                   "\x95\x91\x97\xcd\x89\xee\x93\xfc\x82\x6f)";
    box.lpszCaption = "About MikuMikuEffect";
    box.dwStyle = MB_USERICON;
    box.lpszIcon = MAKEINTRESOURCEA(IDI_MME_APP);
    box.dwLanguageId = MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT);
    MessageBoxIndirectA(&box);
}

// Return true only for commands consumed by MMEffect.
bool HandleCommand(UINT command)
{
    switch (command) {
    case ChangeLanguage:
        RemoveMenuPopup();
        InstallMenu(true);
        return false;
    case AutoReload:
        g_autoReload = ToggleCommand(AutoReload);
        return true;
    case ShowLog:
        MmeUiOpenLogWindow();
        return true;
    case AboutEffect:
        ShowAbout();
        return true;
    case ReloadAll:
        MmeUiReloadAllEffects();
        return false;
    case MapEffects:
        MmeDlgOpenAssignmentDialog();
        return true;
    case EnableEffect:
        // The English menu's 40020 goes to the host. The shortcut always
        // posts 40006, even when that item is absent from the current menu.
        if (g_context)
            g_context->effectEnabled = ToggleCommand(EnableEffect);
        return true;
    case AutoSave: {
        const bool previous = g_emmAutoSave;
        g_emmAutoSave = ToggleCommand(AutoSave);
        if (previous != g_emmAutoSave)
            WriteIniBool("EMMAutoSave", g_emmAutoSave);
        return true;
    }
    default:
        return false;
    }
}

LRESULT CALLBACK HostWindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    const bool main = window == g_mainWindow;
    WNDPROC original = main ? mainProcedure : drawnProcedure;
    if (main && message == WM_COMMAND && HandleCommand(LOWORD(wParam)))
        return 0;

    if (window == (drawnWindow ? drawnWindow : g_mainWindow))
        g_mouse.update(message, lParam);

    if (message == WM_NCDESTROY) {
        if (main) {
            keyboardHook.reset();
            effectMenu = nullptr;
            g_mainWindow = nullptr;
            mainProcedure = nullptr;
        } else if (window == drawnWindow) {
            drawnWindow = nullptr;
            drawnProcedure = nullptr;
        }
    }
    return original ? CallWindowProcA(original, window, message, wParam, lParam) : 0;
}

bool SetHostWindow(HWND& current, WNDPROC& original, HWND next)
{
    if (current == next)
        return true;
    const auto proc = reinterpret_cast<LONG_PTR>(HostWindowProc);
    if (current && original && GetWindowLongPtrA(current, GWLP_WNDPROC) == proc)
        SetWindowLongPtrA(current, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(original));
    current = nullptr;
    original = nullptr;
    if (!next)
        return true;

    const auto previous = SetWindowLongPtrA(next, GWLP_WNDPROC, proc);
    if (!previous || previous == proc)
        return false;
    current = next;
    original = reinterpret_cast<WNDPROC>(previous);
    return true;
}

} // namespace

bool MmeIsEnglishUiMode()
{
    return englishMode ? englishMode() != 0 : !g_uiJapaneseFlag;
}

void MmeUiInitializeRuntime(HINSTANCE instance)
{
    if (g_hInst)
        return;
    g_hInst = instance;
    Gdiplus::GdiplusStartupInput input;
    Gdiplus::GdiplusStartup(&gdiplusToken, &input, nullptr);
}

void MmeUiShutdownRuntime()
{
    MmeUiCloseDialogs();
    MmeUiDetach();
    if (gdiplusToken)
        Gdiplus::GdiplusShutdown(std::exchange(gdiplusToken, 0));
    g_hInst = nullptr;
}

bool MmeUiAttach(HWND mainWindow, EnglishModeFn language)
{
    if (mainWindow != g_mainWindow) {
        MmeUiCloseDialogs();
        MmeUiDetach();
    }
    englishMode = language;
    if (!mainWindow)
        return true;

    // Initialize can fail after the window has already been subclassed.
    // A retry must retain the original procedure and install each hook once.
    if (!SetHostWindow(g_mainWindow, mainProcedure, mainWindow))
        return false;
    if (effectMenu) {
        CheckCommand(AutoSave, g_emmAutoSave);
    } else if (!InstallMenu(false)) {
        return false;
    }
    keyboardHook.install(WH_KEYBOARD, MmeKeyboardHookProc);
    return true;
}

HHOOK MmeUiGetKeyboardHook()
{
    return keyboardHook.get();
}

void MmeUiSetDrawnWindow(HWND window)
{
    SetHostWindow(drawnWindow, drawnProcedure, window == g_mainWindow ? nullptr : window);
}

void MmeUiCloseDialogs()
{
    if (g_logWindow)
        DestroyWindow(g_logWindow);
    MmeDlgCloseAssignmentDialog();
}

void MmeUiDetach()
{
    keyboardHook.reset();
    RemoveMenuPopup();
    SetHostWindow(g_mainWindow, mainProcedure, nullptr);
    MmeUiSetDrawnWindow(nullptr);
    englishMode = nullptr;
}

namespace {

void ReloadEffects(const std::string& path, bool available)
{
    if (path.empty())
        MmeEngineClearCaches();
    else
        MmeEngineUnloadEffectFile(path);
    MmeReleaseEffectBindings(path);
    if (available)
        MmeRebindEffectAssignments(path);
}

void RefreshEffectViews()
{
    MmeDlgRefreshAssignments(true);
    if (g_mainWindow) {
        const RECT rect = {0, 0, 1, 1};
        InvalidateRect(g_mainWindow, &rect, FALSE);
    }
}

} // namespace

void MmeUiReloadAllEffects()
{
    ReloadEffects({}, true);
    RefreshEffectViews();
}

void MmeUiTickAutoReload()
{
    if (!g_autoReload || !g_context)
        return;

    struct FileCheck {
        std::uint64_t stamp = 0;
        bool changed = false;
    };
    const DWORD now = GetTickCount();
    std::map<std::string, FileCheck> files;
    std::vector<std::string> changed;
    for (const auto& entry : g_context->effects.bindings()) {
        const auto& binding = entry.second;
        if (binding->effectPath.empty() || now - binding->lastFileCheck < 100)
            continue;
        binding->lastFileCheck = now;
        const auto& path = binding->effectPath;
        auto [it, inserted] = files.try_emplace(path);
        auto& file = it->second;
        if (inserted)
            file.stamp = MmeEngineQueryFileStamp(path);
        if (file.stamp == binding->fileStamp) {
            binding->missingOnce = false;
            continue;
        }
        // Editors may briefly remove a file while replacing it.
        if (!file.stamp && binding->effect && !binding->missingOnce) {
            binding->missingOnce = true;
            continue;
        }
        binding->missingOnce = false;
        binding->fileStamp = file.stamp;
        if (!file.changed) {
            file.changed = true;
            changed.push_back(path);
        }
    }

    // Rebinding replaces entries in the owner map. Preserve first-use order.
    for (const auto& path : changed)
        ReloadEffects(path, files.at(path).stamp != 0);
    if (!changed.empty())
        RefreshEffectViews();
}

} // namespace mme
