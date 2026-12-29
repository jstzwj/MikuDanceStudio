#include <omp.h>
#include "scene_sampling_fixture.hpp"
#include "../src/model/vertex_layout.hpp"

namespace {
constexpr D3DRENDERSTATETYPE states[] = {
    D3DRS_ZENABLE,          D3DRS_ZWRITEENABLE,     D3DRS_ZFUNC,
    D3DRS_CULLMODE,         D3DRS_ALPHATESTENABLE,  D3DRS_ALPHAFUNC,
    D3DRS_ALPHAREF,         D3DRS_ALPHABLENDENABLE, D3DRS_SRCBLEND,
    D3DRS_DESTBLEND,        D3DRS_BLENDOP,          D3DRS_SEPARATEALPHABLENDENABLE,
    D3DRS_SRCBLENDALPHA,    D3DRS_DESTBLENDALPHA,   D3DRS_BLENDOPALPHA,
    D3DRS_COLORWRITEENABLE, D3DRS_STENCILENABLE,    D3DRS_STENCILFUNC,
    D3DRS_STENCILREF,       D3DRS_STENCILPASS,      D3DRS_MULTISAMPLEANTIALIAS,
    D3DRS_MULTISAMPLEMASK};

struct Submission {
    int slot = -1;
    bool edge = false, shader = false;
    UINT first, count;
    float alpha = 0;
    std::array<DWORD, std::size(states)> values;

    DWORD State(D3DRENDERSTATETYPE state) const {
        const auto* it = std::find(std::begin(states), std::end(states), state);
        Check(it != std::end(states), "unrecorded state");
        return values[it - states];
    }

    void Compare(const Submission& other, size_t index) const {
        if (slot != other.slot || edge != other.edge || shader != other.shader ||
            first != other.first || count != other.count || alpha != other.alpha) {
            std::fprintf(stderr,
                         "draw %zu: slot=%d/%d edge=%d/%d shader=%d/%d first=%u/%u "
                         "count=%u/%u alpha=%g/%g\n",
                         index, slot, other.slot, edge, other.edge, shader, other.shader, first,
                         other.first, count, other.count, alpha, other.alpha);
            throw std::runtime_error("draw order or material differs");
        }
        for (size_t i = 0; i < values.size(); ++i)
            if (values[i] != other.values[i]) {
                std::fprintf(stderr, "draw %zu slot=%d first=%u D3DRS %d: %lu vs %lu\n", index,
                             slot, first, int(states[i]), values[i], other.values[i]);
                throw std::runtime_error("draw state differs");
            }
    }
};

// Identify the submitted geometry by its actual stream. Both implementations
// use the same frozen buffers, but their active-object bookkeeping is different.
struct BlendDevice : SnapshotDeviceFixture {
    MMDApp& app;
    std::vector<Submission> calls;
    explicit BlendDevice(Fixture& f) : SnapshotDeviceFixture(f.device), app(*f.app) {}
    HRESULT STDMETHODCALLTYPE DrawIndexedPrimitive(D3DPRIMITIVETYPE type, INT base, UINT minVertex,
                                                   UINT vertices, UINT first, UINT count) override {
        auto& draw = calls.emplace_back();
        draw.first = first;
        draw.count = count;
        Com<IDirect3DVertexBuffer9> vb;
        UINT offset, stride;
        Hr(real->GetStreamSource(0, vb.Out(), &offset, &stride), "model stream");
        for (int i = 0; i < kModelSlotCount; ++i) {
            auto* model = app.ModelSlot(i);
            if (model && (model->vertexBuffer == vb.p || model->vertexBuffer2 == vb.p)) {
                draw.slot = i;
                draw.edge = model->vertexBuffer2 == vb.p;
                break;
            }
        }
        Com<IDirect3DPixelShader9> shader;
        Hr(real->GetPixelShader(shader.Out()), "bound pixel shader");
        draw.shader = shader.p != nullptr;
        if (!draw.shader && !draw.edge) {
            D3DMATERIAL9 material{};
            Hr(real->GetMaterial(&material), "fixed material");
            draw.alpha = material.Diffuse.a;
        }
        for (size_t i = 0; i < draw.values.size(); ++i)
            Hr(real->GetRenderState(states[i], &draw.values[i]), "draw state");
        return real->DrawIndexedPrimitive(type, base, minVertex, vertices, first, count);
    }
};

struct Result {
    std::vector<Submission> calls;
    std::vector<DWORD> pixels;
};

Result DrawColor(Fixture& f, const Targets& target, const FrameTransforms& frame,
                 IDirect3DStateBlock9& initial, OriginalPhysicsModule* original,
                 DrawList* record = nullptr) {
    auto& app = *f.app;
    auto* device = f.device;
    Hr(initial.Apply(), "restore frame states");
    D3DVIEWPORT9 viewport{};
    Hr(device->GetViewport(&viewport), "capture viewport");
    Check(viewport.Width == width && viewport.Height == height, "unexpected viewport size");
    Hr(device->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, background,
                     1, 0),
       "clear");
    Hr(device->BeginScene(), "begin scene");
    BlendDevice trace(f);
    if (UseEffectModelRenderer(&app))
        RenderShadowMap(&app, frame);
    struct Restore {
        Fixture& f;
        ~Restore() { f.renderer->device = f.device; }
    } restore{f};
    f.renderer->device = record ? static_cast<IDirect3DDevice9*>(record) : &trace;
    if (original) {
        OriginalRenderApp reference(app);
        reference.Frame(*original, D3DXMATRIX(frame.world));
    } else if (UseEffectModelRenderer(&app)) {
        RenderModelsEffect(&app, frame.world);
    } else {
        RenderModelsFixed(&app, frame.world);
    }
    Hr(device->EndScene(), "end scene");
    return {std::move(trace.calls), target.Read()};
}

