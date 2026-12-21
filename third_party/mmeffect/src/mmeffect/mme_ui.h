#pragma once

#include <windows.h>
#include <utility>

namespace mme {

// Hooks belong to the GUI thread. Dialogs and the device have different lifetimes.
class ThreadHook {
public:
    ThreadHook() = default;
    ThreadHook(const ThreadHook&) = delete;
    ThreadHook& operator=(const ThreadHook&) = delete;
    ~ThreadHook() { reset(); }

    void install(int type, HOOKPROC proc) {
        if (!handle_)
            handle_ = SetWindowsHookExA(type, proc, nullptr, GetCurrentThreadId());
    }

    void reset() {
        if (auto handle = std::exchange(handle_, nullptr))
            UnhookWindowsHookEx(handle);
    }

    HHOOK get() const { return handle_; }
    LRESULT routeDialog(HWND dialog, int code, WPARAM action, LPARAM data) const;

private:
    HHOOK handle_ = nullptr;
};

extern HINSTANCE g_hInst;
void MmeUiInitializeRuntime(HINSTANCE instance);
void MmeUiShutdownRuntime();

using EnglishModeFn = int (__cdecl*)();
bool MmeUiAttach(HWND mainWindow, EnglishModeFn language);
void MmeUiSetDrawnWindow(HWND drawnWindow);
HHOOK MmeUiGetKeyboardHook();
void MmeUiCloseDialogs();
void MmeUiDetach();

void MmeUiReloadAllEffects();
void MmeUiTickAutoReload();

} // namespace mme
