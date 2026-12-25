#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <objbase.h>
#include <vfw.h>

#include <cstdint>
#include <cstdlib>
#include <new>

#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "../render/device_lifecycle.hpp"
#include "mikudancestudio/mme_bridge.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/scene_ownership.hpp"

namespace mikudancestudio {

void DisposeAccessory(mdl::AccessoryRecord* accessory);

namespace {

void DisposeAudioContext(WaveAudioContext* audio) {
    CloseDataFile(audio);
    if (audio->directSound)
        audio->directSound->Release();
    std::free(audio->waveformMax);
    std::free(audio->waveformMin);
}

void DisposeRenderer(D3DRenderer& renderer) {
    ReleaseResource(renderer.effect);
    ReleaseResource(renderer.shadowFallbackTexture);
    ReleaseResource(renderer.lineVertexBuffer);
    for (auto& entry : renderer.resourcePool) {
        std::free(entry.path);
        ReleaseResource(entry.texture);
    }
    for (auto locale : renderer.localeTable)
        if (locale)
            _free_locale(locale);
    DestroyStereoHandle(renderer);
    ReleaseResource(renderer.device);
    ReleaseResource(renderer.d3d9);
}

} // namespace

void ShutdownCleanup(MMDApp* app) {
    auto& s = *app;

    delete[] s.SelectNavRecords();
    s.SelectNavRecords() = nullptr;

    if (s.state.depthDeviceEnabled != 0) {
        s.OpenNi().clean();
        s.state.depthDeviceEnabled = 0;
    }
    if (HMODULE mod = s.state.oniModule) {
        FreeLibrary(mod);
        s.state.oniModule = nullptr;
        s.OpenNi() = {};
    }

    if (auto* recorder = std::exchange(s.Recorder(), nullptr)) {
        TeardownDShowGraph(recorder);
        delete recorder;
    }
    if (s.FloatingWindow() != nullptr)
        CloseSeparateWindow(app);

    CloseSceneVideo(s);
    if (std::exchange(s.AviInitialized(), false))
        AVIFileExit();
    if (s.AviDrawDib()) {
        DrawDibClose(static_cast<HDRAWDIB>(s.AviDrawDib()));
        s.AviDrawDib() = nullptr;
    }

    mme::OnDeviceDestroyed(app);
    ReleaseDeviceSurfaces(s);
    s.ReleaseCaptureReadbackPixels();
    ReleaseResource(s.LeftViewportVertices());
    ReleaseResource(s.RightViewportVertices());
    ReleaseResource(s.GroundPlaneVertices());
    for (int i = 0; i < 11; ++i)
        ReleaseResource(s.ToonTexture(i));
    ReleaseResource(s.ProjectedShadowRestoreTexture());

    delete s.RecordingCompletionFlag();
    s.RecordingCompletionFlag() = nullptr;
    std::free(std::exchange(s.RigidScratchArray(), nullptr));
    std::free(std::exchange(s.JointScratchArray(), nullptr));
    ::operator delete(s.SelectableBoneIndices());
    s.SelectableBoneIndices() = nullptr;

    ReleaseResource(s.GroundGridIndices());
    ReleaseResource(s.GroundGridVertices());
    ReleaseResource(s.OverlayVertices());
    ReleaseResource(s.SpriteOverlayVertices());
    ReleaseResource(s.SceneFontTexture());
    ReleaseResource(s.OverlayTexture());
    ReleaseResource(s.AviOverlayVertices());
    ReleaseResource(s.PictureOverlayVertices());
    ReleaseResource(s.PictureBackgroundTexture());

    ReleaseGlobalTimelineTracks(s);
    ReleaseAccessoriesAndTracks(s);
    ReleaseSceneModels(s);
    s.ReleaseClipboardBuffers();
    s.ReleaseTimelineSelectionRecords();

    DeleteDC(std::exchange(s.TimelineDC(), nullptr));
    DeleteDC(std::exchange(s.PanelDC(), nullptr));
    DeleteDC(std::exchange(s.CurveDC(), nullptr));
    DeleteObject(std::exchange(s.TimelineBitmap(), nullptr));
    DeleteObject(std::exchange(s.PanelBitmap(), nullptr));
    DeleteObject(std::exchange(s.PanelSpareBitmap(), nullptr));
    DeleteObject(std::exchange(s.CurveBitmap(), nullptr));
    DeleteObject(std::exchange(s.state.bmpRes101, nullptr));
    DeleteObject(std::exchange(s.state.bmpRes119, nullptr));
    DeleteObject(std::exchange(s.state.hFontUI, nullptr));
    for (auto& brush : s.state.brushes)
        if (brush)
            DeleteObject(std::exchange(brush, nullptr));

    if (PhysicsScene* phys = s.Physics()) {
        DisposePhysicsWorld(phys);
        delete phys;
        s.Physics() = nullptr;
    }
    if (auto* acc = s.AxisMeshObject()) {
        DisposeAccessory(acc);
        delete acc;
        s.AxisMeshObject() = nullptr;
    }
    if (WaveAudioContext* audio = s.Audio()) {
        DisposeAudioContext(audio);
        delete audio;
        s.Audio() = nullptr;
    }
    if (auto* renderer = s.Renderer()) {
        DisposeRenderer(*renderer);
        delete renderer;
        s.Renderer() = nullptr;
    }
    if (std::exchange(s.ComInitialized(), false))
        CoUninitialize();
}

} // namespace mikudancestudio
