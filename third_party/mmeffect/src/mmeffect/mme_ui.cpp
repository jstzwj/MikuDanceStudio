#include "mme_resources.h"
#include "mme_ui.h"

#include <cstring>
#include <map>
#include <string>
#include <vector>

#include <d3dx9.h>

// GDI+ (DllMain startup token; windows.h already included via mme_ui.h).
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
#include "mme_context.h"   // MmeContext full definition (ctx->effectEnabled etc.)

using namespace Gdiplus;

#include "mmhack_api.h"   // GetMMDMainWindow / IsEditMode (host queries)

namespace mme {

HINSTANCE g_hInst = nullptr;   // g_hInst (DAT_1800d9aa8)
ULONG_PTR g_gdiplusToken = 0;  // gdiplusToken (big-C 1897)

namespace {

HWND g_logWindow = nullptr;    // DAT_1800d99c8 (the modeless log dialog)
HHOOK g_logHook = nullptr;     // DAT_1800d99d0 (the log WH_GETMESSAGE hook)
HBRUSH g_logBrush = nullptr;   // DAT_1800da120 (CreateSolidBrush(0xffffff))

// [FUN_1800494b0 + FUN_1800490a0] the ini write-back of a [System] boolean
// ("true"/"false" values, the same literal pair the dialog's 40028 path
// writes). The original serializes through its IniFile object; the
// WritePrivateProfileStringA result is the same "[System] key=value" text the
// IniFile parser reads back (documented divergence).
void WriteIniBool(const char* key, bool value)
{
    if (g_iniPath.empty()) {
        return;
    }
    WritePrivateProfileStringA("System", key, value ? "true" : "false",
                               g_iniPath.c_str());
}

bool MenuChecked(UINT command)
{
    return g_menuState && (GetMenuState(g_menuState, command, MF_BYCOMMAND) & MF_CHECKED) != 0;
}

void SetMenuChecked(UINT command, bool checked)
{
    if (g_menuState)
        CheckMenuItem(g_menuState, command, MF_BYCOMMAND | (checked ? MF_CHECKED : MF_UNCHECKED));
}

void SyncEffectToggleMenu()
{
    const bool enabled = g_context && g_context->effectEnabled;
    SetMenuChecked(40006, enabled);
    SetMenuChecked(40020, enabled);
}

void SyncAutoReloadMenu()
{
    SetMenuChecked(40001, g_autoReload != 0);
}

void SyncAutoSaveMenu()
{
    SetMenuChecked(40022, g_emmAutoSave != 0);
}

void MmeLogMirrorCallback(const char* joinedText)
{
    if (g_logWindow == nullptr || joinedText == nullptr) {
        return;
    }
    HWND edit = GetDlgItem(g_logWindow, 0x3e9);   // control 1001
    if (edit == nullptr) {
        return;
    }
    int len = GetWindowTextLengthA(edit);
    SendMessageA(edit, EM_SETSEL, static_cast<WPARAM>(len), static_cast<LPARAM>(len));
    SendMessageA(edit, EM_REPLACESEL, 0, reinterpret_cast<LPARAM>(joinedText));
}

// The log dialog proc (DAT_180008c70; disassembly-verified): WM_INITDIALOG
// installs the WH_GETMESSAGE hook (FUN_180008bf0, DAT_1800d99d0), lays the
// edit out at (8,8,w-16,h-42) and the Close button at (w/2-38,h-29,76,23),
// sets both icons (WM_SETICON 0/1, resource 0x68) and backfills the history;
// WM_SIZE repeats the layout; WM_COMMAND 1/2 destroy; WM_DESTROY unhooks.
namespace {

LRESULT CALLBACK MmeLogGetMessageProc(int code, WPARAM wParam, LPARAM lParam)
{
    // [FUN_180008bf0]
    if (code >= 0 && wParam == 1 /*PM_REMOVE*/ && g_logWindow != nullptr) {
        MSG* message = reinterpret_cast<MSG*>(lParam);
        if (message != nullptr && message->message >= 0x100 &&
            message->message <= 0x109) {
            if (IsDialogMessageA(g_logWindow, message)) {
                message->message = 0;
                message->lParam = 0;
                message->wParam = 0;
            }
        }
    }
    return CallNextHookEx(g_logHook, code, wParam, lParam);
}

void MmeLogApplyLayout(HWND dlg, LONG width, LONG height)
{
    HWND edit = GetDlgItem(dlg, 0x3e9);   // 1001
    HWND close = GetDlgItem(dlg, 2);
    if (edit != nullptr) {
        MoveWindow(edit, 8, 8, width - 16, height - 42, TRUE);
    }
    if (close != nullptr) {
        MoveWindow(close, width / 2 - 38, height - 29, 76, 23, TRUE);
    }
}

} // namespace

INT_PTR CALLBACK MmeLogDlgProc(HWND dlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    (void)lParam;
    switch (msg) {
    case WM_INITDIALOG: {
        g_logHook = SetWindowsHookExA(WH_GETMESSAGE, MmeLogGetMessageProc,
                                      nullptr, GetCurrentThreadId());
        MmeSetLogMirror(MmeLogMirrorCallback);
        // Backfill the text accumulated before the window opened.
        {
            HWND edit = GetDlgItem(dlg, 0x3e9);   // control 1001
            std::string existing = MmeGetLogDialogText();
            if (edit != nullptr && !existing.empty()) {
                SendMessageA(edit, EM_SETSEL, 0, 0);
                SendMessageA(edit, EM_REPLACESEL, 0,
                             reinterpret_cast<LPARAM>(existing.c_str()));
            }
        }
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
        // The original paints the read-only log edit on a white background
        // (CreateSolidBrush(0xffffff) cached at DAT_1800da120).
        HDC dc = reinterpret_cast<HDC>(wParam);
        SetTextColor(dc, 0);
        SetBkColor(dc, 0xffffff);
        if (g_logBrush == nullptr) {
            g_logBrush = CreateSolidBrush(0xffffff);
        }
        return (INT_PTR)g_logBrush;
    }
    case WM_COMMAND:
        // [0x180008d34] ids 1 and 2 destroy the modeless window.
        if (LOWORD(wParam) == 1 || LOWORD(wParam) == 2) {
            DestroyWindow(dlg);
            return TRUE;
        }
        break;
    case WM_DESTROY:
        if (g_logHook != nullptr) {
            UnhookWindowsHookEx(g_logHook);
            g_logHook = nullptr;
        }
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

// [FUN_180055800] the keyboard hook: Ctrl+Shift+E posts WM_COMMAND(40006).
LRESULT CALLBACK MmeKeyboardHookProc(int code, WPARAM wParam, LPARAM lParam)
{
    if (code >= 0 && wParam == 0x45 /* 'E' */) {
        SHORT ctrl = GetAsyncKeyState(0x11);
        if (ctrl < 0) {
            SHORT shift = GetAsyncKeyState(0x10);
            if (shift < 0 && (lParam & 0xc0000000) == 0 && g_mainWindow != nullptr) {
                PostMessageA(g_mainWindow, WM_COMMAND, 40006, 0);
            }
        }
    }
    return CallNextHookEx(MmeUiGetKeyboardHook(), code, wParam, lParam);
}

// --- [FUN_180055b10] the mouse tail -----------------------------------------
// WM_MOUSEMOVE / button-down messages recompute the NDC cursor position from
// the BeginScene viewport (x: (px - vpX)*2/vpW - 1, y: negated), the button
// downs record {x, y, 1.0, frameTimeBase} and the ups zero the button's z
// slot. Constants byte-verified: DAT_1800b9bb8 = 2.0, DAT_1800b9bb0 = 1.0,
// DAT_1800b9ba0 = the sign mask, DAT_1800b5b28 = 1.0f.
void MmeMouseUpdateNdc(LPARAM lParam)
{
    UINT width = g_beginViewport.Width != 0 ? g_beginViewport.Width : 1;
    UINT height = g_beginViewport.Height != 0 ? g_beginViewport.Height : 1;
    int px = (int)(unsigned short)LOWORD(lParam) - (int)g_beginViewport.X;
    int py = (int)(unsigned short)HIWORD(lParam) - (int)g_beginViewport.Y;
    double x = (double)px * 2.0 / (double)width - 1.0;
    double y = (double)py * 2.0 / (double)height - 1.0;
    g_mouseX = static_cast<float>(x);
    g_mouseY = -static_cast<float>(y);   // the xorpd sign flip of 0x1800b9ba0
}

void MmeMouseTail(HWND window, UINT msg, LPARAM lParam)
{
    (void)window;
    switch (msg) {
    case WM_MOUSEMOVE:       // 0x200
    case WM_LBUTTONDOWN:     // 0x201
    case WM_RBUTTONDOWN:     // 0x204
    case WM_MBUTTONDOWN:     // 0x207
        MmeMouseUpdateNdc(lParam);
        break;
    default:
        break;               // other messages keep the stored position
    }
    switch (msg) {
    case WM_LBUTTONDOWN:     // 0x201 -> DAT_1800d9bc8/bcc/bd0/bd4
        g_mouseClickPos[0][0] = g_mouseX;
        g_mouseClickPos[0][1] = g_mouseY;
        g_mouseClickZ[0] = 1.0f;            // DAT_1800b5b28
        g_mouseClickTime[0] = g_effectTime.time;   // DAT_1800d9904
        break;
    case WM_LBUTTONUP:       // 0x202
        g_mouseClickZ[0] = 0.0f;
        break;
    case WM_RBUTTONDOWN:     // 0x204 -> DAT_1800d9bd8/bdc/be0/be4
        g_mouseClickPos[1][0] = g_mouseX;
        g_mouseClickPos[1][1] = g_mouseY;
        g_mouseClickZ[1] = 1.0f;
        g_mouseClickTime[1] = g_effectTime.time;
        break;
    case WM_RBUTTONUP:       // 0x205
        g_mouseClickZ[1] = 0.0f;
        break;
    case WM_MBUTTONDOWN:     // 0x207 -> DAT_1800d9be8/bec/bf0/bf4
        g_mouseClickPos[2][0] = g_mouseX;
        g_mouseClickPos[2][1] = g_mouseY;
        g_mouseClickZ[2] = 1.0f;
        g_mouseClickTime[2] = g_effectTime.time;
        break;
    case WM_MBUTTONUP:       // 0x208
        g_mouseClickZ[2] = 0.0f;
        break;
    default:
        break;
    }
}

// --- [FUN_180055b10] the main-window subclass proc --------------------------
// Structure: the main window alone dispatches WM_COMMAND (0x104 -> menu
// reinstall, 40001/40002/40003/40004/40005/40006/40022; 0x9c47..0x9c55 -
// including 40020, the EN "Enable Effect" id, which the original dispatch
// ignores - fall through); the mouse tail runs for every subclassed window
// (the main window and the BeginScene "drawn" window); everything reaches
// CallWindowProc.
LRESULT CALLBACK MmeMainWindowProc(HWND window, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_COMMAND && window == g_mainWindow) {
        MmeContext* ctx = g_context;
        switch (LOWORD(wParam)) {
        case 0x104:   // the host language menu item: re-probe with the flip
            MmeUiUninstallMenu();
            MmeUiInstallHooks(true);
            break;
        case 40001: { // 0x9c41 - Auto Reload (GetMenuState-driven flip)
            g_autoReload = !MenuChecked(40001);
            SyncAutoReloadMenu();
            break;
        }
        case 40002:   // 0x9c42 - Log Window
            MmeUiOpenLogWindow();
            return 0;
        case 40003: { // 0x9c43 - About MikuMikuEffect (MessageBoxIndirectA,
                      // MB_USERICON 0x68, DAT_1800b5708/b5740)
            std::string text = "MikuMikuEffect ver0.37 in MikuMikuDance\n(by ";
            // 0x1800b5708+32: Shift-JIS author name (95 91 97 CD 89 EE 93 FC
            // 82 6F), byte-verified against the original About text.
            text += "\x95\x91\x97\xcd\x89\xee\x93\xfc\x82\x6f";
            text += ")";
            MSGBOXPARAMSA params;
            memset(&params, 0, sizeof(params));
            params.cbSize = sizeof(params);
            params.hwndOwner = g_mainWindow;
            params.hInstance = g_hInst;
            params.lpszText = text.c_str();
            params.lpszCaption = "About MikuMikuEffect";
            params.dwStyle = MB_USERICON;               // 0x80
            params.lpszIcon = MAKEINTRESOURCEA(IDI_MME_APP);
            MessageBoxIndirectA(&params);
            return 0;
        }
        case 40004:   // 0x9c44 - Reload All (FUN_18002def0)
            MmeUiReloadAllEffects();
            return 0;
        case 40005:   // 0x9c45 - open the assignment dialog
            MmeUiOpenAssignmentDialog();
            return 0;
        case 40006: { // 0x9c46 - Enable Effect (JP menu + the hotkey post)
            if (ctx != nullptr) {
                ctx->effectEnabled = !MenuChecked(40006);
            }
            SyncEffectToggleMenu();
            return 0;
        }
        case 40020:   // 0x9c54 - Enable Effect (the EN menu id): the original
                      // sub_180055b10 dispatch (0x180055bf0 switch) has no
                      // 0x9c54 case, so the command falls through to the mouse
                      // tail and the stored proc untouched. Pass it through
                      // (the menu item exists but the dispatch is a no-op).
            break;
        case 40022: { // 0x9c56 - Auto Save Mapping File + the ini write-back
            unsigned char previous = g_emmAutoSave;
            g_emmAutoSave = !MenuChecked(40022);
            SyncAutoSaveMenu();
            if (previous != g_emmAutoSave) {
                WriteIniBool("EMMAutoSave", g_emmAutoSave != 0);
            }
            return 0;
        }
        default:      // 0x9c47..0x9c55 and everything else: pass through
            break;
        }
    }
    MmeMouseTail(window, msg, lParam);
    // [tail 0x180056136] the main window calls its stored proc; the offscreen
    // window calls DAT_1800d9b18 when present, otherwise returns 0.
    if (window == g_mainWindow) {
        return CallWindowProcA(reinterpret_cast<WNDPROC>(g_mainOriginalWndProc),
                               window, msg, wParam, lParam);
    }
    if (window == g_offscreenWindow && g_offscreenOriginalWndProc != 0) {
        return CallWindowProcA(reinterpret_cast<WNDPROC>(g_offscreenOriginalWndProc),
                               window, msg, wParam, lParam);
    }
    return 0;
}

} // namespace

// Process lifetime is explicit now that the engine is linked into the host.
void MmeUiInitializeRuntime(HINSTANCE instance)
{
    if (g_hInst != nullptr) return;
    g_hInst = instance;
    GdiplusStartupInput startupInput;
    GdiplusStartup(&g_gdiplusToken, &startupInput, nullptr);
}

void MmeUiShutdownRuntime()
{
    if (g_gdiplusToken != 0) {
        GdiplusShutdown(g_gdiplusToken);
        g_gdiplusToken = 0;
    }
    g_hInst = nullptr;
}

// ---------------------------------------------------------------------------
// Entry points
// ---------------------------------------------------------------------------

HHOOK MmeUiGetKeyboardHook()
{
    return g_cbtHook;
}

void MmeUiInstallOffscreenSubclass(HWND drawnWindow)
{
    // [OnBeginScene L46-61 / big-C 70544-70551] swap the subclass on the
    // drawn window (the same 0x180055b10 proc as the main window).
    if (drawnWindow == nullptr) {
        return;
    }
    if (g_offscreenWindow == drawnWindow) {
        return;
    }
    if (g_offscreenWindow != nullptr && g_offscreenOriginalWndProc != 0) {
        SetWindowLongPtrA(g_offscreenWindow, GWLP_WNDPROC, g_offscreenOriginalWndProc);
        g_offscreenOriginalWndProc = 0;
        g_offscreenWindow = nullptr;
    }
    if (drawnWindow != nullptr) {
        g_offscreenWindow = drawnWindow;
        LONG_PTR previous = GetWindowLongPtrA(drawnWindow, GWLP_WNDPROC);
        if (previous != reinterpret_cast<LONG_PTR>(MmeMainWindowProc)) {
            g_offscreenOriginalWndProc = previous;
            SetWindowLongPtrA(drawnWindow, GWLP_WNDPROC,
                              reinterpret_cast<LONG_PTR>(MmeMainWindowProc));
        }
    }
}

bool MmeUiInstallHooks(bool invertLanguageFlag)
{
    // [FUN_180055890] the original derefs DAT_1800d9b00 unconditionally; the
    // null guard keeps a host without a main window alive (divergence guard).
    if (g_mainWindow == nullptr) {
        return true;
    }

    // [Initialize 0x180056873-0x18005687a] subclass the main window with
    // 0x180055b10 BEFORE the menu install runs (sub_180055890 is called at
    // 0x180056882, after the SetWindowLongPtrA pair; the subclass also
    // survives the menu-install early-outs, like the original). The original
    // subclasses exactly once - the 0x104 language reinstall only re-runs the
    // menu install - so the already-installed probe (the same pattern as
    // MmeUiInstallOffscreenSubclass) keeps the reinstall path from chaining
    // the proc onto itself.
    if (GetWindowLongPtrA(g_mainWindow, GWLP_WNDPROC) !=
        reinterpret_cast<LONG_PTR>(MmeMainWindowProc)) {
        g_mainOriginalWndProc = SetWindowLongPtrA(
            g_mainWindow, GWLP_WNDPROC,
            reinterpret_cast<LONG_PTR>(MmeMainWindowProc));
    }

    HMENU menu = GetMenu(g_mainWindow);
    if (menu == nullptr) {
        return true;   // [L69690] no menu bar: the install no-ops
    }

    // Language resolve [L69691-69735].
    bool japanese = true;
    if (g_englishModeFn != nullptr) {
        japanese = g_englishModeFn() == 0;      // DAT_1800d99dd = (english == 0)
    } else {
        char text[32];
        memset(text, 0, sizeof(text));
        // [0x180055938/0x180055960] GetMenuStringA(menu, 0x104, ..., 0x20, 0)
        // If it succeeds and strstr finds "English", v4=1=Japanese. MMD's language menu shows
        // the language to switch to: English means the current UI is Japanese, so load Japanese menus
        // 101/0x65; only a successful probe without "English" (a Japanese item, meaning English UI) loads
        // English menus 107/0x6b. This agrees with v4 (=byte_1800D99DD, 1=Japanese).
        if (GetMenuStringA(menu, 0x104, text, 0x20, MF_BYCOMMAND) != 0) {
            japanese = strstr(text, "English") != nullptr;
        }
        // Divergence guard: when the 0x104 probe is unavailable the original
        // returns 0 and skips the install entirely (0x180055940); the port
        // keeps the Japanese default and installs so a host without that menu
        // still gets the MMEffect menu.
    }
    if (invertLanguageFlag) {
        japanese = !japanese;                    // [L69733-69735]
    }
    g_uiJapaneseFlag = japanese ? 1 : 0;

    // [L69736-69745] LoadMenuA(0x65 = 101 JP / 0x6b = 107 EN).
    unsigned int menuId = japanese ? IDR_MME_MENU_JP : IDR_MME_MENU_EN;
    g_menuState = LoadMenuA(g_hInst, MAKEINTRESOURCEA(menuId));
    if (g_menuState == nullptr) {
        return true;   // keep Initialize alive; the UI stays uninstalled
    }

    // [L69740-69758] the popup record: fMask 0x146 =
    // MIIM_FTYPE|MIIM_STRING|MIIM_SUBMENU|MIIM_ID (no MIIM_STATE);
    // MFT_RIGHTJUSTIFY + wID 0x65/0x6b.
    MENUITEMINFOA info;
    memset(&info, 0, sizeof(info));
    info.cbSize = sizeof(info);
    info.fMask = MIIM_FTYPE | MIIM_STRING | MIIM_SUBMENU | MIIM_ID;  // 0x146
    info.fType = MFT_RIGHTJUSTIFY;               // 0x4000 - right end of the bar
    info.wID = japanese ? 0x65 : 0x6b;           // the Cleanup DeleteMenu ids
    info.dwTypeData = const_cast<LPSTR>("MMEffect");
    info.cch = 8;
    info.hSubMenu = g_menuState;
    if (!InsertMenuItemA(menu, 100, TRUE, &info)) {
        return true;
    }

    // [L69760-69774] the toggle checkmarks.
    SyncAutoReloadMenu();     // 40001 <- DAT_1800d72e1 (g_autoReload)
    SyncAutoSaveMenu();       // 40022 <- g_bAutoSave (g_emmAutoSave)
    DrawMenuBar(g_mainWindow);

    // [Initialize 70061] SetWindowsHookExA(2 /*WH_KEYBOARD*/, FUN_180055800,
    // NULL, current thread). (The analysis notes label it "WH_CBT"; hook id 2
    // is WH_KEYBOARD and the proc body matches a keyboard filter.)
    if (g_cbtHook == nullptr) {
        g_cbtHook = SetWindowsHookExA(WH_KEYBOARD, MmeKeyboardHookProc, nullptr,
                                      GetCurrentThreadId());
    }
    return true;
}

void MmeUiUninstallMenu()
{
    // [FUN_180055ab0] DeleteMenu(0x65) + DeleteMenu(0x6b) + DrawMenuBar.
    if (g_mainWindow == nullptr) {
        return;
    }
    HMENU menu = GetMenu(g_mainWindow);
    if (menu != nullptr) {
        DeleteMenu(menu, 0x65, MF_BYCOMMAND);
        DeleteMenu(menu, 0x6b, MF_BYCOMMAND);
    }
    g_menuState = nullptr;
    DrawMenuBar(g_mainWindow);
}

void MmeUiShutdown()
{
    // Modeless dialogs first (their WM_DESTROY unregisters the log mirror /
    // the WH_GETMESSAGE hook of the assignment dialog).
    if (g_logWindow != nullptr) {
        HWND log = g_logWindow;
        g_logWindow = nullptr;
        DestroyWindow(log);
    }
    MmeDlgCloseAssignmentDialog();
}

void MmeUiOpenLogWindow()
{
    // [FUN_180008fc0]
    if (g_logWindow != nullptr) {
        SetFocus(g_logWindow);
        return;
    }
    g_logWindow = CreateDialogParamA(g_hInst, MAKEINTRESOURCEA(IDD_MME_LOG), g_mainWindow,
                                     MmeLogDlgProc, 0);
    if (g_logWindow == nullptr) {
        return;
    }
    HWND edit = GetDlgItem(g_logWindow, 0x3e9);   // 1001
    // [L8687-8688] EM_GETLINECOUNT(0xba) -> EM_LINESCROLL(0xb6, 0, count):
    // scroll the log edit to its last line.
    LRESULT lines = SendMessageA(edit, EM_GETLINECOUNT, 0, 0);
    SendMessageA(edit, EM_LINESCROLL, 0, static_cast<LPARAM>(lines));
    ShowWindow(g_logWindow, SW_SHOW);             // [L8689] 5 = SW_SHOW
    UpdateWindow(g_logWindow);                    // [L8690]
    SetFocus(g_logWindow);                        // [L8693]
}

void MmeUiOpenAssignmentDialog()
{
    // [FUN_180055b10 40005] CreateDialogParamA(108) - mme_dlg owns the proc.
    MmeDlgOpenAssignmentDialog();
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
    if (!g_autoReload || !g_ownerManager)
        return;

    struct FileCheck {
        std::uint64_t stamp = 0;
        bool changed = false;
    };
    const DWORD now = GetTickCount();
    std::map<std::string, FileCheck> files;
    std::vector<std::string> changed;
    for (const auto& entry : g_ownerManager->bindings) {
        auto* binding = entry.second;
        if (!binding || binding->effectPath.empty() || now - binding->lastFileCheck < 100)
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
