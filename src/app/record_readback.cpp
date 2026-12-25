#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <d3d9.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdarg>
#include <cstring>

#include "mikudancestudio/globals.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/mme_bridge.hpp"
#include "mikudancestudio/ported_funcs.hpp"

namespace mikudancestudio {

int StereoActivationToggle(unsigned char* wrapper, std::uint8_t enable);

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

HRESULT CopyCaptureRect(IDirect3DDevice9* device, IDirect3DSurface9* source, const RECT& from,
                        IDirect3DSurface9* target, const RECT& to) {
    HRESULT hr = device->StretchRect(source, &from, target, &to, D3DTEXF_LINEAR);
    if (hr != D3D_OK)
        hr = device->StretchRect(source, &from, target, &to, D3DTEXF_NONE);
    return hr;
}

HRESULT CopyStereoFrame(IDirect3DDevice9* device, IDirect3DSurface9* backBuffer,
                        IDirect3DSurface9* target, D3DFORMAT format, LONG eyeWidth, LONG height) {
    const LONG screenWidth = GetSystemMetrics(SM_CXSCREEN);
    const LONG screenHeight = GetSystemMetrics(SM_CYSCREEN);
    const RECT screen{0, 0, screenWidth, screenHeight};
    const RECT stereoScreen{0, 0, 2 * screenWidth, screenHeight};
    IDirect3DSurface9* stereo = nullptr;
    HRESULT hr = device->CreateRenderTarget(stereoScreen.right, screenHeight, format,
                                            D3DMULTISAMPLE_NONE, 0, TRUE, &stereo, nullptr);
    if (hr != D3D_OK)
        return hr;

    CopyCaptureRect(device, backBuffer, screen, stereo, stereoScreen);
    const RECT leftEye{0, 0, eyeWidth, height};
    CopyCaptureRect(device, stereo, leftEye, target, leftEye);
    const RECT rightSource{screenWidth, 0, screenWidth + eyeWidth, height};
    const RECT rightEye{eyeWidth, 0, 2 * eyeWidth, height};
    // MMD uses the final eye copy to decide whether to submit this frame.
    hr = CopyCaptureRect(device, stereo, rightSource, target, rightEye);
    stereo->Release();
    return hr;
}

} // namespace

bool RecordingReadbackPass(MMDApp* app) {
    auto* renderer = app->Renderer();
    if (!renderer || !renderer->device)
        return true;
    auto* device = renderer->device;
    const bool stereo = app->AviStereoOutput() != 0;
    const LONG eyeWidth = app->RenderWidth();
    const LONG width = stereo ? app->AviStereoWidthMultiplier() * eyeWidth : eyeWidth;
    const LONG height = app->RenderHeight();
    const auto format = renderer->backbufferFormat;
    const auto fail = [app](const char* stage, HRESULT hr) {
        TraceRec("readback: %s hr=%ld\n", stage, hr);
        FinishAviRecord(app);
        return false;
    };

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
    if (!app->CaptureReadbackPixels())
        app->CaptureReadbackPixels() = new std::uint8_t[rowBytes * height];

#ifdef MIKUDANCESTUDIO_DIAG
    if (const char* pace = getenv("MIKUDANCESTUDIO_REC_PACE_MS"))
        Sleep(atoi(pace));
#endif
    // The pin borrows the same pixel buffer until it acknowledges the frame.
    auto* recorder = app->Recorder();
    auto* push = recorder ? recorder->framePush : nullptr;
    auto* complete = app->RecordingCompletionFlag();
    if (push && complete) {
        while (push->GetStreamingState(complete) == S_OK && !*complete)
            Sleep(1);
    }

    auto& backBuffer = renderer->backbufferSurface;
    if (!backBuffer) {
        const HRESULT hr = device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &backBuffer);
        if (FAILED(hr) || !backBuffer)
            return fail("GetBackBuffer", hr);
    }
    // Only the stereo driver needs Present before the copy.
    if (stereo) {
        if (mme::Present(app, device, nullptr, nullptr, nullptr, nullptr) == D3DERR_DEVICELOST) {
            while (device->TestCooperativeLevel() != D3DERR_DEVICENOTRESET) {
                Sleep(1);
                MSG msg;
                if (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
                    TranslateMessage(&msg);
                    DispatchMessageA(&msg);
                    if (!app->FrameStepPlayback())
                        return false;
                }
            }
            // Leaving fullscreen resets the device and discards both capture surfaces.
            return fail("Present", D3DERR_DEVICELOST);
        }
        StereoActivationToggle(reinterpret_cast<unsigned char*>(renderer), 1);
    }

    HRESULT hr;
    if (stereo && app->AviStereoWidthMultiplier() == 2) {
        hr = CopyStereoFrame(device, backBuffer, target, format, eyeWidth, height);
    } else {
        const RECT source{0, 0, eyeWidth, height};
        const RECT output{0, 0, width, height};
        hr = CopyCaptureRect(device, backBuffer, source, target, output);
    }
    if (stereo)
        StereoActivationToggle(reinterpret_cast<unsigned char*>(renderer), 0);
    if (hr != D3D_OK)
        return fail("StretchRect", hr);

    hr = device->GetRenderTargetData(target, system);
    if (FAILED(hr))
        return fail("GetRenderTargetData", hr);
    D3DLOCKED_RECT locked{};
    hr = system->LockRect(&locked, nullptr, D3DLOCK_READONLY);
    if (FAILED(hr))
        return fail("LockRect", hr);

    // D3D surfaces are top-down, whereas a positive-height DIB is bottom-up.
    const auto* source = static_cast<const std::uint8_t*>(locked.pBits);
    auto* pixels = app->CaptureReadbackPixels();
    for (LONG y = 0; y < height; ++y) {
        const auto offset = static_cast<std::ptrdiff_t>(y) * locked.Pitch;
        std::memcpy(pixels + (height - 1 - y) * rowBytes, source + offset, rowBytes);
    }
#ifdef MIKUDANCESTUDIO_DIAG
    static LONG passCount = 0;
    if (++passCount <= 5 || passCount % 60 == 0)
        TraceRec("readback pass#%ld push=%p capW=%ld capH=%ld\n",
                 passCount, static_cast<void*>(push), width, height);
#endif
    if (push)
        push->StartStreaming(reinterpret_cast<DWORD_PTR>(pixels));
    system->UnlockRect();
    return true;
}

} // namespace mikudancestudio