void Compare(const Result& a, const Result& b) {
    for (size_t i = 0; i < std::min(a.calls.size(), b.calls.size()); ++i)
        a.calls[i].Compare(b.calls[i], i);
    Check(a.calls.size() == b.calls.size(), "draw counts");
    const Difference diff(a.pixels, b.pixels);
    if (diff.pixels) {
        const auto pos = std::mismatch(a.pixels.begin(), a.pixels.end(), b.pixels.begin()).first -
                         a.pixels.begin();
        std::fprintf(stderr, "pixels=%u max=%u first=(%u,%u) %08lx vs %08lx\n", diff.pixels,
                     diff.maximum, UINT(pos % width), UINT(pos / width), a.pixels[pos],
                     b.pixels[pos]);
        throw std::runtime_error("different RGBA on single-sample target");
    }
}

void PrepareTriangles(Fixture& f) {
    auto& app = *f.app;
    auto file = f.directory / "overlap.pmd";
    WriteModel(file);
    auto& pmd = f.LoadModelFile(file, 1, 2);
    SeekModelFrame(pmd, 0, 0);
    ModelApplyMorphs(&pmd);
    SetPhysicsMode(&pmd, 0, app.ModelSlots(), 0);
    SetPhysicsMode(&pmd, 1, app.ModelSlots(), 0);
    pmd.shadowEnabled = 1;
    auto& back = pmd.materials[0];
    auto& front = app.ModelSlot(0)->materials[0];
    back.diffuse[3] = .75f;
    front.diffuse[3] = .25f;
    for (int i = 0; i < 3; ++i) {
        front.diffuse[i] = front.diffuseMirror[i] = front.ambient[i] = i == 0 ? .6f : 0;
        back.diffuse[i] = back.diffuseMirror[i] = back.ambient[i] = i == 2 ? .6f : 0;
    }
}

void PlaceBehind(mdl::ModelRecord& pmd) {
    // Match the PMX fixture's triangle in screen space, with a distinct Z.
    const float positions[][3] = {{0, 8, .25f}, {0, 12, .25f}, {4, 8, .25f}};
    void* data = nullptr;
    Hr(pmd.vertexBuffer->Lock(0, 0, &data, 0), "position back triangle");
    const auto stride = mdl::ModelVertexFormat(0).stride;
    for (UINT i = 0; i < 3; ++i)
        std::memcpy(static_cast<BYTE*>(data) + i * stride, positions[i], sizeof positions[i]);
    Hr(pmd.vertexBuffer->Unlock(), "unlock back triangle");
}

