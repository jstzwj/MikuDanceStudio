#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <d3d9.h>
#include <wrl/client.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <new>

#include "../render/capture.hpp"
#include "../render/device_lifecycle.hpp"
#include "mikudancestudio/globals.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/mme_bridge.hpp"
#include "mikudancestudio/ported_funcs.hpp"

namespace mikudancestudio {
namespace {

// MIKUDANCESTUDIO_TRACE_REC diagnostic (CMake option MIKUDANCESTUDIO_DIAG,
// default OFF): one line per pass (throttled), plus one line per early-out
// with the failing stage.  The OFF stub keeps the call sites valid and
// inlines away to nothing.
#ifdef MIKUDANCESTUDIO_DIAG
void TraceRec(const char* fmt, ...) {
    if (getenv("MIKUDANCESTUDIO_TRACE_REC") == nullptr)
        return;
    if (FILE* tf = fopen(getenv("MIKUDANCESTUDIO_TRACE_REC"), "a")) {
        va_list ap;
        va_start(ap, fmt);
        vfprintf(tf, fmt, ap);
        va_end(ap);
        fclose(tf);
    }
}
#else
inline void TraceRec(const char*, ...) {
}
#endif

HRESULT CopyStereoFrame(IDirect3DDevice9* device, IDirect3DSurface9* backBuffer,
                        IDirect3DSurface9* target, D3DFORMAT format, LONG eyeWidth, LONG height) {
    const LONG screenWidth = GetSystemMetrics(SM_CXSCREEN);
    const LONG screenHeight = GetSystemMetrics(SM_CYSCREEN);
    const RECT screen{0, 0, screenWidth, screenHeight};
    const RECT stereoScreen{0, 0, 2 * screenWidth, screenHeight};
    Microsoft::WRL::ComPtr<IDirect3DSurface9> stereo;
    HRESULT hr = device->CreateRenderTarget(stereoScreen.right, screenHeight, format,
                                            D3DMULTISAMPLE_NONE, 0, TRUE, &stereo, nullptr);
    if (hr != D3D_OK)
        return hr;

    capture::CopyRect(device, backBuffer, screen, stereo.Get(), &stereoScreen);
    const RECT leftEye{0, 0, eyeWidth, height};
    capture::CopyRect(device, stereo.Get(), leftEye, target, &leftEye);
    const RECT rightSource{screenWidth, 0, screenWidth + eyeWidth, height};
    const RECT rightEye{eyeWidth, 0, 2 * eyeWidth, height};
    // MMD uses the final eye copy to decide whether to submit this frame.
    return capture::CopyRect(device, stereo.Get(), rightSource, target, &rightEye);
}

HRESULT SubmitDib(IDirect3DSurface9& surface, IPushSource* push, std::uint8_t* pixels,
                  std::size_t rowBytes, LONG height) {
    D3DLOCKED_RECT locked{};
    const HRESULT hr = surface.LockRect(&locked, nullptr, D3DLOCK_READONLY);
    if (hr != D3D_OK)
        return hr;

    HRESULT submitted = D3DERR_INVALIDCALL;
    if (locked.pBits && locked.Pitch > 0 && static_cast<std::size_t>(locked.Pitch) >= rowBytes) {
        // The push source borrows a tightly packed, bottom-up DIB until it acknowledges the frame.
        const auto* source = static_cast<const std::uint8_t*>(locked.pBits);
        for (LONG y = 0; y < height; ++y) {
            const auto offset = static_cast<std::size_t>(y) * locked.Pitch;
            std::memcpy(pixels + (height - 1 - y) * rowBytes, source + offset, rowBytes);
        }
        submitted = push ? push->StartStreaming(reinterpret_cast<DWORD_PTR>(pixels)) : S_OK;
    }
    const HRESULT unlocked = surface.UnlockRect();
    return submitted == S_OK ? unlocked : submitted;
}

} // namespace

bool RecordingReadbackPass(MMDApp* app) {
    if (!WaitForRecordedFrame(*app))
        return false;
    auto* renderer = app->Renderer();
    if (!renderer || !renderer->device) {
        FinishAviRecord(app);
        return false;
    }
    auto* recorder = app->Recorder();
    auto* push = recorder ? recorder->framePush : nullptr;
    auto* device = renderer->device;
    const bool stereo = app->AviStereoOutput() != 0;
    const LONG eyeWidth = app->RenderWidth();
    const LONG multiplier = stereo ? app->AviStereoWidthMultiplier() : 1;
    const LONG height = app->RenderHeight();
    const auto format = renderer->backbufferFormat;
    const auto fail = [app](const char* stage, HRESULT hr) {
        TraceRec("readback: %s hr=%ld\n", stage, hr);
        FinishAviRecord(app);
        return false;
    };

    if (eyeWidth <= 0 || multiplier <= 0 || eyeWidth > LONG_MAX / multiplier || height <= 0)
        return fail("DIB dimensions", E_INVALIDARG);
    const LONG width = eyeWidth * multiplier;
    if (static_cast<std::size_t>(width) > SIZE_MAX / sizeof(DWORD) / height)
        return fail("DIB size", E_INVALIDARG);

    auto& target = app->CaptureRenderTarget();
    if (!target) {
        const HRESULT hr = device->CreateRenderTarget(width, height, format, D3DMULTISAMPLE_NONE,
                                                       0, FALSE, &target, nullptr);
        if (FAILED(hr) || !target)
            return fail("CreateRenderTarget", hr);
    }
    auto& system = app->CaptureSystemSurface();
    if (!system) {
        const HRESULT hr = device->CreateOffscreenPlainSurface(width, height, format,
                                                              D3DPOOL_SYSTEMMEM, &system, nullptr);
        if (FAILED(hr) || !system)
            return fail("CreateOffscreenPlainSurface", hr);
    }
    const auto rowBytes = static_cast<std::size_t>(width) * sizeof(DWORD);
    if (!app->CaptureReadbackPixels()) {
        app->CaptureReadbackPixels() = new (std::nothrow) std::uint8_t[rowBytes * height];
        if (!app->CaptureReadbackPixels())
            return fail("DIB allocation", E_OUTOFMEMORY);
    }

#ifdef MIKUDANCESTUDIO_DIAG
    if (const char* pace = getenv("MIKUDANCESTUDIO_REC_PACE_MS"))
        Sleep(atoi(pace));
#endif
    auto* backBuffer = capture::BackBuffer(*renderer);
    if (!backBuffer)
        return fail("GetBackBuffer", E_FAIL);
    // Only the stereo driver needs Present before the copy.
    if (stereo) {
        if (mme::Present(app, device, nullptr, nullptr, nullptr, nullptr) == D3DERR_DEVICELOST) {
            if (!WaitForDeviceReset(*app))
                return false;
            return fail("Present", D3DERR_DEVICELOST);
        }
        SetStereoReverseBlit(*renderer, true);
    }

    HRESULT hr;
    if (stereo && app->AviStereoWidthMultiplier() == 2) {
        hr = CopyStereoFrame(device, backBuffer, target, format, eyeWidth, height);
    } else {
        const RECT source{0, 0, eyeWidth, height};
        const RECT output{0, 0, width, height};
        hr = capture::CopyRect(device, backBuffer, source, target, &output);
    }
    if (stereo)
        SetStereoReverseBlit(*renderer, false);
    if (hr != D3D_OK)
        return fail("StretchRect", hr);

    hr = capture::ReadTarget(device, target, system);
    if (FAILED(hr))
        return fail("GetRenderTargetData", hr);
#ifdef MIKUDANCESTUDIO_DIAG
    static LONG passCount = 0;
    if (++passCount <= 5 || passCount % 60 == 0)
        TraceRec("readback pass#%ld push=%p capW=%ld capH=%ld\n",
                 passCount, static_cast<void*>(push), width, height);
#endif
    hr = SubmitDib(*system, push, app->CaptureReadbackPixels(), rowBytes, height);
    return hr == S_OK || fail("submit DIB", hr);
}

} // namespace mikudancestudio
