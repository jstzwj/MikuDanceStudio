#include "d3d9_device_fixture.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"

#include <cstdio>
#include <memory>

using namespace mikudancestudio;

struct UnavailableDevice : SnapshotDeviceFixture {
    UnavailableDevice() : SnapshotDeviceFixture(nullptr) {}
    unsigned resets = 0;
    bool requestedFullscreen = false;

    HRESULT STDMETHODCALLTYPE Reset(D3DPRESENT_PARAMETERS* parameters) override {
        if (++resets == 1)
            requestedFullscreen = !parameters->Windowed;
        return D3DERR_DEVICELOST;
    }
};

int main() {
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"FullscreenWindowTest";
    if (!RegisterClassW(&wc))
        return 1;
    HMENU menu = CreateMenu();
    if (!menu || !AppendMenuW(menu, MF_STRING, 1, L"File"))
        return 1;
    // The client edge keeps the fullscreen client area smaller than the back buffer.
    HWND window = CreateWindowExW(WS_EX_CLIENTEDGE | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
                                  wc.lpszClassName, L"Fullscreen test", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                  60, 60, 320, 240, nullptr, menu, wc.hInstance, nullptr);
    WINDOWPLACEMENT before{sizeof(WINDOWPLACEMENT)};
    if (!window || !GetWindowPlacement(window, &before) ||
        !(GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOPMOST))
        return 1;

    auto app = std::make_unique<MMDApp>();
    auto renderer = std::make_unique<D3DRenderer>();
    app->state = {};
    app->InitDefaults();
    app->Hwnd() = window;
    app->Renderer() = renderer.get();
    renderer->screenWidth = 320;
    renderer->screenHeight = 240;
    app->ViewportRect() = {10, 20, 300, 200};
    app->FullscreenMode() = 1;
    ApplyFullscreenWindowState(app.get());
    const RECT screen{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    RECT rect{};
    RECT client{};
    auto& pp = renderer->presentParameters;
    const bool entered =
        GetWindowRect(window, &rect) && EqualRect(&rect, &screen) &&
        GetClientRect(window, &client) && client.right < screen.right &&
        client.bottom < screen.bottom && EqualRect(&app->ViewportRect(), &client) &&
        GetMenu(window) == nullptr &&
        !(GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOPMOST) && !pp.Windowed &&
        pp.BackBufferWidth == screen.right && pp.BackBufferHeight == screen.bottom;

    // Make leaving fullscreen exercise its own Z-order change.
    if (!SetWindowPos(window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE))
        return 1;
    app->FullscreenMode() = 0;
    ApplyFullscreenWindowState(app.get());
    WINDOWPLACEMENT after{sizeof(WINDOWPLACEMENT)};
    const bool restored = GetWindowPlacement(window, &after) && after.showCmd == before.showCmd &&
                          EqualRect(&after.rcNormalPosition, &before.rcNormalPosition) &&
                          GetMenu(window) == menu &&
                          !(GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOPMOST) &&
                          pp.Windowed && pp.BackBufferWidth == 320 && pp.BackBufferHeight == 240;
    UnavailableDevice device;
    renderer->device = &device;
    const bool rolledBack = !SetFullscreenMode(*app, true) && device.requestedFullscreen &&
                            device.resets == 2 && !app->FullscreenMode() && pp.Windowed &&
                            app->ResetState() == DeviceResetState::Pending &&
                            GetMenu(window) == menu && GetWindowPlacement(window, &after) &&
                            EqualRect(&after.rcNormalPosition, &before.rcNormalPosition);
    DestroyWindow(window);
    if (!entered || !restored || !rolledBack)
        std::fprintf(stderr, "fullscreen entered %d, restored %d, rollback %d\n", entered,
                     restored, rolledBack);
    return entered && restored && rolledBack ? 0 : 1;
}
