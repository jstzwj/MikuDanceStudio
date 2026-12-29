#pragma once

#include "scene_effect_fixture.hpp"
#include "../src/render/camera.hpp"
#include "../src/render/capture.hpp"
#include "../src/render/texture_sample.hpp"

namespace {
constexpr UINT width = 320, height = 180;
constexpr DWORD background = 0x00ffffff;

struct Targets {
    IDirect3DDevice9* device;
    D3DRenderer& renderer;
    Com<IDirect3DSurface9> previous, previousDepth, color, depth, resolved;

    Targets(Fixture& f, D3DMULTISAMPLE_TYPE samples, DWORD quality)
        : device(f.device), renderer(*f.renderer) {
        Hr(device->GetRenderTarget(0, previous.Out()), "previous color");
        device->GetDepthStencilSurface(previousDepth.Out());
        Hr(device->CreateRenderTarget(width, height, D3DFMT_A8R8G8B8, samples, quality, FALSE,
                                      color.Out(), nullptr),
           "sampled color");
        Hr(device->CreateDepthStencilSurface(width, height, D3DFMT_D24S8, samples, quality, TRUE,
                                             depth.Out(), nullptr),
           "sampled depth");
        Hr(device->CreateRenderTarget(width, height, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0, TRUE,
                                      resolved.Out(), nullptr),
           "resolve surface");
        Hr(device->SetRenderTarget(0, color.p), "bind sampled color");
        Hr(device->SetDepthStencilSurface(depth.p), "bind sampled depth");
        renderer.backbufferSurface = color.p;
        renderer.depthStencilSurface = depth.p;
    }

    ~Targets() {
        renderer.backbufferSurface = renderer.depthStencilSurface = nullptr;
        device->SetDepthStencilSurface(nullptr);
        device->SetRenderTarget(0, previous.p);
        device->SetDepthStencilSurface(previousDepth.p);
    }

    std::vector<DWORD> Read(bool unfiltered = false) const {
        const RECT rect{0, 0, width, height};
        if (unfiltered)
            Hr(device->StretchRect(color.p, &rect, resolved.p, &rect, D3DTEXF_NONE),
               "unfiltered copy");
        else
            Hr(capture::CopyRect(device, color.p, rect, resolved.p, &rect), "resolve");
        D3DLOCKED_RECT lock{};
        Hr(resolved->LockRect(&lock, nullptr, D3DLOCK_READONLY), "read resolved target");
        std::vector<DWORD> pixels(width * height);
        for (UINT y = 0; y < height; ++y)
            std::memcpy(pixels.data() + y * width,
                        static_cast<const char*>(lock.pBits) + y * lock.Pitch, width * 4);
        Hr(resolved->UnlockRect(), "unlock resolved target");
        return pixels;
    }
};

struct SamplingTextures {
    SharedToons ramps;
    Com<IDirect3DTexture9> shadow;
    explicit SamplingTextures(Fixture& f) : ramps(f) {
        const auto file =
            std::filesystem::path(MDS_TEST_SOURCE_DIR) / "res" / "assets" / "accessory_helper.png";
        Hr(D3DXCreateTextureFromFileExW(f.device, file.c_str(), kD3dxDefault, kD3dxDefault, 1, 0,
                                        D3DFMT_UNKNOWN, D3DPOOL_MANAGED, kD3dxDefault, kD3dxDefault,
                                        0, nullptr, nullptr, shadow.Out()),
           "ground shadow texture");
        ramps.app.ProjectedShadowRestoreTexture() = shadow.p;
    }
    ~SamplingTextures() { ramps.app.ProjectedShadowRestoreTexture() = nullptr; }
};

void Prepare(Fixture& f, const std::filesystem::path& project) {
    auto& app = *f.app;
    app.ResetSceneLight();
    app.SetProjectedShadowAmbient(1);
    app.ProjectedShadowDiffuseAlpha() = .5f;
    app.ProjectedShadowSpecularAlpha() = 1;
    if (!project.empty()) {
        f.Reload(project.c_str());
        // The GUI also reads the bottom texel of each shared Toon ramp.
        for (int slot = 1; slot <= 10; ++slot) {
            auto* texture = app.ToonTexture(slot);
            D3DSURFACE_DESC desc{};
            BYTE rgb[3];
            Check(texture && SUCCEEDED(texture->GetLevelDesc(0, &desc)) &&
                      ReadTextureSample(*texture, desc.Height, rgb),
                  "shared Toon color");
            SetToonColor(app.state.toonEdgeTable + 3 * (slot - 1), rgb);
        }
        Check(!app.PlaybackPhysicsMode() && app.CurrentFrame() == 3, "frozen frame 3 project");
    } else {
        const auto file = f.directory / "sampling.pmx";
        WriteComplexModel(file, false, true);
        auto& model = f.LoadModelFile(file, 0, 1);
        SeekModelFrame(model, 0, 0);
        ModelApplyMorphs(&model);
        SetPhysicsMode(&model, 0, app.ModelSlots(), 0);
        SetPhysicsMode(&model, 1, app.ModelSlots(), 0);
        model.shadowEnabled = 1;
        app.CameraFov() = 30;
        app.CameraDistance() = -24;
        app.CameraPosition()[1] = 10;
        app.GroundGridEnabled() = 0;
        app.GroundShadowEnabled() = 0;
        app.SelfShadowMode() = app.state.selfShadowEnabled = 1;
        app.ShadowDistance() = .01125f;
    }
    app.CameraMode() = app.PlaybackActive() = 1;
    f.renderer->aspectRatio = float(width) / height;
    f.renderer->stencilAvailable = 1;
}

FrameTransforms Freeze(Fixture& f, int index, bool overlap = false) {
    auto& app = *f.app;
    if (index == 5) {
        // The AVI samples are advanced from frame zero, not sought on the edit timeline.
        app.CurrentFrame() = 0;
        RefreshAfterFrameApply(&app);
        app.AviRecordStartFrame() = 0;
        app.AviRecordEndFrame() = 6;
        app.AviRecordFps() = 30;
        app.state.recordPlaybackStartPending = 1;
        app.state.recordSavedFrame = 3;
        BeginAviPlayback(app);
        for (int i = 0; i < index; ++i) {
            app.state.messageSeen = 1;
            PhysicsFrame(&app, 0);
            PlaybackCatchup(&app, 0);
        }
        const float expected = static_cast<float>(index) / 30.0f;
        const float actual = app.PlaybackCursorSeconds();
        std::printf("AVI frame %d cursor %.9f, expected %.9f\n", index, actual, expected);
        Check(std::memcmp(&actual, &expected, sizeof actual) == 0, "AVI cursor");
    } else if (index) {
        RefreshAfterFrameApply(&app);
    }
    if (index) {
        app.state.messageSeen = 1;
        PhysicsFrame(&app, 0);
    }
    if (overlap) {
        const HWND yaw = GetDlgItem(app.ViewportWindow(), panel::kReadoutRotYEdit);
        Check(yaw && SetWindowTextW(yaw, L"75"), "set overlap angle");
        CommitEditControl(&app, yaw);
        Check(app.CameraYaw() > 1.30f && app.CameraYaw() < 1.31f, "apply overlap angle");
    }
    ApplyCameraProjection(app);
    Check(UseEffectModelRenderer(&app), "standard shadow effect");
    const auto frame = SetupFrameWorldTransform(&app);
    for (int slot = 0; slot < kModelSlotCount; ++slot)
        if (auto* model = app.ModelSlot(slot))
            UpdateModelVertexBuffers(&app, model, &frame.world._11);
    return frame;
}

// Capture the indexed color draws once. Each replay uses the same buffers, shaders,
// constants and textures. D3D9 state blocks exclude the render and depth targets.
struct IndexedDraw {
    Com<IDirect3DStateBlock9> state;
    D3DPRIMITIVETYPE type;
    INT base;
    UINT minVertex, vertices, first, count;
    AccessoryRenderPass pass;
    int slot, material;

