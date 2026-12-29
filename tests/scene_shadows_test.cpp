#include <cmath>
#include <omp.h>
#include "scene_sampling_fixture.hpp"
#include "original_commands.hpp"

namespace {
struct View {
    const char* name;
    float edge;
    bool ground;
    bool blend;
    int mode;
    int range = 8875;
};

constexpr View views[] = {
    {"base", 1, true, true, 1},         {"opaque_ground", 1, true, false, 1},
    {"no_ground", 1, false, true, 1},   {"no_edges", 0, false, true, 1},
    {"thin", .5f, false, true, 1},      {"thick", 2, false, true, 1},
    {"mode2", 1, false, true, 2},       {"near", 1, false, true, 2, 6500},
    {"fixed", 1, false, true, 0},       {"fixed_no_edges", 0, false, true, 0},
    {"fixed_ground", 1, true, true, 0}, {"restored", 1, true, true, 1},
};

void CheckStream(IDirect3DVertexBuffer9* stream, const std::vector<unsigned char>& expected,
                 const char* name, int slot) {
    auto actual = Buffer(stream);
    if (actual == expected)
        return;
    const auto offset =
        std::mismatch(expected.begin(), expected.end(), actual.begin(), actual.end()).first -
        expected.begin();
    std::fprintf(stderr, "slot %d %s first mismatch at byte %zu\n", slot, name, size_t(offset));
    throw std::runtime_error("native skinning differs");
}

void Skin(Fixture& f, const FrameTransforms& frame, OriginalPhysicsModule* native) {
    auto& app = *f.app;
    for (int slot = 0; slot < kModelSlotCount; ++slot) {
        auto* model = app.ModelSlot(slot);
        if (!model)
            continue;
        UpdateModelVertexBuffers(&app, model, &frame.world._11);
        if (!native)
            continue;
        const auto surface = Buffer(model->vertexBuffer);
        const auto edge = Buffer(model->vertexBuffer2);
        OriginalModelCalls{*native, model, f.renderer.get()}.Skin(app, D3DXMATRIX(frame.world));
        CheckStream(model->vertexBuffer, surface, "surface", slot);
        CheckStream(model->vertexBuffer2, edge, "edge", slot);
    }
}

Image Render(Fixture& f, const Targets& target, const FrameTransforms& frame,
             IDirect3DStateBlock9& initial, OriginalPhysicsModule* native) {
    auto& app = *f.app;
    auto* device = f.device;
    Hr(initial.Apply(), "restore frame state");
    const bool shadow = UseEffectModelRenderer(&app);
    Check(shadow == (app.SelfShadowMode() != 0), "unexpected render path");
    if (shadow) {
        app.LightViewProjection() = D3DMATRIX{};
        app.WorldViewProjection() = D3DMATRIX{};
        if (auto* surface = f.renderer->shadowSurface)
            Hr(device->ColorFill(surface, nullptr, 0), "discard previous shadow depth");
    }
    Hr(device->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, background,
                     1, 0),
       "clear");
    Hr(device->BeginScene(), "begin shadow scene");
    Image image;
    if (native) {
        OriginalRenderApp original(app);
        Check(original.UsesSelfShadow() == shadow, "self-shadow gate");
        if (shadow) {
            original.Shadow(*native, D3DXMATRIX(frame.view), D3DXMATRIX(frame.world));
            image.light = original.LightMatrix();
        }
        original.Frame(*native, D3DXMATRIX(frame.world));
    } else if (shadow) {
        RenderShadowMap(&app, frame);
        image.light = app.LightViewProjection();
        RenderModelsEffect(&app, frame.world);
    } else {
        RenderModelsFixed(&app, frame.world);
    }
    Hr(device->EndScene(), "end shadow scene");
    image.color = target.Read();
    if (shadow)
        image.shadow = ShadowPixels(device, f.renderer->shadowSurface, {});
    return image;
}

void Compare(const Image& port, const Image& reference) {
    const ShadowDifference depth(port.shadow, reference.shadow);
    const Difference color(port.color, reference.color);
    std::printf("depth_diff=%u max_ulp=%lu rgba_diff=%u max=%u\n", depth.pixels, depth.maximumUlp,
                color.pixels, color.maximum);
    SameImage(port, reference, "light matrix, R32F depth or final color changed");
}

