#include <omp.h>
#include "scene_sampling_fixture.hpp"

namespace {

// Compare the state writes themselves, including requests that a driver can ignore.
struct StateWrites : SnapshotDeviceFixture {
    StateWrites() : SnapshotDeviceFixture(nullptr) {}
    enum Kind : DWORD {
        Sampler,
        Texture,
        Transform,
        Render,
        Light
    };
    std::vector<std::array<DWORD, 4>> calls;
    DWORD alphaCaps = 0;

    HRESULT STDMETHODCALLTYPE SetSamplerState(DWORD sampler, D3DSAMPLERSTATETYPE state,
                                              DWORD value) override {
        calls.push_back({Sampler, sampler, DWORD(state), value});
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE SetTextureStageState(DWORD stage, D3DTEXTURESTAGESTATETYPE state,
                                                   DWORD value) override {
        calls.push_back({Texture, stage, DWORD(state), value});
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE SetTransform(D3DTRANSFORMSTATETYPE state,
                                           const D3DMATRIX* matrix) override {
        std::array<DWORD, 16> values;
        std::memcpy(values.data(), matrix, sizeof *matrix);
        for (DWORD i = 0; i < values.size(); ++i)
            calls.push_back({Transform, DWORD(state), i, values[i]});
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE SetRenderState(D3DRENDERSTATETYPE state, DWORD value) override {
        calls.push_back({Render, 0, DWORD(state), value});
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE LightEnable(DWORD index, BOOL enable) override {
        calls.push_back({Light, index, 0, DWORD(enable)});
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDeviceCaps(D3DCAPS9* caps) override {
        *caps = {};
        caps->AlphaCmpCaps = alphaCaps;
        return D3D_OK;
    }
};

int CompareInitialization(const std::filesystem::path& original) {
    OriginalPhysicsModule image(original);
    using Initialize = void(__thiscall*)(D3DRenderer*);
    const auto initialize = image.Function<Initialize>(sizeof(void*) == 8 ? 0x8550 : 0x6E90);
    auto app = std::make_unique<MMDApp>();
    auto renderer = std::make_unique<D3DRenderer>();
    app->Renderer() = renderer.get();
    for (bool filtering : {false, true})
        for (bool stencil : {false, true})
            for (bool alphaTest : {false, true}) {
                StateWrites reference, port;
                reference.alphaCaps = port.alphaCaps = alphaTest ? D3DPCMPCAPS_GREATEREQUAL : 0;
                renderer->maxAnisotropy = 16;
                renderer->anisotropicFiltering = filtering;
                renderer->stencilAvailable = stencil;
                renderer->device = &reference;
                initialize(renderer.get());
                renderer->device = &port;
                InitRenderStates(app.get());
                renderer->device = nullptr;
                Check(!port.calls.empty() && reference.calls == port.calls,
                      "render and sampling state sequence differs from MMD");
            }
    std::puts(
        "Matched MMD render states, sampler writes and texture transforms in 8 configurations");
    return 0;
}

template <typename Submit> unsigned Measure(const Targets& targets, Submit submit, int repeats) {
    auto* device = targets.device;
    std::vector<DWORD> first;
    unsigned peak = 0;
    for (int i = 0; i < repeats; ++i) {
        Hr(device->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL,
                         background, 1, 0),
           "clear replay");
        Hr(device->BeginScene(), "replay scene");
        submit();
        Hr(device->EndScene(), "end replay");
        auto pixels = targets.Read();
        if (i == 0)
            first = std::move(pixels);
        else
            peak = std::max(peak, Difference(first, pixels).pixels);
    }
    return peak;
}

void InspectDraw(const Targets& targets, const IndexedDraw& draw, const ProbeShaders& shaders) {
    auto* device = targets.device;
    const auto vary = [&](DWORD mask, bool depth, bool blend, bool split) {
        Hr(draw.state->Apply(), "restore first variable draw");
        Hr(device->SetPixelShader(shaders.interpolated.p), "interpolation control");
        Hr(device->SetRenderState(D3DRS_MULTISAMPLEMASK, mask), "sample mask");
        if (!depth)
            Hr(device->SetRenderState(D3DRS_ZENABLE, FALSE), "disable depth");
        if (!blend) {
            Hr(device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE), "disable blending");
            Hr(device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE), "disable alpha test");
        }
        return Measure(
            targets,
            [&] {
                if (!split) {
                    draw.Submit(device);
                    return;
                }
                const auto half = draw.count / 2;
                Hr(device->DrawIndexedPrimitive(draw.type, draw.base, draw.minVertex, draw.vertices,
                                                draw.first, half),
                   "first half");
                Hr(device->DrawIndexedPrimitive(draw.type, draw.base, draw.minVertex, draw.vertices,
                                                draw.first + 3 * half, draw.count - half),
                   "second half");
            },
            16);
    };
    for (DWORD mask :
         {1ul, 2ul, 4ul, 8ul, 16ul, 32ul, 64ul, 128ul, 3ul, 15ul, 85ul, 170ul, 240ul, 127ul, 255ul})
        std::printf("mask=%lu peak=%u\n", mask, vary(mask, true, true, false));
    const auto noDepth = vary(255, false, true, false);
    const auto opaque = vary(255, true, false, false);
    std::printf("no_depth=%u opaque=%u", noDepth, opaque);
    if (draw.type == D3DPT_TRIANGLELIST && draw.count >= 2)
        std::printf(" split=%u", vary(255, true, true, true));
    std::puts("");
}

void Replay(Fixture& f, const Targets& targets, const FrameTransforms& frame) {
    auto& app = *f.app;
    auto* device = f.device;
    DrawList list(app);
    Hr(device->BeginScene(), "record scene");
    {
        struct Restore {
            D3DRenderer& renderer;
            IDirect3DDevice9* device;
            ~Restore() { renderer.device = device; }
        } restore{*f.renderer, device};
        app.Renderer()->device = &list;
        RenderModelsEffect(&app, frame.world);
    }
    Hr(device->EndScene(), "end record");
    Check(!list.calls.empty(), "no indexed model draws to replay");
    std::printf("recorded %zu draws\n", list.calls.size());
    ProbeShaders shaders(f);
    bool found = false;
    for (size_t n = 0; n < list.calls.size(); ++n) {
        const auto& draw = list.calls[n];
        if (!found) {
            const auto prefix = Measure(
                targets,
                [&] {
                    for (size_t j = 0; j <= n; ++j)
                        list.calls[j].Issue(device);
                },
                6);
            if (!prefix)
                continue;
            std::printf("first prefix: draw=%zu peak=%u\n", n, prefix);
            found = true;
            InspectDraw(targets, draw, shaders);
        }
        const auto peak = Measure(targets, [&] { draw.Issue(device); }, 8);
        if (!peak)
            continue;
        const auto control = [&](IDirect3DPixelShader9* shader, bool white) {
            return Measure(
                targets,
                [&] {
                    Hr(draw.state->Apply(), "restore material");
                    if (shader)
                        Hr(device->SetPixelShader(shader), "override pixel shader");
                    if (white)
                        Hr(device->SetTexture(0, f.renderer->shadowFallbackTexture),
                           "white shadow");
                    draw.Submit(device);
                },
                8);
        };
        const auto white = control(nullptr, true);
        const auto solid = control(shaders.solid.p, false);
        const auto varying = control(shaders.interpolated.p, false);
        std::printf("draw=%zu pass=%d slot=%d material=%d peak=%u white=%u solid=%u varying=%u\n",
                    n, static_cast<int>(draw.pass), draw.slot, draw.material, peak, white, solid,
                    varying);
    }
    if (!found)
        std::puts("no variation observed in the recorded draw prefixes");
}

void Probe(Fixture& f, const FrameTransforms& frame, D3DMULTISAMPLE_TYPE samples, DWORD quality,
           int index) {
    Targets targets(f, samples, quality);
    auto& app = *f.app;
    auto* device = f.device;
    for (bool aa : {false, true}) {
        if (aa && !samples)
            continue;
        const int repeats = !index ? 3 : (!aa && samples == D3DMULTISAMPLE_8_SAMPLES ? 32 : 12);
        for (bool mip : {false, true}) {
            f.renderer->anisotropicFiltering = mip;
            InitRenderStates(&app);
            Hr(device->SetRenderState(D3DRS_MULTISAMPLEANTIALIAS, aa), "toggle MSAA");
            std::vector<DWORD> reference, shadow;
            unsigned different = 0, maximum = 0, changing = 0;
            int x = -1, y = -1;
            for (int i = 0; i <= repeats; ++i) {
                Hr(device->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL,
                                 background, 1, 0),
                   "clear");
                Hr(device->BeginScene(), "begin");
                RenderShadowMap(&app, frame);
                RenderModelsEffect(&app, frame.world);
                Hr(device->EndScene(), "end");
                if (i == 0)
                    continue;
                const auto pixels = targets.Read();
                Check(pixels == targets.Read(), "two resolves of a single draw differ");
                if (i == 1) {
                    Check(pixels == targets.Read(true), "unfiltered resolve differs");
                    reference = pixels;
                    shadow = ShadowPixels(device, f.renderer->shadowSurface, {});
                    Check(std::any_of(reference.begin(), reference.end(),
                                      [](DWORD pixel) { return pixel != background; }),
                          "empty frame");
                } else {
                    if (i == repeats)
                        Check(shadow == ShadowPixels(device, f.renderer->shadowSurface, {}),
                              "shadow changed on frozen geometry");
                    const Difference diff(reference, pixels);
                    if (diff.pixels && x < 0) {
                        const auto pixel =
                            std::mismatch(reference.begin(), reference.end(), pixels.begin())
                                .first -
                            reference.begin();
                        x = int(pixel % width);
                        y = int(pixel / width);
                    }
                    different = std::max(different, diff.pixels);
                    maximum = std::max(maximum, diff.maximum);
                    changing += diff.pixels != 0;
                }
            }
            std::printf(
                "frame=%d samples=%d quality=%lu aa=%d mip=%d repeats=%d changed=%u peak=%u "
                "max=%u first=(%d,%d)\n",
                index, samples, quality, aa, mip, repeats, changing, different, maximum, x, y);
            if (!index)
                Check(!different, "synthetic triangle changed on redraw");
            if (index == 3 && samples == D3DMULTISAMPLE_8_SAMPLES && aa && mip)
                Replay(f, targets, frame);
        }
    }
}

int Run(const std::filesystem::path& project) {
    omp_set_num_threads(1);
    Fixture f(false, D3DCREATE_HARDWARE_VERTEXPROCESSING);
    if (!f.ready)
        return 77;
    D3DCAPS9 caps{};
    Hr(f.device->GetDeviceCaps(&caps), "device caps");
    if (caps.DeviceType != D3DDEVTYPE_HAL || D3DSHADER_VERSION_MAJOR(caps.PixelShaderVersion) < 3)
        return 77;
    D3DADAPTER_IDENTIFIER9 adapter{};
    Hr(f.d3d->GetAdapterIdentifier(0, 0, &adapter), "adapter");
    std::printf("%s HAL, max anisotropy %lu\n", adapter.Description, caps.MaxAnisotropy);
    f.renderer->maxAnisotropy = caps.MaxAnisotropy;
    SamplingTextures textures(f);
    StandardEffect effect(*f.renderer, f.device, 3);
    Prepare(f, project);
    if (!project.empty()) {
        f.renderer->renderTargetWidth = std::min(caps.MaxTextureWidth, 2048ul);
        f.renderer->renderTargetHeight = std::min(caps.MaxTextureHeight, 2048ul);
    }
    const int index = project.empty() ? 0 : 3;
    const auto frame = Freeze(f, index);
    unsigned tested = 0;
    for (auto samples : {D3DMULTISAMPLE_NONE, D3DMULTISAMPLE_2_SAMPLES, D3DMULTISAMPLE_4_SAMPLES,
                         D3DMULTISAMPLE_8_SAMPLES}) {
        DWORD levels = 0;
        const auto color = f.d3d->CheckDeviceMultiSampleType(0, caps.DeviceType, D3DFMT_A8R8G8B8,
                                                             TRUE, samples, &levels);
        const auto depth = f.d3d->CheckDeviceMultiSampleType(0, caps.DeviceType, D3DFMT_D24S8, TRUE,
                                                             samples, &levels);
        if (FAILED(color) || FAILED(depth) || !levels)
            continue;
        const DWORD quality = levels - 1;
        Probe(f, frame, samples, quality, index);
        ++tested;
        if (index && samples == D3DMULTISAMPLE_8_SAMPLES)
            Probe(f, Freeze(f, 5), samples, quality, 5);
    }
    return tested ? 0 : 77;
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    try {
        if (argc == 1)
            return Run({});
        if (argc == 3 && std::wcscmp(argv[1], L"--project") == 0)
            return Run(std::filesystem::canonical(argv[2]));
        if (argc == 3 && std::wcscmp(argv[1], L"--original") == 0)
            return CompareInitialization(argv[2]);
        std::fprintf(stderr,
                     "usage: scene_sampling_test [--project shared.pmm | --original MMD.exe]\n");
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
    }
    return 1;
}
