#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "../physics/physics_step.hpp"

#include "mikudancestudio/globals.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/panel_controls.hpp"

namespace mikudancestudio {
namespace {

float UnsignedFrame(std::int32_t v) {
    return static_cast<float>(static_cast<std::uint32_t>(v));
}

#ifdef MIKUDANCESTUDIO_DIAG
int tracePlayLeft = -1;

void TraceSubstep(MMDApp& app, float target) {
    const auto* path = std::getenv("MIKUDANCESTUDIO_TRACE_PLAY");
    if (tracePlayLeft <= 0 || !path)
        return;
    --tracePlayLeft;
    const auto* model = app.ModelSlot(0);
    if (!model)
        return;
    if (auto* stream = std::fopen(path, "a")) {
        std::fprintf(stream, "sub cursor=%.5f target=%.5f bones=", app.PlaybackCursorSeconds(),
                     target);
        for (unsigned i = 0; i < model->boneCount && i < 8; ++i) {
            std::uint32_t bits[4];
            std::memcpy(bits, model->boneTable[i].rotQuat, sizeof(bits));
            std::fprintf(stream, "%08X%08X%08X%08X,", bits[0], bits[1], bits[2], bits[3]);
        }
        std::fputc('\n', stream);
        std::fclose(stream);
    }
}
#endif

void AdvanceToTime(MMDApp& app, float target, int mode, bool skipSelected) {
    auto& cursor = app.PlaybackCursorSeconds();
    if (mode >= 1) {
        auto* scene = app.Physics();
        auto* world = scene ? scene->world : nullptr;
        // Leave the last interval for PhysicsFrame, including a full step at an exact boundary.
        cursor += kPhysicsStep;
        while (world && cursor < target) {
            PlaybackPoseAdvance(&app, 1);
            const int skip = skipSelected && !app.CameraMode() ? app.SelectedModelSlot() : -1;
            EvaluateModelPoses(app, false, mode, skip);
            SyncKinematicBodies(app, skip);
#ifdef MIKUDANCESTUDIO_DIAG
            if (std::getenv("MIKUDANCESTUDIO_TRACE_STEPS"))
                std::fprintf(stderr, "CATCHUP step (cursor behind target)\n");
#endif
            StepPhysicsWorld(*world);
            g_CatchupDtBudget -= kPhysicsStep;
            cursor += kPhysicsStep;
#ifdef MIKUDANCESTUDIO_DIAG
            if (!app.FrameStepPlayback())
                TraceSubstep(app, target);
#endif
        }
    }
    cursor = target;
    PlaybackPoseAdvance(&app, 0);
}

void AdvanceRecordingCounter(MMDApp& app) {
    auto& count = app.state.recordedFrameCount;
    if (!app.AviStereoOutput()) {
        const auto shown = static_cast<int>(static_cast<float>(count * 30) / app.AviRecordFps() +
                                            UnsignedFrame(app.AviRecordStartFrame()));
        wchar_t caption[256];
        if (app.EnglishUI())
            swprintf_s(caption, L" %dframe recording(until %dframe)", shown,
                       app.AviRecordEndFrame());
        else
            swprintf_s(caption, L" %d", shown);
        SetWindowTextW(app.RecordingWindow(), caption);
    }
    ++count;
}

void FrameStepBeyondEnd(MMDApp* app) {
    auto& s = *app;
    DShowRecorder* recorder = s.Recorder();
    IPushSource* push =
        recorder != nullptr ? static_cast<IPushSource*>(recorder->framePush) : nullptr;
    unsigned char* flagPtr = s.RecordingCompletionFlag();

    auto capture = [&]() -> long {
#ifdef MIKUDANCESTUDIO_DIAG
        static int capCount = 0;
#endif
        if (push == nullptr)
            return 0;

#ifdef MIKUDANCESTUDIO_DIAG
        if (getenv("MIKUDANCESTUDIO_TRACE_REC")) {
            if (++capCount <= 5 || capCount % 60 == 0) {
                FILE* tf = fopen(getenv("MIKUDANCESTUDIO_TRACE_REC"), "a");
                if (tf) {
                    fprintf(tf, "capture#%d push=%p flag=%d\n", capCount, static_cast<void*>(push),
                            (int)*flagPtr);
                    fclose(tf);
                }
            }
        }
#endif
        return push->GetStreamingState(flagPtr);
    };

    capture();
    while (*flagPtr == 0) {
        if (push == nullptr)
            break;
        if (capture() == static_cast<long>(0x80004005))
            break;
        MSG msg;
        while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
        Sleep(1);
    }
    Sleep(500);
    FinishAviRecord(app);
}

void PlayingBeyondEnd(MMDApp* app) {
    auto& s = *app;
    WaveAudioContext* audio = s.Audio();
    if (s.WaveEnabled() != 0) {
        CloseDataFile(audio);
        WaveStartPlayback(audio);
    }

    if (s.PlaybackLoopEnabled() != 0) {
        char text[8];
        GetWindowTextA(GetDlgItem(static_cast<HWND>(s.Hwnd()), panel::kPlayStartFrameEdit), text,
                       8);
        const std::int32_t frame = std::atol(text);

        s.PlaybackStartSeconds() = UnsignedFrame(frame) / 30.0f;
        s.PlaybackPhysicsMode() = s.SavedPlaybackPhysicsMode();
        s.PlaybackCursorSeconds() = s.PlaybackStartSeconds();
        UpdateBoneFrames(app);
        if (s.WaveEnabled() != 0 && s.AutomaticFrameAdvanceEnabled() == 0) {
            SetFrameNormalized(s.FrameNormalization());
            WaveSeekAndFeed(audio, static_cast<double>(s.PlaybackStartSeconds()));
        }
        s.PlaybackClockAnchorLow() = s.TimeNowLow();
        s.PlaybackClockAnchorHigh() = s.TimeNowHigh();
        PlaybackPoseAdvance(app, 0);
        return;
    }

    s.PlaybackActive() = 0;
    StopPlayback(app);
    SendMessageA(GetDlgItem(static_cast<HWND>(s.Hwnd()), panel::kPlayButton), BM_SETCHECK, 0, 0);
}

} // namespace

void PlaybackCatchup(MMDApp* app, unsigned char selActive) {
    auto& s = *app;
    const bool selSkip = selActive != 0;

    if (s.FrameStepPlayback())
        AdvanceRecordingCounter(s);

    if (s.state.messageSeen == 0)
        return;

    g_CatchupDtBudget = s.state.deltaTime;
    if (s.PlaybackActive() == 0)
        return;

    const int mode = s.PlaybackPhysicsMode();

    if (s.FrameStepPlayback() != 0) {

        const std::int32_t n = s.state.recordedFrameCount;
        const std::int32_t frameA = s.AviRecordStartFrame();
        const float fps = s.AviRecordFps();
        g_CatchupDtBudget = 1.0f / fps;
        // Keep the cursor's float multiplication separate from the integer display calculation.
        const float term = static_cast<float>(n) * 30.0f / fps + UnsignedFrame(frameA);
        const float target = term / 30.0f;
        const std::uint32_t gate = static_cast<std::uint32_t>(static_cast<std::int64_t>(term));
        const std::uint32_t limit = static_cast<std::uint32_t>(s.AviRecordEndFrame() + 1);
        if (gate < limit) {
            AdvanceToTime(s, target, mode, false);
            return;
        }
        FrameStepBeyondEnd(app);
        return;
    }

#ifdef MIKUDANCESTUDIO_DIAG
    static int tracePassLeft = -1;
    if (const char* tp = getenv("MIKUDANCESTUDIO_TRACE_PLAY")) {
        if (tracePlayLeft < 0) {
            FILE* tf = fopen(tp, "a");
            if (tf) {
                fprintf(tf, "play-start end=%f cursor=%f count=%d\n", s.PlaybackEndSeconds(),
                        s.PlaybackCursorSeconds(), mode);
                fclose(tf);
            }
            tracePlayLeft = 400;
            tracePassLeft = 100;
            mdl::ModelRecord* model = s.ModelSlot(0);
            FILE* tf2 = fopen(tp, "a");
            if (tf2 && model != nullptr) {
                const std::int32_t boneCnt = model->boneCount;
                unsigned char* const active = model->boneTrackActive;
                std::uint32_t* const cursors = model->boneKeyCursors;
                mikudancestudio::mdl::BoneRecord* const bones = model->boneTable;
                const mdl::BoneKey* const keyList = model->boneKeys;
                fprintf(tf2, "loadstate boneCnt=%d\n", boneCnt);
                for (int b = 0; b < boneCnt && b < 12; ++b)
                    fprintf(tf2,
                            "bone%d active=%d cursor=%d quat=%08X "
                            "keyframe=%d nextframe=%d\n",
                            b, active ? active[b] : -1, cursors ? cursors[b] : -1,
                            *reinterpret_cast<std::uint32_t*>(&bones[b].rotQuat[0]),
                            (keyList && cursors) ? static_cast<int>(keyList[cursors[b]].frame) : -1,
                            (keyList && cursors && keyList[cursors[b]].next != 0)
                                ? static_cast<int>(keyList[keyList[cursors[b]].next].frame)
                                : -1);
                fclose(tf2);
            } else if (tf2) {
                fclose(tf2);
            }
        }
    }
#endif
    const std::uint64_t now = (static_cast<std::uint64_t>(s.TimeNowHigh()) << 32) | s.TimeNowLow();
    const std::uint64_t t0 = (static_cast<std::uint64_t>(s.PlaybackClockAnchorHigh()) << 32) |
                             s.PlaybackClockAnchorLow();

    const std::int64_t elapsed = static_cast<std::int64_t>(now - t0);
    const float target = static_cast<float>(elapsed) * s.MilliToSec() + s.PlaybackStartSeconds();
    const float end = s.PlaybackEndSeconds();

#ifdef MIKUDANCESTUDIO_DIAG
    if (tracePassLeft > 0) {
        --tracePassLeft;
        if (FILE* tf = fopen(getenv("MIKUDANCESTUDIO_TRACE_PLAY"), "a")) {
            fprintf(tf,
                    "pass cursor=%.5f target=%.5f end=%.5f elapsed=%.3f "
                    "b330=%d sel=%d\n",
                    s.PlaybackCursorSeconds(), target, end, static_cast<double>(elapsed),
                    s.PlaybackActive(), selSkip);
            fclose(tf);
        }
    }
#endif

    if (end < target) {
        s.PlaybackCursorSeconds() = target;
        PlayingBeyondEnd(app);
        return;
    }
    AdvanceToTime(s, target, mode, selSkip);
}

} // namespace mikudancestudio
