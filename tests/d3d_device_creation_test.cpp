#include "d3d9_device_fixture.hpp"
#include "../src/render/device_lifecycle.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/mme_bridge.hpp"
#include "mikudancestudio/ported_funcs.hpp"

#include <cstdio>
#include <cstring>
#include <iterator>
#include <memory>
#include <utility>
#include <vector>

using namespace mikudancestudio;

namespace {
struct Device : SnapshotDeviceFixture {
    Device() : SnapshotDeviceFixture(nullptr) {}
    D3DPRESENT_PARAMETERS* resetAddress = nullptr;
    D3DPRESENT_PARAMETERS reset{};
    HRESULT status = D3D_OK;
    HRESULT STDMETHODCALLTYPE TestCooperativeLevel() override { return status; }

    HRESULT STDMETHODCALLTYPE Reset(D3DPRESENT_PARAMETERS* pp) override {
        resetAddress = pp;
        reset = *pp;
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDeviceCaps(D3DCAPS9* caps) override {
        *caps = {};
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE GetBackBuffer(UINT, UINT, D3DBACKBUFFER_TYPE,
                                            IDirect3DSurface9**) override {
        return D3DERR_NOTFOUND;
    }
    HRESULT STDMETHODCALLTYPE GetDepthStencilSurface(IDirect3DSurface9**) override {
        return D3DERR_NOTFOUND;
    }
    HRESULT STDMETHODCALLTYPE SetRenderState(D3DRENDERSTATETYPE, DWORD) override { return D3D_OK; }
    HRESULT STDMETHODCALLTYPE SetTextureStageState(DWORD, D3DTEXTURESTAGESTATETYPE,
                                                   DWORD) override {
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE SetSamplerState(DWORD, D3DSAMPLERSTATETYPE, DWORD) override {
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE SetTransform(D3DTRANSFORMSTATETYPE, const D3DMATRIX*) override {
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE LightEnable(DWORD, BOOL) override { return D3D_OK; }
};

struct Attempt {
    D3DDEVTYPE type;
    DWORD behavior;
    D3DPRESENT_PARAMETERS parameters;
    bool usesRendererParameters;
};

struct Adapter : IDirect3D9 {
    D3DRenderer* renderer;
    Device device;
    size_t successOn;
    D3DFORMAT preferred;
    D3DFORMAT depthFormat = D3DFMT_D24X8;
    D3DMULTISAMPLE_TYPE supported;
    std::vector<Attempt> attempts;
    std::vector<std::pair<D3DFORMAT, D3DMULTISAMPLE_TYPE>> probes;
    unsigned releases = 0;

    Adapter(D3DRenderer* r, size_t success, D3DFORMAT format, D3DMULTISAMPLE_TYPE ms)
        : renderer(r), successOn(success), preferred(format), supported(ms) {}

    HRESULT STDMETHODCALLTYPE CheckDeviceType(UINT, D3DDEVTYPE, D3DFORMAT, D3DFORMAT format,
                                              BOOL) override {
        return format == preferred ? D3D_OK : D3DERR_NOTAVAILABLE;
    }
    HRESULT STDMETHODCALLTYPE CheckDepthStencilMatch(UINT, D3DDEVTYPE, D3DFORMAT, D3DFORMAT,
                                                     D3DFORMAT depth) override {
        return depth == depthFormat ? D3D_OK : D3DERR_NOTAVAILABLE;
    }
    HRESULT STDMETHODCALLTYPE CheckDeviceMultiSampleType(UINT, D3DDEVTYPE, D3DFORMAT format, BOOL,
                                                         D3DMULTISAMPLE_TYPE ms,
                                                         DWORD* levels) override {
        probes.emplace_back(format, ms);
        *levels = format == preferred ? 6 : 3;
        // At 8x only one of the surfaces supports MSAA.
        const bool supportedByOneSurface =
            ms == D3DMULTISAMPLE_8_SAMPLES &&
            (supported == D3DMULTISAMPLE_4_SAMPLES ? format == preferred : format == depthFormat);
        return ms == supported || supportedByOneSurface ? D3D_OK : D3DERR_NOTAVAILABLE;
    }
    HRESULT STDMETHODCALLTYPE CreateDevice(UINT, D3DDEVTYPE type, HWND, DWORD behavior,
                                           D3DPRESENT_PARAMETERS* pp,
                                           IDirect3DDevice9** out) override {
        attempts.push_back({type, behavior, *pp, pp == &renderer->presentParameters});
        if (attempts.size() != successOn) {
            *out = nullptr;
            return D3DERR_NOTAVAILABLE;
        }
        // The runtime can write back through its in/out presentation parameters.
        ++pp->BackBufferWidth;
        *out = &device;
        return D3D_OK;
    }
    ULONG STDMETHODCALLTYPE Release() override {
        ++releases;
        return 0;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void**) override { return E_NOINTERFACE; }
    HRESULT STDMETHODCALLTYPE RegisterSoftwareDevice(void*) override { return E_NOTIMPL; }
    UINT STDMETHODCALLTYPE GetAdapterCount() override { return 1; }
    HRESULT STDMETHODCALLTYPE GetAdapterIdentifier(UINT, DWORD, D3DADAPTER_IDENTIFIER9*) override {
        return E_NOTIMPL;
    }
    UINT STDMETHODCALLTYPE GetAdapterModeCount(UINT, D3DFORMAT) override { return 0; }
    HRESULT STDMETHODCALLTYPE EnumAdapterModes(UINT, D3DFORMAT, UINT, D3DDISPLAYMODE*) override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE GetAdapterDisplayMode(UINT, D3DDISPLAYMODE*) override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE CheckDeviceFormat(UINT, D3DDEVTYPE, D3DFORMAT, DWORD, D3DRESOURCETYPE,
                                                D3DFORMAT) override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE CheckDeviceFormatConversion(UINT, D3DDEVTYPE, D3DFORMAT,
                                                          D3DFORMAT) override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE GetDeviceCaps(UINT, D3DDEVTYPE, D3DCAPS9*) override {
        return E_NOTIMPL;
    }
    HMONITOR STDMETHODCALLTYPE GetAdapterMonitor(UINT) override { return nullptr; }
};

Adapter* adapter;
int errorDialogs;
BOOL CALLBACK CloseCreateError(HWND window, LPARAM) {
    char title[32]{};
    GetWindowTextA(window, title, sizeof title);
    if (std::strcmp(title, "Direct3D::Init") != 0)
        return TRUE;
    ++errorDialogs;
    SendMessageW(window, WM_CLOSE, 0, 0);
    return FALSE;
}

void CALLBACK DismissCreateError(HWND, UINT, UINT_PTR, DWORD) {
    EnumThreadWindows(GetCurrentThreadId(), CloseCreateError, 0);
}

bool Exercise(size_t successOn, D3DFORMAT preferred, D3DMULTISAMPLE_TYPE supported,
              D3DFORMAT depth = D3DFMT_D24X8) {
    auto app = std::make_unique<MMDApp>();
    auto renderer = std::make_unique<D3DRenderer>();
    app->state = {};
    app->Renderer() = renderer.get();
    Adapter driver(renderer.get(), successOn, preferred, supported);
    driver.depthFormat = depth;
    driver.device.colorResults.push_back(D3DERR_NOTAVAILABLE);
    adapter = &driver;
    errorDialogs = 0;
    const bool created = InitD3D(app.get(), nullptr, true, GetModuleHandleW(nullptr));
    adapter = nullptr;

    const bool expectSuccess = successOn <= 8;
    bool ok = created == expectSuccess && driver.releases == (expectSuccess ? 0u : 1u) &&
              errorDialogs == (expectSuccess ? 0 : 1) &&
              driver.attempts.size() == (expectSuccess ? successOn : 8);
    std::vector<std::pair<D3DFORMAT, D3DMULTISAMPLE_TYPE>> probes;
    for (auto ms : {D3DMULTISAMPLE_8_SAMPLES, D3DMULTISAMPLE_4_SAMPLES, D3DMULTISAMPLE_2_SAMPLES,
                    D3DMULTISAMPLE_NONMASKABLE}) {
        probes.emplace_back(preferred, ms);
        probes.emplace_back(depth, ms);
        if (ms == supported)
            break;
    }
    ok &= driver.probes == probes;
    ok &= renderer->stencilAvailable == (depth == D3DFMT_D24S8);
    ok &= renderer->d3d9 == (created ? &driver : nullptr);
    ok &= renderer->device == (created ? &driver.device : nullptr);
    const struct {
        D3DFORMAT format;
        D3DDEVTYPE type;
        DWORD behavior;
    } expected[] = {
        {preferred, D3DDEVTYPE_HAL, D3DCREATE_HARDWARE_VERTEXPROCESSING},
        {D3DFMT_X8R8G8B8, D3DDEVTYPE_HAL, D3DCREATE_HARDWARE_VERTEXPROCESSING},
        {D3DFMT_A8R8G8B8, D3DDEVTYPE_HAL, D3DCREATE_HARDWARE_VERTEXPROCESSING},
        {D3DFMT_X8R8G8B8, D3DDEVTYPE_HAL, D3DCREATE_HARDWARE_VERTEXPROCESSING},
        {D3DFMT_X8R8G8B8, D3DDEVTYPE_HAL, D3DCREATE_HARDWARE_VERTEXPROCESSING},
        {D3DFMT_X8R8G8B8, D3DDEVTYPE_HAL, D3DCREATE_SOFTWARE_VERTEXPROCESSING},
        {D3DFMT_X8R8G8B8, D3DDEVTYPE_REF, D3DCREATE_HARDWARE_VERTEXPROCESSING},
        {D3DFMT_X8R8G8B8, D3DDEVTYPE_REF, D3DCREATE_SOFTWARE_VERTEXPROCESSING},
    };
    for (size_t i = 0; i < driver.attempts.size() && i < std::size(expected); ++i) {
        const auto& attempt = driver.attempts[i];
        const auto& pp = attempt.parameters;
        const bool multisampled = supported != D3DMULTISAMPLE_NONE && i < 2;
        ok &= attempt.usesRendererParameters && attempt.type == expected[i].type &&
              attempt.behavior == expected[i].behavior &&
              pp.BackBufferFormat == expected[i].format &&
              pp.AutoDepthStencilFormat == depth &&
              pp.SwapEffect == (multisampled ? D3DSWAPEFFECT_DISCARD : D3DSWAPEFFECT_COPY) &&
              pp.MultiSampleType == (multisampled ? supported : D3DMULTISAMPLE_NONE) &&
              pp.MultiSampleQuality == (multisampled ? 2u : 0u) &&
              pp.Flags == (i < 2 ? 0u : D3DPRESENTFLAG_LOCKABLE_BACKBUFFER);
    }
    if (created) {
        const auto& pp = driver.attempts.back().parameters;
        PostDeviceReset(app.get());
        const auto& reset = driver.device.reset;
        ok &= driver.device.resetAddress == &renderer->presentParameters &&
              reset.BackBufferWidth == pp.BackBufferWidth + 1 &&
              reset.BackBufferFormat == pp.BackBufferFormat && reset.SwapEffect == pp.SwapEffect &&
              reset.MultiSampleType == pp.MultiSampleType &&
              reset.MultiSampleQuality == pp.MultiSampleQuality && reset.Flags == pp.Flags;
        if (successOn == 1) {
            ok &= !WaitForDeviceReset(*app);
            driver.device.status = D3DERR_DEVICELOST;
            app->FullscreenMode() = 1;
            PostQuitMessage(42);
            ok &= !WaitForDeviceReset(*app);
            MSG message{};
            ok &= PeekMessageW(&message, nullptr, WM_QUIT, WM_QUIT, PM_REMOVE) &&
                  message.message == WM_QUIT && message.wParam == 42;
        }
        mme::OnDeviceDestroyed(app.get());
    } else {
        renderer.release();
        ShutdownCleanup(app.get());
        ok &= app->Renderer() == nullptr && driver.releases == 1;
    }
    if (!ok)
        std::fprintf(
            stderr,
            "success on attempt %zu, format %d, samples %d: saw %zu attempts, %zu format probes\n",
            successOn, preferred, supported, driver.attempts.size(), driver.probes.size());
    return ok;
}
} // namespace

extern "C" IDirect3D9* WINAPI Direct3DCreate9(UINT version) {
    return version == D3D_SDK_VERSION ? adapter : nullptr;
}

int main() {
    const UINT_PTR timer = SetTimer(nullptr, 0, 50, DismissCreateError);
    if (!timer)
        return 1;
    bool ok = true;
    for (size_t attempt = 1; attempt <= 9; ++attempt)
        ok &= Exercise(attempt, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_4_SAMPLES);
    ok &= Exercise(1, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE);
    ok &= Exercise(1, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_8_SAMPLES, D3DFMT_D24S8);
    ok &= Exercise(1, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONMASKABLE, D3DFMT_D16);
    KillTimer(nullptr, timer);
    return ok ? 0 : 1;
}