void CheckComposition(Fixture& f, const Targets& target, IDirect3DStateBlock9& initial,
                      const Image& base, const std::vector<DWORD>& fixed) {
    auto& app = *f.app;
    ViewportQuads quads(app);
    auto* buffer = app.LeftViewportVertices();
    void* pixels = nullptr;
    Hr(buffer->Lock(0, kBackgroundQuadBytes, &pixels, 0), "lock shadow preview");
    constexpr UINT size = width / 3;
    WriteScreenQuad(static_cast<TexturedScreenVertex*>(pixels), width - size, 0, width, size, 0, 0,
                    1, 1, 0xffffffff);
    Hr(buffer->Unlock(), "unlock shadow preview");
    auto frame = [&](int mode, bool preview) {
        Hr(initial.Apply(), "restore scene for composition");
        app.SelfShadowCompositionEnabled() = preview;
        app.SelfShadowMode() = mode;
        app.MessageSeen() = 1;
        Check(RenderFrameScene(&app), "render complete scene");
        return target.Read();
    };

    Check(frame(1, false) == base.color, "frame driver changed shadowed scene");
    const auto preview = frame(1, true);
    Check(preview != base.color, "missing shadow preview");
    for (UINT y = 0; y < height; ++y)
        for (UINT x = 0; x < width; ++x)
            if (x < width - size || y >= size)
                Check(preview[y * width + x] == base.color[y * width + x],
                      "shadow preview changed pixels outside the quad");
    Check(ShadowPixels(f.device, f.renderer->shadowSurface, {}) == base.shadow,
          "compositing changed shadow depth");
    Check(frame(0, true) == fixed, "preview leaked into fixed-function rendering");
    Check(frame(1, false) == base.color, "disabling preview did not restore the frame");
}

struct GeometryCounts : SnapshotDeviceFixture {
    MMDApp& app;
    unsigned depth = 0, projected = 0, outline = 0, surface = 0;
    explicit GeometryCounts(Fixture& f) : SnapshotDeviceFixture(f.device), app(*f.app) {}
    HRESULT STDMETHODCALLTYPE DrawIndexedPrimitive(D3DPRIMITIVETYPE type, INT base, UINT minVertex,
                                                   UINT vertices, UINT first, UINT count) override {
        switch (app.ActiveRenderPass()) {
        case AccessoryRenderPass::ModelEffect:
            ++depth;
            break;
        case AccessoryRenderPass::ProjectedGroundShadow:
            ++projected;
            break;
        case AccessoryRenderPass::ModelOutline:
            ++outline;
            break;
        case AccessoryRenderPass::Effect:
            ++surface;
            break;
        default:
            throw std::runtime_error("unexpected triangle pass");
        }
        return real->DrawIndexedPrimitive(type, base, minVertex, vertices, first, count);
    }
};

void MaterialBoundaries(Fixture& f, const FrameTransforms& frame, const Targets& target,
                        IDirect3DStateBlock9& initial, OriginalPhysicsModule* native) {
    auto& app = *f.app;
    auto& material = app.ModelSlot(0)->materials[0];
    const auto saved = material;
    const auto alpha = .98f;
    struct Case {
        float diffuse, edge;
        unsigned skipFlags;
        bool outline, depth, ground;
    };
    const Case cases[] = {
        {std::nextafter(alpha, 0.f), 1, 0, true, true, true},
        {alpha, 1, 0, true, false, true},
        {std::nextafter(alpha, 1.f), 1, 0, true, true, true},
        {1, 0, 0, true, false, false},
        {1, -1, 0, false, false, false},
        {1, 1, 2, true, true, false},
        {1, 1, 4, true, false, true},
        {1, 1, 0, false, true, true},
    };
    for (const auto& test : cases) {
        material.diffuse[3] = test.diffuse;
        material.edgeColor[3] = test.edge;
        material.flags = static_cast<BYTE>(saved.flags & ~test.skipFlags);
        material.doubleSided = test.outline;
        GeometryCounts draws(f);
        Image port;
        {
            struct Restore {
                Fixture& f;
                ~Restore() { f.renderer->device = f.device; }
            } restore{f};
            f.renderer->device = &draws;
            port = Render(f, target, frame, initial, nullptr);
        }
        std::printf("alpha=%.9f edge=%g flags=%u depth=%u ground=%u outline=%u ", test.diffuse,
                    test.edge, material.flags, draws.depth, draws.projected, draws.outline);
        Check(draws.surface == 1 && draws.depth == unsigned(test.depth) &&
                  draws.projected == unsigned(test.ground) &&
                  draws.outline == unsigned(test.outline),
              "PMX material pass selection");
        Compare(port, Render(f, target, frame, initial, native));
    }
    material = saved;
}