enum class Control {
    Original,
    NoBlend,
    Constant,
    NoDepthWrite,
    Count,
    CountNoDepthWrite,
    CountLess
};

void ApplyControl(IDirect3DDevice9* device, const ProbeShaders& shaders, Control mode) {
    if (mode == Control::NoBlend)
        Hr(device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE), "no blending");
    if (mode == Control::Constant)
        Hr(device->SetPixelShader(shaders.half.p), "constant color");
    if (mode == Control::NoDepthWrite || mode == Control::CountNoDepthWrite)
        Hr(device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE), "no Z writes");
    if (mode == Control::CountLess)
        Hr(device->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESS), "strict Z comparison");
    if (mode == Control::Count || mode == Control::CountNoDepthWrite ||
        mode == Control::CountLess) {
        // Add 8/255 to red per passing fragment. With eight samples the resolved
        // red byte counts sample writes until an individual sample saturates.
        Hr(device->SetPixelShader(shaders.count.p), "count shader");
        Hr(device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE), "count source");
        Hr(device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE), "count destination");
    }
}

void MeasureReplay(const Targets& target, const DrawList& list, const ProbeShaders& shaders,
                   Control mode, const char* name, const std::vector<DWORD>* reference) {
    auto* device = target.device;
    const bool count =
        mode == Control::Count || mode == Control::CountNoDepthWrite || mode == Control::CountLess;
    const DWORD clear = count ? 0 : background;
    unsigned peak = 0, maximum = 0, alpha = 0;
    std::vector<DWORD> first;
    int x = -1, y = -1;
    DWORD left = 0, right = 0;
    for (int i = 0; i < 16; ++i) {
        Hr(device->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, clear,
                         1, 0),
           "clear replay");
        Hr(device->BeginScene(), "replay");
        for (const auto& draw : list.calls) {
            Hr(draw.state->Apply(), "restore submission");
            ApplyControl(device, shaders, mode);
            draw.Submit(device);
        }
        Hr(device->EndScene(), "end replay");
        auto pixels = target.Read();
        if (!i) {
            if (reference)
                Check(pixels == *reference, "replay differs from recorded image");
            Check(
                std::any_of(pixels.begin(), pixels.end(), [clear](DWORD p) { return p != clear; }),
                name);
            first = std::move(pixels);
            continue;
        }
        Difference diff(first, pixels);
        peak = std::max(peak, diff.pixels);
        maximum = std::max(maximum, diff.maximum);
        for (size_t p = 0; p < pixels.size(); ++p) {
            if (first[p] == pixels[p])
                continue;
            if (x < 0) {
                x = int(p % width);
                y = int(p / width);
                left = first[p];
                right = pixels[p];
            }
            alpha += ((pixels[p] ^ first[p]) >> 24) != 0;
        }
    }
    std::printf("%s peak=%u max=%u alpha=%u first=(%d,%d) %08lx/%08lx\n", name, peak, maximum,
                alpha, x, y, left, right);
    std::fflush(stdout);
}