    void Issue(IDirect3DDevice9* device) const {
        Hr(state->Apply(), "restore draw state");
        Submit(device);
    }

    void Submit(IDirect3DDevice9* device) const {
        Hr(device->DrawIndexedPrimitive(type, base, minVertex, vertices, first, count), "replay");
    }
};

struct DrawList : SnapshotDeviceFixture {
    MMDApp& app;
    std::deque<IndexedDraw> calls;
    explicit DrawList(MMDApp& a) : SnapshotDeviceFixture(a.Renderer()->device), app(a) {}
    HRESULT STDMETHODCALLTYPE DrawIndexedPrimitive(D3DPRIMITIVETYPE type, INT base, UINT minVertex,
                                                   UINT vertices, UINT first, UINT count) override {
        auto& draw = calls.emplace_back();
        Hr(real->CreateStateBlock(D3DSBT_ALL, draw.state.Out()), "capture draw state");
        draw.type = type;
        draw.base = base;
        draw.minVertex = minVertex;
        draw.vertices = vertices;
        draw.first = first;
        draw.count = count;
        draw.pass = app.ActiveRenderPass();
        draw.slot = draw.material = -1;
        for (int i = 0; i < kModelSlotCount; ++i) {
            auto* model = app.ModelSlot(i);
            if (model && model == app.ActiveRenderObject()) {
                draw.slot = i;
                draw.material = model->currentMaterial;
                break;
            }
        }
        return real->DrawIndexedPrimitive(type, base, minVertex, vertices, first, count);
    }
};

struct ProbeShaders {
    Com<IDirect3DPixelShader9> solid, interpolated, half, count;

    explicit ProbeShaders(Fixture& f) {
        const auto file = f.directory / "sampling.fx";
        std::ofstream(file) << R"(
float4 Solid() : COLOR { return float4(0.2, 0.5, 0.75, 1); }
float4 Varying(float4 value : TEXCOORD0) : COLOR { return float4(frac(value.xyz * 20), 1); }
float4 Translucent() : COLOR { return float4(0.2, 0.5, 0.75, 0.5); }
float4 Count() : COLOR { return float4(8.0 / 255.0, 0, 0, 0.5); }
technique Sampling {
    pass A { PixelShader = compile ps_3_0 Solid(); }
    pass B { PixelShader = compile ps_3_0 Varying(); }
    pass C { PixelShader = compile ps_3_0 Translucent(); }
    pass D { PixelShader = compile ps_3_0 Count(); }
}
)";
        Com<ID3DXEffect> effect;
        Hr(D3DXCreateEffectFromFileW(f.device, file.c_str(), nullptr, nullptr, 0, nullptr,
                                     effect.Out(), nullptr),
           "compile sampling controls");
        UINT index = 0;
        for (auto* shader : {&solid, &interpolated, &half, &count}) {
            D3DXPASS_DESC desc{};
            Hr(effect->GetPassDesc(effect->GetPass(effect->GetTechnique(0), index++), &desc),
               "sampling control pass");
            Hr(f.device->CreatePixelShader(desc.pPixelShaderFunction, shader->Out()),
               "sampling control shader");
        }
    }
};

} // namespace
