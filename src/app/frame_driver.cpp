#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <d3d9.h>

#include <cstdint>
#include <cstdio>
#include <cstring>

#include "../render/capture.hpp"
#include "../render/device_lifecycle.hpp"
#include "image_capture.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/globals.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/mme_bridge.hpp"
#include "pump_input.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "frame_state_dump.hpp"

#ifdef MIKUDANCESTUDIO_DIAG
#include "frame_capture_diagnostics.hpp"
#endif

namespace mikudancestudio {

namespace {

void AdvanceFrameRenderGate(MMDApp* app) {
    // 0x46B0B1..0x46B11D: transient render/present state machine.
    // The three gates independently restart the cycle before its 1->2->3->0
    // transition; the normal main-window path therefore enters rendering at 2.
    auto& state = app->state.messageSeen;
    if (app->PlaybackActive() || app->RecordingWindow())
        state = 1;
    if (app->state.frameVolumeControlEnabled == 0)
        state = 1;
    if (app->EnglishNameDialog() != nullptr)
        state = 1;

    if (state == 1)
        state = 2;
    else if (state == 2)
        state = 3;
    else if (state == 3)
        state = 0;
}

HRESULT PresentFrame(MMDApp& app, IDirect3DDevice9* device) {
    if (app.FullscreenMode())
        return mme::Present(&app, device, nullptr, nullptr, nullptr, nullptr);

    RECT area = app.ViewportRect();
    HWND window = app.FloatingWindow() ? app.FloatingWindow() : app.MainWindow();
    if (app.RecordingWindow()) {
        area = {0, 0, app.RenderWidth(), app.RenderHeight()};
        window = app.RecordingWindow();
    }
    return mme::Present(&app, device, &area, &area, window, nullptr);
}

bool RestoreRecordingTarget(MMDApp& app) {
    if (!app.RecordingWindow() || capture::BindTarget(*app.Renderer()))
        return true;
    FinishAviRecord(&app);
    return false;
}

bool RecoverPresentation(MMDApp& app) {
    if (!WaitForDeviceReset(app))
        return false;
    if (app.ImageCaptureActive()) {
        CancelImageCapture(app, true);
        return false;
    }
    return PostDeviceReset(&app) && RestoreRecordingTarget(app);
}

} // namespace

void FrameDriver(MMDApp* app) {
    if (app->ResetState() != DeviceResetState::Ready) {
        if (!ResumeRendering(*app) || !RestoreRecordingTarget(*app))
            return;
        app->MessageSeen() = 1;
    }
#ifdef MIKUDANCESTUDIO_DIAG
    // DIAGNOSTIC ONLY: append a tick per pass to prove liveness of the
    // frame driver in real-time runs (stderr is unavailable in the GUI
    // subsystem).
    static char tickPath[MAX_PATH]{};
    static bool tickInit =
        GetEnvironmentVariableA("MIKUDANCESTUDIO_TRACE_TICKS", tickPath, sizeof tickPath) != 0;
    if (tickInit) {
        static LONG tickCount = 0;
        if (InterlockedIncrement(&tickCount) % 60 == 0) {
            if (FILE* f = fopen(tickPath, "a"))
                std::fprintf(f, "tick %ld\n", tickCount), std::fclose(f);
        }
    }
#endif
    AdvanceFrameRenderGate(app);
#ifdef MIKUDANCESTUDIO_DIAG
    char freezePhysics[2]{};
    if (GetEnvironmentVariableA("MIKUDANCESTUDIO_AB_FREEZE_PHYSICS", freezePhysics,
                                sizeof(freezePhysics)) == 1 &&
        freezePhysics[0] == '1') {
        app->state.accessoryEditDialogOpen = 1;
    }
    char requireLine[2]{};
    const bool requireLineEnabled =
        GetEnvironmentVariableA("MIKUDANCESTUDIO_AB_REQUIRE_LINE", requireLine,
                                sizeof(requireLine)) == 1 &&
        requireLine[0] == '1';
    char keepPhysics[2]{};
    const bool keepPhysicsEnabled =
        GetEnvironmentVariableA("MIKUDANCESTUDIO_AB_KEEP_PHYSICS", keepPhysics,
                                sizeof(keepPhysics)) == 1 &&
        keepPhysics[0] == '1';
    static LONG lineModeRequested = 0;
#endif
    DumpFrameEntryState(app);
#ifdef MIKUDANCESTUDIO_DIAG
    if (requireLineEnabled && lineModeRequested != 0)
        DumpFrameEntryState(app, "frame_state_line.json");
#endif
    auto& s = *app;

    // 0x46B118..0x46B17B: one-second render-frame counter.  The original
    // snaps the two common cap-adjacent values to their nominal rates.
    float& fpsElapsed = s.state.fpsOverlayElapsedSeconds;
    std::uint32_t& fpsFrames = s.state.fpsOverlayFrameCount;
    fpsElapsed += s.DeltaTime();
    // 0x46B132: fld1/fcompp + test $0x05/jp - reset only when elapsed is
    // STRICTLY greater than 1.0 (equal or unordered skips).
    if (fpsElapsed > 1.0f) {
        s.state.framesPerSecond = fpsFrames - 1;
        fpsElapsed = 0.0f;
        fpsFrames = 0;
    }
    ++fpsFrames;
    if (s.state.framesPerSecond == 29)
        s.state.framesPerSecond = 30;
    if (s.state.framesPerSecond == 59)
        s.state.framesPerSecond = 60;

    PollFrameInput(app);
    ConsumeFrameInput(app);
    if (s.ResetState() != DeviceResetState::Ready)
        return;
#ifdef MIKUDANCESTUDIO_DIAG
    TraceOperationInput(app, "before");
#endif

    UpdateViewportDrag(app);
#ifdef MIKUDANCESTUDIO_DIAG
    TraceOperationInput(app, "after");
#endif

    UpdateBoneTools(app);
    app->PreviousMouseX() = app->MouseX();
    app->PreviousMouseY() = app->MouseY();

    // ---- 4. selection callback (0x46DCA4..0x46DCCD) ---------------------
    bool selActive = false;
    if (s.state.frameStepPlayback == 0 &&  // 0x9ED90
        s.state.depthDeviceEnabled != 0) { // 0xA03B8
        // 0xA03D4 = the OpenNI is-tracking callback slot (literal was a
        // +0x80 decimal slip that landed mid-cameraAttachmentBasis)
        // ?OpenNIIsTracking@@YGXPA_N@Z - void __stdcall OpenNIIsTracking(bool*)
        auto cb = s.OpenNi().isTracking; // 0xA03D4
        if (cb != nullptr)
            cb(&selActive);
        // 0x46DCCF..0x46DD61 (x64 0x7FF7CB44A34C..0x7FF7CB44A3EC): the original
        // pump's depth-map request and menu 0x124 maintenance immediately after detection (address anchors in oni_skeleton_
        // pump.cpp).
        ManageKinectRecordGate(app, selActive);
    }

    // ---- 5. dynamic overlay producer + D3D scene envelope ---------------
    if (!RenderFrameScene(app) && s.RecordingWindow()) {
        if (s.ImageCaptureActive())
            CancelImageCapture(s);
        else
            FinishAviRecord(app);
        return;
    }

    // ida_capture_original_vb.py samples operation state at 0x46FF07: the
    // current overlay has been produced, while 0x4757C3 has not yet reset
    // the transient line counter for the next frame.
    DumpRequestedFrameState(app);

#ifdef MIKUDANCESTUDIO_DIAG
    // Match ida_capture_original_vb.py: its one-shot breakpoint changes
    // these fields at the first camera sprite Unlock, after transforms and
    // sprite production but before the following FrameDriver cycle.
    if (requireLineEnabled && LineCaptureSwitchReady() &&
        InterlockedCompareExchange(&lineModeRequested, 1, 0) == 0) {
        const bool alreadyModelMode =
            app->CameraMode() == 0 && app->EditMode() == ViewportEditMode::Bone;
        if (!alreadyModelMode) {
            RebuildModelModePanel(app);
            app->CameraMode() = 0;
            app->EditMode() = ViewportEditMode::Bone;
            RebuildTimelineTrackPanel(app);
            PostModelReload2(app);
            HandleWindowSize(app);
            InvalidateRect(static_cast<HWND>(app->Hwnd()), nullptr, FALSE);
        }
        char stableCapture[2]{};
        if (GetEnvironmentVariableA("MIKUDANCESTUDIO_AB_STABLE_CAPTURE", stableCapture,
                                    sizeof(stableCapture)) == 1 &&
            stableCapture[0] == '1') {
            app->state.fpsOverlayElapsedSeconds = 0.0f;
            app->state.fpsOverlayFrameCount = 0;
            app->state.framesPerSecond = 0;
        }
        if (!keepPhysicsEnabled)
            app->state.accessoryEditDialogOpen = 1;
    }
#endif

    // ---- 5.5 frame-step recording readback (0x46E787..0x46EFB7) ---------
    // The original splits right after the scene render's EndScene: with
    // the frame-step byte 0x9ED90 set (AVI recording / manual stepping)
    // the readback+push pass runs before the catch-up; a failure inside
    // it runs the recording epilogue and returns from the whole driver.
    if (s.state.frameStepPlayback != 0) { // 0x9ED90
        if (!RecordingReadbackPass(app))
            return;
    }

    // ---- 6. playback catch-up + physics (0x46EEE0..0x46FEB8) ------------
    PlaybackCatchup(app, selActive);
    // ---- 6.5 Kinect skeleton driver pump block (x64 0x7FF7CB44C12E..0x7FF7CB44C656) ----
    // Originally inside the physics frame, after the settle rising-edge request (0x7FF7CB44C12E) and before gate B
    // (0x7FF7CB44C65B). The settle request is already ported in physics_frame.cpp, which was
    // frozen for this pass, so invoke it first here under the same three conditions (the gate inputs are independent; both the block tail and
    // DisableKinect request settling again, so their order has no observable difference).
    // oni_skeleton_pump.cpp contains the complete address anchors.
    PumpKinectSkeleton(app, selActive);
    PhysicsFrame(app, selActive);
    // x64 0x7FF7CB456F21 (pump tail, immediately after previousMouse stores at 0x7FF7CB456F08..F17):
    // latch this iteration's selActive into app+0xA137C; the next physics frame's settle request
    // (0x7FF7CB44C12E) reads it to detect a rising edge. This frame has already consumed the previous value,
    // so writing it here does not affect the current iteration.
    s.state.selectionActiveLatch = selActive;

    // The original produces text at 0x46FECF and resets/rebuilds the
    // selection line batch at 0x4757C3. Both are consumed on the next frame.
    if (s.RecordingWindow() == nullptr)
        PrepareFrameTextOverlay(app);
    // Playback has advanced since the scene was drawn. Prepare the next frame
    // even when the AVI is only used as an accessory's screen texture.
    if ((s.AviBackgroundEnabled() == 1 || s.CaptureMode() == ScreenCaptureMode::BackgroundRefresh) &&
        s.AviStream())
        AviBgOverlayRefresh(app);
    PrepareFrameLineOverlay(app);

    AdvanceImageCapture(s);
    if (s.ResetState() != DeviceResetState::Ready)
        return;

    // ---- 8. reload path (0x47989D..0x4798CB) ----------------------------
    if (s.state.modelReloadPending != 0) {
#ifdef MIKUDANCESTUDIO_DIAG
        if (getenv("MIKUDANCESTUDIO_TRACE_REC")) {
            FILE* tf = fopen(getenv("MIKUDANCESTUDIO_TRACE_REC"), "a");
            if (tf) {
                fputs("frame section8 reload path\n", tf);
                fclose(tf);
            }
        }
#endif
        s.state.cameraAttachmentTransformSuppressed = 0;
        s.ViewOffsetX() = 0.0f;
        s.ViewOffsetY() = 0.0f;
        ReloadModels(app);    // 0x42E640
        PostModelReload(app); // 0x41A650
        s.state.modelReloadPending = 0;
    }

    auto* renderer = s.Renderer();
    if (renderer && renderer->device && s.MessageSeen() && !s.AviStereoOutput()) {
        const HRESULT hr = PresentFrame(s, renderer->device);
        if (hr == D3DERR_DEVICELOST && !RecoverPresentation(s))
            return;
#ifdef MIKUDANCESTUDIO_DIAG
        if (SUCCEEDED(hr)) {
            if (requireLineEnabled && lineModeRequested != 0)
                ActivateRefreshedVbCapture();
            HoldPresentCaptureFence();
        }
#endif
    }

    if (s.state.recordPlaybackStartPending)
        BeginAviPlayback(s);
}

} // namespace mikudancestudio