// Keep the occlusion queries separate from the color measurements. Some drivers
// schedule work differently while a query is active.
void MeasureCoverage(const Targets& target, const DrawList& list, bool writeDepth) {
    auto* device = target.device;
    if (FAILED(device->CreateQuery(D3DQUERYTYPE_OCCLUSION, nullptr))) {
        std::puts("occlusion queries unavailable");
        return;
    }
    struct Counter {
        Com<IDirect3DQuery9> query;
        DWORD low = MAXDWORD, high = 0;
    };
    std::deque<Counter> counts(list.calls.size());
    for (auto& c : counts)
        Hr(device->CreateQuery(D3DQUERYTYPE_OCCLUSION, c.query.Out()), "create occlusion query");
    for (int i = 0; i < 16; ++i) {
        Hr(device->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL,
                         background, 1, 0),
           "clear coverage");
        Hr(device->BeginScene(), "coverage");
        for (size_t j = 0; j < list.calls.size(); ++j) {
            const auto& draw = list.calls[j];
            auto* query = counts[j].query.p;
            Hr(draw.state->Apply(), "restore draw");
            if (!writeDepth)
                Hr(device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE), "disable depth writes");
            Hr(query->Issue(D3DISSUE_BEGIN), "begin occlusion query");
            draw.Submit(device);
            Hr(query->Issue(D3DISSUE_END), "end occlusion query");
        }
        Hr(device->EndScene(), "end coverage");
        target.Read();
        for (auto& c : counts) {
            DWORD samples = 0;
            Check(c.query->GetData(&samples, sizeof samples, D3DGETDATA_FLUSH) == S_OK,
                  "occlusion result after readback");
            c.low = std::min(c.low, samples);
            c.high = std::max(c.high, samples);
        }
    }
    unsigned changes = 0;
    for (size_t j = 0; j < counts.size(); ++j) {
        const auto& c = counts[j];
        if (c.low != c.high) {
            if (!changes)
                std::printf("first draw=%zu slot=%d material=%d samples=%lu..%lu ", j,
                            list.calls[j].slot, list.calls[j].material, c.low, c.high);
            ++changes;
        }
    }
    std::printf("coverage depth_write=%d varying_draws=%u\n", writeDepth, changes);
}

void ProbePrecision(Fixture& f, const FrameTransforms& frame, const std::filesystem::path& output) {
    auto& app = *f.app;
    auto* device = f.device;
    DWORD levels = 0;
    for (auto format : {D3DFMT_A8R8G8B8, D3DFMT_D24S8})
        Hr(f.d3d->CheckDeviceMultiSampleType(0, D3DDEVTYPE_HAL, format, TRUE,
                                             D3DMULTISAMPLE_8_SAMPLES, &levels),
           "8x MSAA");
    Check(levels != 0, "8x quality");
    ProbeShaders shaders(f);
    app.state.characterTransparentMode = 1;
    auto& a = *app.ModelSlot(0);
    auto& b = *app.ModelSlot(1);
    a.displayState = b.displayState = 1;
    Com<IDirect3DStateBlock9> initial;
    {
        Targets single(f, D3DMULTISAMPLE_NONE, 0);
        Hr(device->CreateStateBlock(D3DSBT_ALL, initial.Out()), "before capture");
    }
    for (const bool effect : {true, false}) {
        app.state.selfShadowEnabled = effect;
        for (auto* model : {&a, &b})
            UpdateModelVertexBuffers(&app, model, &frame.world._11);
        for (const bool reverse : {false, true}) {
            std::printf("effect=%d reverse=%d\n", effect, reverse);
            if (!output.empty()) {
                Targets sampled(f, D3DMULTISAMPLE_8_SAMPLES, levels - 1);
                for (bool half : {false, true}) {
                    app.state.characterTransparentMode = a.displayState = b.displayState = half;
                    DrawColor(f, sampled, frame, *initial.p, nullptr);
                    const std::string name = std::string(effect ? "effect" : "fixed") +
                                             (half ? "_half" : "") +
                                             (reverse ? "_reverse.png" : "_forward.png");
                    Hr(D3DXSaveSurfaceToFileW((output / name).c_str(), kPngFormat,
                                              sampled.resolved.p, nullptr, nullptr),
                       "save sampled image");
                }
            }
            DrawList list(app);
            {
                Targets single(f, D3DMULTISAMPLE_NONE, 0);
                const auto reference = DrawColor(f, single, frame, *initial.p, nullptr, &list);
                Check(!list.calls.empty(), "empty draw list");
                MeasureReplay(single, list, shaders, Control::Original, "single",
                              &reference.pixels);
            }
            Targets target(f, D3DMULTISAMPLE_8_SAMPLES, levels - 1);
            MeasureReplay(target, list, shaders, Control::Original, "normal", nullptr);
            MeasureReplay(target, list, shaders, Control::NoBlend, "no_blend", nullptr);
            MeasureReplay(target, list, shaders, Control::Constant, "constant", nullptr);
            MeasureReplay(target, list, shaders, Control::NoDepthWrite, "no_depth_write", nullptr);
            MeasureReplay(target, list, shaders, Control::Count, "count", nullptr);
            MeasureReplay(target, list, shaders, Control::CountNoDepthWrite, "count_no_write",
                          nullptr);
            MeasureReplay(target, list, shaders, Control::CountLess, "count_less", nullptr);
            MeasureCoverage(target, list, true);
            MeasureCoverage(target, list, false);
            std::swap(a.comboSelIndex, b.comboSelIndex);
        }
    }
}