// D3DX normalization can move a unit vector by one ULP. Place the normalized
// direction, which selects the projection, on the requested side of the cutoff.
D3DVECTOR LightDirection(float z) {
    float input = z;
    for (int i = 0; i < 8; ++i) {
        const D3DXVECTOR3 light(0, -std::sqrt(1.f - input * input), input);
        D3DXVECTOR3 unit;
        D3DXVec3Normalize(&unit, &light);
        if (unit.z == z)
            return {light.x, light.y, light.z};
        input = std::nextafter(input, unit.z < z ? 1.f : -1.f);
    }
    throw std::runtime_error("could not place normalized light on projection boundary");
}

void ProjectionBoundaries(Fixture& f, const FrameTransforms& frame, const Targets& target,
                          IDirect3DStateBlock9& initial, OriginalPhysicsModule* native) {
    auto& app = *f.app;
    auto& light = app.SceneLight().Direction;
    const auto saved = light;
    const auto mode = app.SelfShadowMode();
    for (float limit : {.8f, .9f}) {
        for (float z : {std::nextafter(limit, 0.f), limit, std::nextafter(limit, 1.f)}) {
            for (float sign : {-1.f, 1.f}) {
                light = LightDirection(sign * z);
                for (int profile : {1, 2}) {
                    app.SelfShadowMode() = profile;
                    std::printf("mode=%d normalized_z=%.9f ", profile, sign * z);
                    const auto port = Render(f, target, frame, initial, nullptr);
                    Compare(port, Render(f, target, frame, initial, native));
                }
            }
        }
    }
    light = saved;
    app.SelfShadowMode() = mode;
}

void CheckMotion(Fixture& f, const Targets& target, OriginalPhysicsModule& native) {
    auto& app = *f.app;
    app.CurrentFrame() = 0;
    RefreshAfterFrameApply(&app);
    app.AviRecordStartFrame() = 0;
    app.AviRecordEndFrame() = 6;
    app.AviRecordFps() = 60;
    app.state.recordPlaybackStartPending = 1;
    app.state.recordSavedFrame = 3;
    BeginAviPlayback(app);
    std::vector<DWORD> previous;
    for (int i = 0; i < 14; ++i) {
        app.MessageSeen() = 1;
        if (i)
            PlaybackCatchup(&app, 0);
        Check(app.PlaybackCursorSeconds() == float(i) / 60, "unexpected half-frame cursor");
        PhysicsFrame(&app, 0);
        ApplyCameraProjection(app);
        const auto frame = SetupFrameWorldTransform(&app);
        Skin(f, frame, &native);
        Com<IDirect3DStateBlock9> initial;
        Hr(f.device->CreateStateBlock(D3DSBT_ALL, initial.Out()), "motion state");
        auto port = Render(f, target, frame, *initial.p, nullptr);
        std::printf("sample=%d mode=%d distance=%.8f ", i, int(app.SelfShadowMode()),
                    app.ShadowDistance());
        Compare(port, Render(f, target, frame, *initial.p, &native));
        if (i && i <= 12)
            Check(previous != port.color, "motion sample did not change");
        previous = std::move(port.color);
        Hr(initial.p->Apply(), "restore motion state");
    }
}

