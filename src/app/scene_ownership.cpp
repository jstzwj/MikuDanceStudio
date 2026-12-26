// ===========================================================================
// MikuDanceStudio - scene-resident allocation teardown
// ===========================================================================
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <vfw.h>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <utility>

#include "../model/global_key_track.hpp"
#include "../window/window_timers.hpp"

#include "mikudancestudio/accessory_layout.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/scene_ownership.hpp"

namespace mikudancestudio {

namespace {

// Porting-era trace under MIKUDANCESTUDIO_PMM_TRACE_DIR (CMake option
// MIKUDANCESTUDIO_DIAG, default OFF); the OFF stub keeps the call sites
// valid and inlines away to nothing.
#ifdef MIKUDANCESTUDIO_DIAG
void TraceAccessoryRelease(int slot, const char* phase, const void* track) {
    const char* directory = std::getenv("MIKUDANCESTUDIO_PMM_TRACE_DIR");
    if (directory == nullptr || directory[0] == '\0')
        return;
    char path[MAX_PATH];
    sprintf_s(path, "%s\\pmm_model_load.log", directory);
    FILE* stream = nullptr;
    if (fopen_s(&stream, path, "ab") != 0 || stream == nullptr)
        return;
    fprintf(stream, "stage=accessory-track-%s slot=%d track=%p\r\n", phase, slot, track);
    fclose(stream);
}
#else
inline void TraceAccessoryRelease(int, const char*, const void*) {
}
#endif

} // namespace

void ResetCameraAttachment(MMDApp& app) {
    app.CameraParentModel() = -1;
    app.CameraParentBone() = 0;
    auto& basis = app.CameraAttachmentBasis();
    basis = {};
    basis._11 = basis._22 = basis._33 = basis._44 = 1.0f;
}

void CloseSceneVideo(MMDApp& app) {
    if (app.AviFrameReader()) {
        AVIStreamGetFrameClose(static_cast<PGETFRAME>(app.AviFrameReader()));
        app.AviFrameReader() = nullptr;
    }
    if (app.AviStream()) {
        AVIStreamRelease(static_cast<PAVISTREAM>(app.AviStream()));
        app.AviStream() = nullptr;
    }
    if (app.AviFile()) {
        AVIFileRelease(static_cast<PAVIFILE>(app.AviFile()));
        app.AviFile() = nullptr;
    }
}

void ClearVideoBackground(MMDApp& app) {
    CloseSceneVideo(app);
    app.AviBackgroundEnabled() = 0;
    app.AviBackgroundPath()[0] = L'\0';
    if (app.AviBackgroundSurface()) {
        app.AviBackgroundSurface()->Release();
        app.AviBackgroundSurface() = nullptr;
    }
    if (app.AviBackgroundTexture()) {
        app.AviBackgroundTexture()->Release();
        app.AviBackgroundTexture() = nullptr;
    }
}

void ClearSceneMedia(MMDApp& app) {
    ClearVideoBackground(app);
    if (auto* picture = std::exchange(app.PictureBackgroundTexture(), nullptr))
        picture->Release();
    app.PictureBackgroundEnabled() = 0;
    app.PictureBackgroundPath()[0] = L'\0';

    if (auto* audio = app.Audio()) {
        if (audio->mainWindow)
            KillTimer(audio->mainWindow, timer::kAudioSeek);
        CloseDataFile(audio);
        std::free(std::exchange(audio->waveformMax, nullptr));
        std::free(std::exchange(audio->waveformMin, nullptr));
        audio->waveformColumns = 0;
        audio->path[0] = L'\0';
    }
    app.WaveEnabled() = 0;
    app.AudioSeekReady() = 0;
    app.WavePath()[0] = L'\0';
}

void AllocateGlobalTimelineTracks(MMDApp& app) {
    app.CameraKeys() = NewZeroedTrack<mdl::CameraKey>();
    app.LightKeys() = NewZeroedTrack<mdl::LightKey>();
    app.ShadowKeys() = NewZeroedTrack<mdl::SelfShadowKey>();
    app.GravityKeys() = NewZeroedTrack<mdl::GravityKey>();
}

void AllocateAccessoryTrack(MMDApp& app, int slot) {
    auto* keys = NewZeroedTrack<mdl::AccessoryKey>();
    keys[0].visible = 1;
    keys[0].parentModel = -1;
    keys[0].scale = 1.0f;
    keys[0].opacity = 1.0f;
    app.AccessoryKeys(slot) = keys;
}

void AllocateAccessoryTracks(MMDApp& app) {
    for (int slot = 0; slot < mdl::kAccessorySlotCount; ++slot) {
        AllocateAccessoryTrack(app, slot);
        app.AccessorySlot(slot) = nullptr;
    }
}

void InitializeDefaultTracks(MMDApp& app) {
    auto* camera = app.CameraKeys();
    camera[0].distance = -45.0f;
    camera[0].eye[1] = 10.0f;
    camera[0].perspective = 0;
    camera[0].fov = 30;
    camera[0].parentBone = 0;
    for (std::size_t rec = 0; rec < mdl::kTimelineKeyCapacity; ++rec) {
        camera[rec].parentModel = -1;
        mdl::ResetCameraInterpolation(camera[rec]);
    }

    app.CameraFov() = 30.0f;
    app.ResetSceneLight();
    auto* device = app.Renderer()->device;
    device->SetLight(0, &app.SceneLight());
    device->LightEnable(0, TRUE);
    auto& lightKey = app.LightKeys()[0];
    lightKey.color[0] = 0.602f;
    lightKey.color[1] = 0.602f;
    lightKey.color[2] = 0.602f;
    lightKey.direction[0] = -0.5f;
    lightKey.direction[1] = -1.0f;
    lightKey.direction[2] = 0.5f;
    auto& shadow = app.ShadowKeys()[0];
    shadow.mode = app.Renderer()->standardEffectAvailable != 0;
    shadow.distance = 0.01125f;
    auto& gravity = app.GravityKeys()[0];
    gravity.noiseEnabled = 0;
    gravity.noise = 10;
    gravity.acceleration = 9.8f;
    gravity.direction[1] = -1.0f;
}

void ReleaseSceneModels(MMDApp& app) {
    for (int slot = 0; slot < kModelSlotCount; ++slot) {
        mdl::ModelRecord*& model = app.ModelSlot(slot);
        if (model == nullptr)
            continue;
        ModelDispose(model);
        ::operator delete(model);
        model = nullptr;
    }
}

void ReleaseGlobalTimelineTracks(MMDApp& app) {
    if (app.CameraKeys() != nullptr) {
        ::operator delete(app.CameraKeys());
        app.CameraKeys() = nullptr;
    }
    if (app.LightKeys() != nullptr) {
        ::operator delete(app.LightKeys());
        app.LightKeys() = nullptr;
    }
    if (app.ShadowKeys() != nullptr) {
        ::operator delete(app.ShadowKeys());
        app.ShadowKeys() = nullptr;
    }
    if (app.GravityKeys() != nullptr) {
        ::operator delete(app.GravityKeys());
        app.GravityKeys() = nullptr;
    }
}

void ReleaseAccessoryAndTrack(MMDApp& app, int slot) {
    mdl::AccessoryRecord*& accessory = app.AccessorySlot(slot);
    if (accessory != nullptr) {
        DisposeAccessory(accessory);
        ::operator delete(accessory);
        accessory = nullptr;
    }
    mdl::AccessoryKey*& track = app.AccessoryKeys(slot);
    if (track != nullptr) {
        TraceAccessoryRelease(slot, "before-free", track);
        ::operator delete(track);
        TraceAccessoryRelease(slot, "after-free", nullptr);
        track = nullptr;
    }
}

void ReleaseAccessoriesAndTracks(MMDApp& app) {
    for (int slot = 0; slot < mdl::kAccessorySlotCount; ++slot)
        ReleaseAccessoryAndTrack(app, slot);
}

} // namespace mikudancestudio