void ValidateDraws(const Result& image, MMDApp& app, bool half) {
    int rank = -1;
    bool seen[2]{};
    for (const auto& draw : image.calls) {
        Check(draw.slot == 0 || draw.slot == 1, "unknown model stream");
        if (draw.edge) {
            Check(!half, "unexpected edge geometry in transparent mode");
            continue;
        }
        seen[draw.slot] = true;
        const auto& model = *app.ModelSlot(draw.slot);
        Check(rank <= model.comboSelIndex, "model submission order");
        rank = model.comboSelIndex;
        Check(draw.shader == (UseEffectModelRenderer(&app) && model.shadowEnabled),
              "material pipeline");
        if (!draw.shader && half)
            Check(draw.alpha == .5f, "fixed function half alpha");
        Check(draw.State(D3DRS_ZWRITEENABLE) && draw.State(D3DRS_ZFUNC) == D3DCMP_LESSEQUAL &&
                  draw.State(D3DRS_ALPHABLENDENABLE) &&
                  draw.State(D3DRS_SRCBLEND) == D3DBLEND_SRCALPHA &&
                  draw.State(D3DRS_DESTBLEND) ==
                      (model.additiveBlend ? D3DBLEND_ONE : D3DBLEND_INVSRCALPHA) &&
                  draw.State(D3DRS_SEPARATEALPHABLENDENABLE) &&
                  draw.State(D3DRS_BLENDOPALPHA) == D3DBLENDOP_MAX,
              "model depth and blending policy");
    }
    Check(seen[0] && seen[1], "expected material draws from both models");
    Check(std::any_of(image.pixels.begin(), image.pixels.end(),
                      [](DWORD p) { return p != background; }),
          "no visible geometry");
}

struct Pipeline {
    const char* name;
    bool selfShadow;
    bool firstEffect;
    bool secondEffect;
};

void CheckOrders(Fixture& f, const FrameTransforms& frame, OriginalPhysicsModule* original,
                 const std::filesystem::path& output, bool synthetic) {
    Targets target(f, D3DMULTISAMPLE_NONE, 0);
    Com<IDirect3DStateBlock9> initial;
    Hr(f.device->CreateStateBlock(D3DSBT_ALL, initial.Out()), "capture initial state");
    auto& app = *f.app;
    auto& a = *app.ModelSlot(0);
    auto& b = *app.ModelSlot(1);
    constexpr Pipeline pipelines[] = {{"effect", true, true, true},
                                      {"fixed", false, true, true},
                                      {"effect_fixed", true, true, false},
                                      {"fixed_effect", true, false, true}};
    for (auto pipeline : pipelines) {
        app.state.selfShadowEnabled = pipeline.selfShadow;
        a.shadowEnabled = pipeline.firstEffect;
        b.shadowEnabled = pipeline.secondEffect;
        if (!synthetic) {
            // Self-shadow mode determines the alpha baked into the PMX edge stream.
            for (auto* model : {&a, &b})
                UpdateModelVertexBuffers(&app, model, &frame.world._11);
        }
        for (bool half : {false, true}) {
            app.state.characterTransparentMode = a.displayState = b.displayState = half;
            for (bool additive : {false, true}) {
                b.additiveBlend = additive;
                const std::string name =
                    std::string(pipeline.name) + (half ? "_half" : "") + (additive ? "_add" : "");
                Result forward;
                for (const std::string order : {"forward", "reverse", "restored"}) {
                    if (order != "forward")
                        std::swap(a.comboSelIndex, b.comboSelIndex);
                    std::printf("%s %s ", name.c_str(), order.c_str());
                    std::fflush(stdout);
                    auto result = DrawColor(f, target, frame, *initial.p, nullptr);
                    const auto reference = DrawColor(f, target, frame, *initial.p, original);
                    std::printf("draws=%zu/%zu ", result.calls.size(), reference.calls.size());
                    Compare(result, reference);
                    ValidateDraws(result, app, half);
                    if (!output.empty()) {
                        const auto file = output / (name + "_" + order + ".png");
                        Hr(D3DXSaveSurfaceToFileW(file.c_str(), kPngFormat, target.resolved.p,
                                                  nullptr, nullptr),
                           "save matched image");
                    }
                    if (order == "forward") {
                        forward = std::move(result);
                    } else if (order == "reverse") {
                        const Difference diff(forward.pixels, result.pixels);
                        std::printf("changed=%u ", diff.pixels);
                        if (synthetic && !additive)
                            Check(diff.pixels > 0, "order did not affect overlapping triangles");
                    } else {
                        Compare(forward, result);
                    }
                    std::puts("OK");
                }
            }
        }
    }
}

