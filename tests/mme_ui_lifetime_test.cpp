#include "effect_engine.h"
#include "ini_file.h"
#include "mme_abi.h"
#include "mme_context.h"
#include "mme_dlg.h"
#include "mme_globals.h"
#include "mme_host_api.h"
#include "mme_native_oracle.hpp"
#include "mme_ui.h"
#include "mikudancestudio/globals.hpp"
#include "mikudancestudio/mmd_app.hpp"

#include <commctrl.h>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <wrl/client.h>

extern "C" int OracleInitialize(IDirect3DDevice9*);
extern "C" void OracleCleanup(IDirect3DDevice9*);

namespace {
using namespace mme;
using Microsoft::WRL::ComPtr;

void Check(bool ok, const char* message)
{
    if (!ok)
        throw std::runtime_error(message);
}

constexpr LRESULT forwarded = 123;
constexpr wchar_t hostClass[] = L"MMEffectLifetimeTest";

LRESULT CALLBACK HostProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_COMMAND) {
        if (LOWORD(wParam) == 260) {
            auto& language = mikudancestudio::g_Block->state.englishUI;
            language = !language;
            ModifyMenuA(GetMenu(window), 260, MF_BYCOMMAND | MF_STRING, 260,
                        language ? "Japanese" : "English");
        }
        return forwarded;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

struct Window {
    HWND handle = CreateWindowW(hostClass, L"", WS_OVERLAPPEDWINDOW, 0, 0, 160, 128,
                                nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    Window() { Check(handle != nullptr, "create hidden host window"); }
    ~Window() { if (handle) DestroyWindow(handle); }

    bool restored() const {
        return GetWindowLongPtrW(handle, GWLP_WNDPROC) == reinterpret_cast<LONG_PTR>(HostProc);
    }

    LRESULT command(UINT id) const { return SendMessageW(handle, WM_COMMAND, id, 0); }
};

HMENU Popup(HWND window, UINT id)
{
    const auto bar = GetMenu(window);
    MENUITEMINFOA item{};
    item.cbSize = sizeof(item);
    item.fMask = MIIM_ID | MIIM_SUBMENU | MIIM_FTYPE;
    Check(GetMenuItemCount(bar) == 2 && GetMenuItemInfoA(bar, 1, TRUE, &item) &&
          item.wID == id && item.hSubMenu && (item.fType & MFT_RIGHTJUSTIFY),
          "one localized MMEffect popup at the end of the menu bar");
    return item.hSubMenu;
}

void CheckReleased(HHOOK previous)
{
    Check(previous && !MmeUiGetKeyboardHook() && !UnhookWindowsHookEx(previous),
          "the previous thread hook was actually uninstalled");
}

void TestWindows()
{
    Window main, first, second;
    MmeContext context(nullptr);
    g_context = &context;
    Check(MmeUiAttach(main.handle, nullptr), "a host without a menu still installs the keyboard hook");
    const auto noMenu = MmeUiGetKeyboardHook();
    MmeUiDetach();
    CheckReleased(noMenu);
    Check(main.restored(), "restore the menu-less host procedure");

    const auto bar = CreateMenu();
    Check(bar && SetMenu(main.handle, bar), "create menu bar");
    Check(!MmeUiAttach(main.handle, nullptr) && !main.restored() && !MmeUiGetKeyboardHook(),
          "missing language export and caption fails after subclassing, before keyboard installation");
    Check(AppendMenuA(bar, MF_STRING, 260, "English"), "set host language caption");
    Check(MmeUiAttach(main.handle, nullptr), "retry after language detection failure");
    const auto hook = MmeUiGetKeyboardHook();
    Check(hook && MmeUiAttach(main.handle, nullptr) && MmeUiGetKeyboardHook() == hook,
          "retry preserves the installed hook");
    const auto japanese = Popup(main.handle, 101);
    Check(main.command(40001) == 0 && !g_autoReload &&
          !(GetMenuState(japanese, 40001, MF_BYCOMMAND) & MF_CHECKED), "consume auto reload");
    char directory[MAX_PATH]{};
    char path[MAX_PATH]{};
    Check(GetTempPathA(MAX_PATH, directory) && GetTempFileNameA(directory, "mme", 0, path),
          "temporary settings file");
    struct SettingsFile {
        const char* path;
        ~SettingsFile() { DeleteFileA(path); }
    } temporary{path};
    std::ofstream(path) << "[Other]\nA = 1\n[System]\nEMMAutoSave=true\nEMMAutoSave=true\n";
    MmeLoadSettings(path);
    Check(main.command(40022) == 0 && !g_emmAutoSave, "consume auto save");
    std::ifstream saved(path, std::ios::binary);
    Check(std::string(std::istreambuf_iterator<char>(saved), {}) ==
          "[Other]\r\nA = 1\r\n\r\n[System]\r\nEMMAutoSave = false\r\nEMMAutoSave = true\r\n\r\n",
          "the main menu rewrites just the first matching key in document order");
    saved.close();
    Check(main.command(40006) == 0 && !context.effectEnabled, "toggle the Japanese effect command");
    Check(main.command(40004) == forwarded, "reload also reaches the host");
    Check(main.command(260) == forwarded && MmeIsEnglishUiMode(), "switch to English");
    const auto english = Popup(main.handle, 107);
    Check(!(GetMenuState(english, 40001, MF_BYCOMMAND) & MF_CHECKED) &&
          !(GetMenuState(english, 40022, MF_BYCOMMAND) & MF_CHECKED), "carry settings across languages");
    context.effectEnabled = true;
    Check(main.command(40020) == forwarded && context.effectEnabled, "English menu command passes through");
    Check(main.command(40006) == 0 && !context.effectEnabled &&
          (GetMenuState(english, 40020, MF_BYCOMMAND) & MF_CHECKED),
          "the keyboard command only targets 40006, even in English");
    Check(main.command(260) == forwarded && !MmeIsEnglishUiMode() &&
          MmeUiGetKeyboardHook() == hook, "language changes never reinstall the hook");
    Popup(main.handle, 101);

    g_beginViewport = {10, 20, 100, 80, 0, 1};
    g_effectTime.time = 7;
    SendMessageW(main.handle, WM_LBUTTONDOWN, 0, MAKELPARAM(35, 40));
    const auto& left = g_mouse.buttons[0];
    Check(left.x == -0.5f && left.y == 0.5f && left.z == 1 && left.w == 7, "left press in viewport");
    MmeUiSetDrawnWindow(first.handle);
    MmeUiSetDrawnWindow(first.handle);
    SendMessageW(main.handle, WM_LBUTTONUP, 0, 0);
    SendMessageW(main.handle, WM_MOUSEMOVE, 0, MAKELPARAM(60, 60));
    Check(left.z == 1 && g_mouse.x == -0.5f && g_mouse.y == 0.5f, "ignore the inactive main view");
    Check(first.command(40001) == forwarded && !g_autoReload, "floating view forwards menu commands");
    SendMessageW(first.handle, WM_LBUTTONUP, 0, MAKELPARAM(80, 80));
    Check(left.z == 0 && left.x == -0.5f && left.w == 7, "release preserves the original press");
    MmeUiSetDrawnWindow(second.handle);
    Check(first.restored() && !second.restored(), "replace the drawn window");
    SendMessageW(second.handle, WM_RBUTTONDOWN, 0, MAKELPARAM(110, 100));
    Check(g_mouse.buttons[1].x == 1 && g_mouse.buttons[1].y == -1, "second drawn window receives input");
    DestroyWindow(second.handle);
    second.handle = nullptr;
    SendMessageW(main.handle, WM_MBUTTONDOWN, 0, MAKELPARAM(60, 60));
    Check(g_mouse.x == 0 && g_mouse.y == 0 && g_mouse.buttons[2].z == 1, "destroying a view restores main input");
    MmeUiSetDrawnWindow(first.handle);
    MmeUiSetDrawnWindow(main.handle);
    Check(first.restored(), "drawing in the main window detaches the floating view");
    MmeUiSetDrawnWindow(first.handle);
    MmeUiDetach();
    MmeUiDetach();
    CheckReleased(hook);
    Check(main.restored() && first.restored() && GetMenuItemCount(bar) == 1,
          "repeated detach restores both host procedures and removes only our popup");
    // The export takes precedence over the menu caption. A new lifetime must
    // not inherit the old main window's hook after WM_NCDESTROY.
    Window replacement;
    auto nextBar = CreateMenu();
    Check(nextBar && AppendMenuA(nextBar, MF_STRING, 260, "English") &&
          SetMenu(replacement.handle, nextBar), "install replacement host bar");
    Check(MmeUiAttach(replacement.handle, [] { return 1; }), "attach using English export");
    Popup(replacement.handle, 107);
    const auto replacementHook = MmeUiGetKeyboardHook();
    DestroyWindow(replacement.handle);
    replacement.handle = nullptr;
    CheckReleased(replacementHook);
    MmeUiDetach();
    g_context = nullptr;
}

int TestSettings(IDirect3DDevice9* device, const Window& main, const char* directory, const char* dll)
{
    // The reference resolves MMEffect.ini relative to its host executable.
    wchar_t module[MAX_PATH]{};
    Check(GetModuleFileNameW(nullptr, module, MAX_PATH) &&
          std::filesystem::equivalent(std::filesystem::path(module).parent_path(), directory),
          "settings host must run from the temporary directory");
    std::unique_ptr<NativeMmeOracle> engine;
    if (dll)
        engine = std::make_unique<NativeMmeOracle>(dll);
    SetMmeOracle(engine.get());
    struct Session {
        IDirect3DDevice9* device;
        ~Session() {
            OracleCleanup(device);
            SetMmeOracle(nullptr);
        }
    } session{device};
    Check(OracleInitialize(device) == 1 && !main.restored() && GetMenuItemCount(GetMenu(main.handle)) == 2,
          "install menus before a standard effect exists");

    main.command(40022);
    const auto ini = std::filesystem::path(directory) / "MMEffect.ini";
    std::filesystem::copy_file(ini, ini.parent_path() / "auto-save.ini");
    const auto dialog = engine ? engine->CreateAssignmentDialog(main.handle)
                               : MmeDlgCreateAssignmentDialog(GetModuleHandleW(nullptr), main.handle);
    Check(dialog && GetMenuState(GetMenu(dialog), 40028, MF_BYCOMMAND) != UINT(-1),
          "open the hidden assignment dialog");
    SendMessageW(dialog, WM_COMMAND, 40028, 0);
    DestroyWindow(dialog);
    return 0;
}

int TestDevice(const char* directory = nullptr, const char* dll = nullptr)
{
    Window main, floating;
    auto bar = CreateMenu();
    Check(bar && AppendMenuA(bar, MF_STRING, 260, "English") && SetMenu(main.handle, bar), "host menu");
    ComPtr<IDirect3D9> api;
    api.Attach(Direct3DCreate9(D3D_SDK_VERSION));
    D3DPRESENT_PARAMETERS pp{};
    pp.BackBufferWidth = pp.BackBufferHeight = 64;
    pp.BackBufferFormat = D3DFMT_A8R8G8B8;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.hDeviceWindow = main.handle;
    pp.Windowed = TRUE;
    ComPtr<IDirect3DDevice9> device;
    if (!api || FAILED(api->CreateDevice(0, D3DDEVTYPE_HAL, main.handle,
            D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &device))) {
        std::puts("SKIP: HAL unavailable");
        return 77;
    }

    auto* raw = device.Get();
    MmeHostSetMainWindow(main.handle);
    if (directory)
        return TestSettings(raw, main, directory, dll);
    Check(Initialize(raw) == 1 && g_context && !g_standardEffect.effect,
          "a missing standard effect leaves a pending device context");
    const auto hook = MmeUiGetKeyboardHook();
    Popup(main.handle, 101);
    auto dialog = MmeDlgCreateAssignmentDialog(GetModuleHandleW(nullptr), main.handle);
    Check(dialog && Initialize(raw) == 1 && !IsWindow(dialog) && MmeUiGetKeyboardHook() == hook,
          "retry closes the old assignment editor without installing a second hook");
    Popup(main.handle, 101);

    using CreateEffect = HRESULT (WINAPI*)(IDirect3DDevice9*, LPCVOID, UINT, const D3DXMACRO*,
        ID3DXInclude*, DWORD, ID3DXEffectPool*, ID3DXEffect**, ID3DXBuffer**);
    const auto library = GetModuleHandleW(sizeof(void*) == 8 ? L"d3dx9_43.dll" : L"d3dx9_32.dll");
    const auto create = reinterpret_cast<CreateEffect>(GetProcAddress(library, "D3DXCreateEffect"));
    const char source[] = "float4x4 matWorld; technique T { pass P {} }";
    ComPtr<ID3DXEffect> effect;
    Check(library && create && SUCCEEDED(create(raw, source, sizeof(source) - 1, nullptr, nullptr,
          0, nullptr, &effect, nullptr)), "compile the standard effect");
    MmeHostSetStandardEffect(effect.Get());
    MmeHostSetDrawnWindow(floating.handle);
    SendMessageW(main.handle, WM_LBUTTONDOWN, 0, MAKELPARAM(32, 32));
    Check(g_mouse.buttons[0].z == 1, "press before retry");
    Check(MmeHostBeginScene(raw, 0) == S_OK && g_standardEffect.effect == effect.Get() &&
          g_standardEffect.handles[kParamMatWorld] && g_mouse.buttons[0].z == 0 &&
          MmeUiGetKeyboardHook() == hook && !floating.restored(), "retry through the real BeginScene");
    Check(MmeHostEndScene(raw) == S_OK, "finish first frame");
    D3DSURFACE_DESC desc{};
    Check(MmeEngineFallbackTarget() && SUCCEEDED(MmeEngineFallbackTarget()->GetDesc(&desc)) &&
          desc.Width == 16 && desc.Height == 16 && desc.Format == D3DFMT_X8R8G8B8, "fallback target");
    MmeHostOnLostDevice(raw);
    Check(!MmeEngineFallbackTarget() && MmeUiGetKeyboardHook() == hook, "device loss keeps the UI");
    Check(SUCCEEDED(raw->Reset(&pp)), "reset after releasing the default pool");
    MmeHostOnResetDevice(raw);
    Check(MmeEngineFallbackTarget() && MmeUiGetKeyboardHook() == hook, "restore target without a new hook");
    dialog = MmeDlgCreateAssignmentDialog(GetModuleHandleW(nullptr), main.handle);
    Check(dialog != nullptr, "open the assignment editor before cleanup");
    MmeHostDestroyDevice(raw);
    CheckReleased(hook);
    Check(!IsWindow(dialog) && !g_context && !g_standardEffect.effect &&
          !g_standardEffect.handles[kParamMatWorld] && !MmeEngineFallbackTarget() &&
          main.restored() && floating.restored() && GetMenuItemCount(bar) == 1, "release the device state");

    MmeHostSetMainWindow(main.handle);
    MmeHostSetStandardEffect(effect.Get());
    Check(MmeHostBeginScene(raw, 0) == S_OK && floating.restored() &&
          MmeHostEndScene(raw) == S_OK, "a new device lifetime starts without a stale floating window");
    const auto next = MmeUiGetKeyboardHook();
    MmeHostDestroyDevice(raw);
    CheckReleased(next);
    return 0;
}
} // namespace

int main(int argc, char** argv)
{
    auto app = std::make_unique<mikudancestudio::MMDApp>();
    std::memset(&app->state, 0, sizeof app->state);
    mikudancestudio::g_Block = app.get();
    const auto instance = GetModuleHandleW(nullptr);
    WNDCLASSW wc{};
    wc.hInstance = instance;
    wc.lpszClassName = hostClass;
    wc.lpfnWndProc = HostProc;
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_LISTVIEW_CLASSES | ICC_TAB_CLASSES};
    if (!RegisterClassW(&wc) || !InitCommonControlsEx(&controls))
        return 1;
    MmeHostInitializeRuntime(instance);
    int result = 0;
    try {
        if (argc >= 3 && std::strcmp(argv[1], "--settings") == 0)
            result = TestDevice(argv[2], argc >= 4 ? argv[3] : nullptr);
        else if (argc > 1)
            result = TestDevice();
        else
            TestWindows();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "MMEffect lifetime: %s\n", e.what());
        result = 1;
    }
    MmeHostShutdownRuntime();
    mikudancestudio::g_Block = nullptr;
    return result;
}