int Run(const std::filesystem::path& project, const std::filesystem::path& exe,
        const std::filesystem::path& output, bool motion) {
    omp_set_num_threads(1);
    std::unique_ptr<OriginalPhysicsModule> original;
    if (!exe.empty()) {
        original = std::make_unique<OriginalPhysicsModule>(exe);
        original->RenderWorkers(1);
    }
    Fixture f(false, D3DCREATE_HARDWARE_VERTEXPROCESSING);
    if (!f.ready)
        return 77;
    D3DCAPS9 caps{};
    Hr(f.device->GetDeviceCaps(&caps), "caps");
    if (caps.DeviceType != D3DDEVTYPE_HAL || D3DSHADER_VERSION_MAJOR(caps.PixelShaderVersion) < 3)
        return 77;
    f.renderer->maxAnisotropy = caps.MaxAnisotropy;
    f.renderer->anisotropicFiltering = 1;
    SamplingTextures textures(f);
    StandardEffect effect(*f.renderer, f.device, 3);
    Prepare(f, project);
    if (!project.empty())
        f.renderer->renderTargetWidth = f.renderer->renderTargetHeight = 2048;
    if (!output.empty())
        std::filesystem::create_directories(output);
    auto& app = *f.app;
    if (motion) {
        Check(original && !project.empty() && output.empty(), "use --motion PMM --original EXE");
        Targets target(f, D3DMULTISAMPLE_NONE, 0);
        InitRenderStates(&app);
        CheckMotion(f, target, *original);
        return 0;
    }
    const auto frame = Freeze(f, project.empty() ? 0 : 3);
    Targets target(f, D3DMULTISAMPLE_NONE, 0);
    InitRenderStates(&app);
    Hr(f.device->SetRenderState(D3DRS_MULTISAMPLEANTIALIAS, FALSE), "disable AA");
    Com<IDirect3DStateBlock9> initial;
    Hr(f.device->CreateStateBlock(D3DSBT_ALL, initial.Out()), "initial state");
    Image base;
    std::vector<DWORD> fixed;
    for (const auto& view : views) {
        std::printf("%s ", view.name);
        std::fflush(stdout);
        app.GroundShadowEnabled() = view.ground;
        app.ProjectedShadowBlendEnabled() = view.blend;
        app.SelfShadowMode() = view.mode;
        app.ShadowDistance() = (10000.f - view.range) / 100000.f;
        for (auto* model : app.state.modelSlots)
            if (model)
                model->edgeScale = view.edge;
        Skin(f, frame, original.get());
        auto port = Render(f, target, frame, *initial.p, nullptr);
        const auto reference = Render(f, target, frame, *initial.p, original.get());
        Compare(port, reference);
        if (!output.empty()) {
            auto path = output / (std::string(view.name) + ".png");
            Hr(D3DXSaveSurfaceToFileW(path.c_str(), kPngFormat, target.resolved.p, nullptr,
                                      nullptr),
               "save shadow view");
        }
        if (&view == views) {
            Check(!port.color.empty() &&
                      std::any_of(port.color.begin(), port.color.end(),
                                  [](DWORD pixel) { return pixel != background; }),
                  "empty color target");
            Check(!port.shadow.empty() &&
                      std::any_of(port.shadow.begin(), port.shadow.end(),
                                  [&](DWORD pixel) { return pixel != port.shadow.front(); }),
                  "empty shadow map");
            base = std::move(port);
        } else if (!view.mode && view.ground)
            fixed = std::move(port.color);
        else if (&view == &views[std::size(views) - 1])
            SameImage(base, port, "restoring original settings changed the scene");
    }
    if (project.empty()) {
        MaterialBoundaries(f, frame, target, *initial.p, original.get());
        ProjectionBoundaries(f, frame, target, *initial.p, original.get());
    }
    CheckComposition(f, target, *initial.p, base, fixed);
    return 0;
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    try {
        std::filesystem::path project, exe, output;
        bool motion = false;
        for (int i = 1; i < argc; i += 2) {
            Check(i + 1 < argc, "option requires path");
            if (!std::wcscmp(argv[i], L"--original"))
                exe = std::filesystem::canonical(argv[i + 1]);
            else if (!std::wcscmp(argv[i], L"--project") || !std::wcscmp(argv[i], L"--motion")) {
                motion = !std::wcscmp(argv[i], L"--motion");
                project = std::filesystem::canonical(argv[i + 1]);
            } else if (!std::wcscmp(argv[i], L"--output"))
                output = std::filesystem::absolute(argv[i + 1]);
            else
                throw std::runtime_error("expected --original, --project, --motion or --output");
        }
        return Run(project, exe, output, motion);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
}