int Run(const std::filesystem::path& project, const std::filesystem::path& exe, bool probe,
        const std::filesystem::path& output = {}) {
    omp_set_num_threads(1);
    std::unique_ptr<OriginalPhysicsModule> original;
    if (!exe.empty())
        original = std::make_unique<OriginalPhysicsModule>(exe);
    Fixture f(false, D3DCREATE_HARDWARE_VERTEXPROCESSING);
    if (!f.ready)
        return 77;
    D3DCAPS9 caps{};
    Hr(f.device->GetDeviceCaps(&caps), "caps");
    if (caps.DeviceType != D3DDEVTYPE_HAL || D3DSHADER_VERSION_MAJOR(caps.PixelShaderVersion) < 3)
        return 77;
    auto& app = *f.app;
    f.renderer->maxAnisotropy = caps.MaxAnisotropy;
    f.renderer->anisotropicFiltering = 1;
    SamplingTextures textures(f);
    StandardEffect effect(*f.renderer, f.device, 3);
    Prepare(f, project);
    if (project.empty())
        PrepareTriangles(f);
    else
        f.renderer->renderTargetWidth = f.renderer->renderTargetHeight = 2048;
    Check(app.ModelSlot(0) && app.ModelSlot(1), "two models");
    const auto frame = Freeze(f, project.empty() ? 0 : 3, !project.empty());
    if (project.empty())
        PlaceBehind(*app.ModelSlot(1));
    InitRenderStates(&app);
    Hr(f.device->SetLight(0, &app.SceneLight()), "scene light");
    Hr(f.device->SetRenderState(D3DRS_MULTISAMPLEANTIALIAS, FALSE), "AA off");
    if (!output.empty())
        std::filesystem::create_directories(output);
    if (probe)
        ProbePrecision(f, frame, output);
    else
        CheckOrders(f, frame, original.get(), output, project.empty());
    return 0;
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    try {
        bool probe = false;
        std::filesystem::path project, exe, output;
        for (int i = 1; i < argc; i += 2) {
            Check(i + 1 < argc, "option requires path");
            if (!std::wcscmp(argv[i], L"--original"))
                exe = argv[i + 1];
            else if (!std::wcscmp(argv[i], L"--project") || !std::wcscmp(argv[i], L"--probe")) {
                Check(project.empty(), "select one of --project and --probe");
                probe = !std::wcscmp(argv[i], L"--probe");
                project = std::filesystem::canonical(argv[i + 1]);
            } else if (!std::wcscmp(argv[i], L"--output"))
                output = std::filesystem::absolute(argv[i + 1]);
            else
                throw std::runtime_error("expected --original, --project, --probe or --output");
        }
        Check(!probe || exe.empty(), "--probe replays port draws only");
        return Run(project, exe, probe, output);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
}
