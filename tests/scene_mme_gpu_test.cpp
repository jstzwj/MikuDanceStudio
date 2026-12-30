#include "scene_effect_fixture.hpp"
#include "mme_native_oracle.hpp"
#include "mmhack_api.h"
#include "MMDExport.h"
#include "mme_recording_device.hpp"
#include <chrono>
#include <cmath>
#include <optional>

namespace {
void WriteEffect(const std::filesystem::path& path, bool secondPass) {
    std::ofstream file(path);
    file << R"FX(
float4x4 WVP : WORLDVIEWPROJECTION;
float4 Diffuse : DIFFUSE < string Object="Geometry"; >;
float4 VS(float4 p:POSITION) : POSITION { return mul(p,WVP); }
float4 PS():COLOR { return float4(0.2,0.7,0.3,0.6); }
technique Main < string MMDPass="object"; > {
 pass P { CullMode=None; AlphaBlendEnable=true; SrcBlend=SrcAlpha; DestBlend=InvSrcAlpha;
  VertexShader=compile vs_2_0 VS(); PixelShader=compile ps_2_0 PS(); }
)FX";
    if (secondPass)
        file << R"FX(
 pass Add { CullMode=None; AlphaBlendEnable=true; SrcBlend=One; DestBlend=One;
  ZWriteEnable=false; VertexShader=compile vs_2_0 VS(); PixelShader=compile ps_2_0 PS(); }
)FX";
    file << R"FX(
}


technique Shadowed < string MMDPass="object_ss"; > {
 pass P { CullMode=None; AlphaBlendEnable=true; SrcBlend=SrcAlpha; DestBlend=InvSrcAlpha;
  VertexShader=compile vs_2_0 VS(); PixelShader=compile ps_2_0 PS(); }
)FX";
    if (secondPass)
        file << R"FX(
 pass Add { CullMode=None; AlphaBlendEnable=true; SrcBlend=One; DestBlend=One;
  ZWriteEnable=false; VertexShader=compile vs_2_0 VS(); PixelShader=compile ps_2_0 PS(); }
)FX";
    file << "}\n";
    Check(file.good(), "write MME oracle effect");
}

void WriteParameterEffect(const std::filesystem::path& path) {
    std::ofstream file(path);
    file << R"FX(
float4x4 World : WORLD;
float4x4 View : VIEW;
float4x4 Projection : PROJECTION;
float4 Diffuse : DIFFUSE < string Object="Geometry"; >;
float4 LightColor : DIFFUSE < string Object="Light"; >;
float3 LightDirection : DIRECTION < string Object="Light"; >;
float Time : TIME;
float FrameTime : TIME < bool SyncInEditMode=true; >;
struct Vertex { float4 p:POSITION; float light:TEXCOORD0; };
Vertex VS(float4 p:POSITION, float3 n:NORMAL) {
 Vertex o; o.p=mul(mul(mul(p,World),View),Projection);
 o.light=0.2+0.8*saturate(dot(normalize(mul(n,(float3x3)World)),-LightDirection));
 return o;
}
float4 PS(Vertex v):COLOR {
 float3 color=Diffuse.rgb*LightColor.rgb*v.light;
 return float4(color+float3(Time,FrameTime,0),Diffuse.a);
}
technique Main < string MMDPass="object"; > {
 pass P { CullMode=None; AlphaBlendEnable=true; SrcBlend=SrcAlpha; DestBlend=InvSrcAlpha;
  VertexShader=compile vs_2_0 VS(); PixelShader=compile ps_2_0 PS(); }
}
technique Shadowed < string MMDPass="object_ss"; > {
 pass P { CullMode=None; AlphaBlendEnable=true; SrcBlend=SrcAlpha; DestBlend=InvSrcAlpha;
  VertexShader=compile vs_2_0 VS(); PixelShader=compile ps_2_0 PS(); }
}
)FX";
    Check(file.good(), "write parameter effect");
}

enum class SubsetAssignment {
    Inherit,
    Effect,
    Standard
};

void Mapping(Fixture& f, NativeMmeOracle* native, const std::string& modelEffect,
             const std::string& accessoryEffect,
             SubsetAssignment subset = SubsetAssignment::Inherit, bool secondAccessory = false) {
    const auto path = f.directory / "sample.emm";
    std::ofstream file(path);
    file << "[Info]\nVersion=3\n[Object]\nPmd0=" << ExpGetPmdFilename(0)
         << "\nAcs0=" << ExpGetAcsFilename(0) << "\nAcs1=" << ExpGetAcsFilename(1)
         << "\n[Effect]\nDefault=none\nPmd0="
         << (subset == SubsetAssignment::Effect ? "none" : modelEffect)
         << "\nAcs0=" << accessoryEffect
         << "\nAcs1=" << (secondAccessory ? accessoryEffect : "none") << '\n';
    if (subset == SubsetAssignment::Effect)
        file << "Pmd0[0]=" << modelEffect << '\n';
    if (subset == SubsetAssignment::Standard)
        file << "Pmd0[0]=none\n";
    file.close();
    Check(file.good(), "write oracle EMM");
    if (native)
        native->LoadMapping(path, f.window);
    else
        Check(::mme::MmeEmmLoad(path.string().c_str()), "port EMM load");
}

// A child owns both a fixed texture and a texture relative to its parent's
// offscreen surface. Their dimensions distinguish a resize from a new instance.
void VerifyChildTargets(Fixture& f, NativeMmeOracle* native, MmeRecordingDevice& recording) {
    const auto child = f.directory / "nested.fx";
    const auto parent = f.directory / "carrier.fx";
    std::ofstream(child) << R"FX(
texture Half : RENDERCOLORTARGET < float2 ViewportRatio={0.5,0.25}; int Miplevels=0; string Format="A8R8G8B8"; >;
texture Fixed : RENDERCOLORTARGET < int Width=40; int Height=24; int Miplevels=0; string Format="A8R8G8B8"; >;
)FX";
    std::ofstream(parent) << R"FX(
texture Scene : OFFSCREENRENDERTARGET < float2 ViewportRatio={0.5,0.25};
 int Miplevels=0; string Format="A8R8G8B8"; string DefaultEffect="self=nested.fx;*=none;";
 float4 ClearColor={0,0,0,1}; float ClearDepth=1; >;
)FX";
    // Exercise only the allocation path, even with a device that cannot rasterize.
    for (const auto& path : {child, parent}) {
        std::ofstream file(path, std::ios::app);
        file << R"FX(
technique Main < string MMDPass="object"; string Subset=""; > { pass P {} }
)FX";
        Check(file.good(), "write nested target effect");
    }
    const auto mapping = f.directory / "nested.emm";
    std::ofstream(mapping) << "[Info]\nVersion=3\n[Object]\nPmd0=" << ExpGetPmdFilename(0)
                           << "\n[Effect]\nDefault=none\nPmd0=" << parent.string() << '\n';

    Com<IDirect3DSurface9> color, depth;
    Hr(f.device->CreateRenderTarget(kSize, kSize, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE,
                                    0, FALSE, color.Out(), nullptr), "plan color target");
    Hr(f.device->CreateDepthStencilSurface(kSize, kSize, D3DFMT_D24S8, D3DMULTISAMPLE_NONE,
                                           0, FALSE, depth.Out(), nullptr), "plan depth target");
    Hr(f.device->SetRenderTarget(0, color.p), "bind plan color target");
    Hr(f.device->SetDepthStencilSurface(depth.p), "bind plan depth target");
    Hr(f.device->SetRenderState(D3DRS_MULTISAMPLEANTIALIAS, FALSE), "disable multisampling");
    const auto load = [&] {
        if (native)
            native->LoadMapping(mapping, f.window);
        else
            Check(::mme::MmeEmmLoad(mapping.string().c_str()), "load nested targets");
    };
    using Clock = std::chrono::steady_clock;
    const auto micros = [](Clock::duration duration) {
        return std::chrono::duration_cast<std::chrono::microseconds>(duration).count();
    };
    auto& targets = recording.allocations;
    auto plan = [&](UINT size) {
        targets.clear();
        D3DVIEWPORT9 viewport{0, 0, size, size, 0, 1};
        Hr(f.device->SetViewport(&viewport), "plan viewport");
        const auto start = Clock::now();
        Hr(mikudancestudio::mme::BeginScene(f.app.get(), f.device), "plan begin");
        const auto elapsed = Clock::now() - start;
        Hr(mikudancestudio::mme::EndScene(f.app.get(), f.device), "plan end");
        return micros(elapsed);
    };
    plan(kSize);
    recording.trackedTargets.p = new MmeRecordingDevice::TargetReferences;
    auto frame = [&](const char* name, UINT size, bool changed, ULONG live) {
        const auto elapsed = plan(size);
        std::printf("%s: BeginScene=%lld us", name, elapsed);
        for (const auto& target : targets)
            std::printf(" %ux%u", target.width, target.height);
        if (targets.size() == 3)
            std::printf(" parent_to_child=%lld us", micros(targets[1].created - targets[0].created));
        std::printf(" live=%lu\n", recording.trackedTargets.p->live());
        Check(recording.trackedTargets.p->live() == live, "nested effect source lifetime");
        if (!changed) {
            Check(targets.empty(), "unchanged viewport reuses the offscreen assignment");
            return;
        }
        Check(targets.size() == 3 &&
              targets[0].width == size / 2 && targets[0].height == size / 4 &&
              targets[1].width == size / 4 && targets[1].height == size / 16 &&
              targets[2].width == 40 && targets[2].height == 24,
              "child targets use the parent surface dimensions");
    };
    for (int cycle = 0; cycle != 8; ++cycle) {
        load();
        // On a remap the new turn clones the old child effect. Its two source
        // textures survive until resizing retires the last clone.
        const ULONG beforeResize = cycle == 0 ? 3 : 5;
        frame("first", kSize, true, beforeResize);
        frame("reuse", kSize, false, beforeResize);
        frame("resize", kSize / 2, true, 3);
        frame("small_reuse", kSize / 2, false, 3);
        frame("restore", kSize, true, 3);
    }
    std::ofstream(mapping) << "[Info]\nVersion=3\n[Object]\nPmd0=" << ExpGetPmdFilename(0)
                           << "\n[Effect]\nDefault=none\nPmd0=none\n";
    load();
    plan(kSize);
    Check(!recording.trackedTargets.p->live(), "all nested targets retire on detach");
}

// Read the previous targets before this frame overwrites them, like sdPBR's SSDO pass.
// The recording device zeroes new targets on both sides of the comparison.
template<class Sample>
void VerifyFrameHistory(Fixture& f, NativeMmeOracle* native, mdl::ModelRecord& model,
                        MmeRecordingDevice& recording, const std::filesystem::path& parameters,
                        Sample sample) {
    const auto effect = f.directory / "history.fx";
    std::ofstream(effect) << R"FX(
float Script : STANDARDSGLOBAL <string ScriptClass="scene"; string ScriptOrder="postprocess";
 string ScriptOutput="color";> = 0.8;
float Seconds : TIME;
float Delta : ELAPSEDTIME;
float Cursor : TIME <bool SyncInEditMode=true;>;
float CursorDelta : ELAPSEDTIME2;
texture RelativeHistory : RENDERCOLORTARGET <float2 ViewportRatio={1,1}; string Format="A8R8G8B8";>;
texture FixedHistory : RENDERCOLORTARGET <int Width=64; int Height=64; string Format="A8R8G8B8";>;
texture Saved : RENDERCOLORTARGET <float2 ViewportRatio={1,1}; string Format="A8R8G8B8";>;
texture Screen : RENDERCOLORTARGET <float2 ViewportRatio={1,1}; string Format="A8R8G8B8";>;
texture Depth : RENDERDEPTHSTENCILTARGET <string Format="D24S8";>;
sampler R = sampler_state {Texture=<RelativeHistory>; MinFilter=POINT; MagFilter=POINT;};
sampler F = sampler_state {Texture=<FixedHistory>; MinFilter=POINT; MagFilter=POINT;};
sampler S = sampler_state {Texture=<Saved>; MinFilter=POINT; MagFilter=POINT;};
float4 VS(float4 p:POSITION):POSITION { return p; }
float4 ReadHistory():COLOR {
 float2 counts=float2(tex2D(R,float2(.5,.5)).r,tex2D(F,float2(.5,.5)).g);
 return float4(counts+1.0/255, float2(Seconds,1+Delta)*(128.0/255));
}
float4 Stamp():COLOR { return tex2D(S,float2(.5,.5)); }
float4 Display(float2 pixel:VPOS):COLOR {
 return pixel.x<16 ? float4(float2(Cursor,1+CursorDelta)*(128.0/255),0,1) : tex2D(S,float2(.5,.5));
}
technique Post < string Script=
 "RenderColorTarget0=Saved;Pass=Read;"
 "RenderColorTarget0=RelativeHistory;Pass=Store;RenderColorTarget0=FixedHistory;Pass=Store;"
 "RenderColorTarget0=Screen;RenderDepthStencilTarget=Depth;Clear=Color;Clear=Depth;"
 "ScriptExternal=Color;RenderColorTarget0=;RenderDepthStencilTarget=;Pass=Show;"; > {
 pass Read <string Script="Draw=Buffer;";> {
  ZEnable=false; AlphaBlendEnable=false; AlphaTestEnable=false; CullMode=None;
  VertexShader=compile vs_3_0 VS(); PixelShader=compile ps_3_0 ReadHistory();
 }
 pass Store <string Script="Draw=Buffer;";> {
  ZEnable=false; AlphaBlendEnable=false; AlphaTestEnable=false; CullMode=None;
  VertexShader=compile vs_3_0 VS(); PixelShader=compile ps_3_0 Stamp();
 }
 pass Show <string Script="Draw=Buffer;";> {
  ZEnable=false; AlphaBlendEnable=false; AlphaTestEnable=false; CullMode=None;
  VertexShader=compile vs_3_0 VS(); PixelShader=compile ps_3_0 Display();
 }
}
)FX";
    auto& app = *f.app;
    const auto wasPlaying = app.PlaybackActive();
    const auto savedCursor = app.PlaybackCursorSeconds();
    app.PlaybackActive() = 1;
    app.PlaybackCursorSeconds() = 0;
    sample("history_baseline");
    recording.trackedTargets.p = new MmeRecordingDevice::TargetReferences;
    const auto& targets = *recording.trackedTargets.p;
    Mapping(f, native, parameters.string(), effect.string());
    auto frame = [&](const std::string& name, UINT size, float cursor, float delta, int relative, int fixed) {
        app.PlaybackCursorSeconds() = cursor;
        auto image = sample(name, size);
        const DWORD history = image.color.at(size * (size / 2) + size / 2);
        const DWORD timeline = image.color.at(size * (size / 2) + 4);
        Check(targets.live() == 4, "only the current history textures remain live");
        std::printf("%s: history=%08lX timeline=%08lX\n", name.c_str(), history, timeline);
        const int timeByte = std::lround(cursor * 128);
        const int deltaByte = std::lround((1 + delta) * 128);
        Check(history == D3DCOLOR_ARGB(deltaByte, relative, fixed, timeByte),
              "viewport and fixed history counters, TIME and ELAPSEDTIME");
        Check(timeline == D3DCOLOR_ARGB(255, timeByte, deltaByte, 0),
              "synchronized frame time and signed timeline delta");
        return std::move(image.shadow);
    };
    // Each PNG takes a priming frame followed by the frame saved to disk.
    frame("history_prime", kSize, .25f, .25f, 1, 1);
    frame("history_export", kSize, .25f, 0, 2, 2);
    // The editor restores its viewport between captures. If the next export
    // arrives before another BeginScene, neither history texture is replaced.
    const D3DVIEWPORT9 editor{0, 0, kSize / 2, kSize / 2, 0, 1};
    Check(SUCCEEDED(f.device->SetViewport(&editor)), "restore editor viewport without drawing");
    frame("history_prime_again", kSize, .25f, 0, 3, 3);
    frame("history_export_again", kSize, .25f, 0, 4, 4);
    frame("history_forward", kSize, .5f, .25f, 5, 5);
    frame("history_seek", kSize, .125f, -.375f, 6, 6);
    frame("history_resize", kSize / 2, .25f, .125f, 1, 7);
    frame("history_restore", kSize, .5f, .25f, 1, 8);
    frame("history_after_resize", kSize, .5f, 0, 2, 9);
    Check(PostDeviceReset(&app), "Reset with previous frame targets");
    frame("history_reset", kSize, .25f, -.25f, 1, 1);
    frame("history_reuse", kSize, 0, -.25f, 2, 2);
    // Stay in playback across rate changes to exercise signed seeks without
    // introducing the wall-clock delta of the first frame after editing.
    const auto savedStep = app.FrameStepPlayback();
    const auto savedLight = app.SceneLight();
    auto& opacity = model.materials[0].diffuse[3];
    const float savedOpacity = opacity;
    app.FrameStepPlayback() = 1;
    int historyCount = 2;
    float previous = 0;
    for (int fps : {24, 30, 60}) {
        std::vector<DWORD> firstShadow;
        for (int n = 0; n * 30 < 7 * fps; ++n) {
            const float seconds = static_cast<float>(n) / fps;
            app.SceneLight().Direction.x = savedLight.Direction.x + seconds;
            opacity = savedOpacity * (1 - 2 * seconds);
            const auto name = "history_avi_" + std::to_string(fps) + "_" + std::to_string(n);
            ++historyCount;
            auto shadow = frame(name, kSize, seconds, seconds - previous, historyCount, historyCount);
            if (n == 0)
                firstShadow = std::move(shadow);
            else
                Check(shadow != firstShadow, "animated light must update the shadow target");
            previous = seconds;
        }
    }
    opacity = savedOpacity;
    app.SceneLight() = savedLight;
    // Interrupt a resize while recording. Keep the pending presentation size,
    // and verify that the retry starts both kinds of history from a clean slate.
    RecoveryDevice recovery(f);
    auto& presentation = f.renderer->presentParameters;
    const auto initial = presentation;
    for (int cycle = 0; cycle < 3; ++cycle) {
        const auto prefix = "history_recovery_" + std::to_string(cycle);
        frame(prefix + "_small", kSize / 2, 0, -previous, 1, historyCount + 1);
        frame(prefix + "_large", kSize, .25f, .25f, 1, historyCount + 2);
        SeedResetResources(f);
        Check(targets.live() == 6, "two additional capture textures before Reset");
        const UINT width = initial.BackBufferWidth + (cycle == 1 ? 128 : 0);
        presentation.BackBufferWidth = width;
        recovery.failNextReset = true;
        f.renderer->device = &recovery;
        const bool reset = PostDeviceReset(&app);
        f.renderer->device = f.device;
        Check(!reset && app.ResetState() == DeviceResetState::Pending && !targets.live() &&
                  presentation.BackBufferWidth == width,
              "failed Reset releases capture and history textures but preserves requested width");
        recording.allocations.clear();
        Check(PostDeviceReset(&app) && app.ResetState() == DeviceResetState::Ready,
              "retry Reset during frame-step playback");
        Check(recording.allocations.empty(),
              "square history must not be recreated at the temporary non-square backbuffer size");
        Com<IDirect3DSurface9> backbuffer;
        Hr(f.device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, backbuffer.Out()),
           "recovered backbuffer");
        D3DSURFACE_DESC desc{};
        Hr(backbuffer->GetDesc(&desc), "recovered backbuffer size");
        Check(desc.Width == width && desc.Height == initial.BackBufferHeight,
              "recovered presentation dimensions");
        frame(prefix + "_reset", kSize, .25f, 0, 1, 1);
        frame(prefix + "_reuse", kSize, .5f, .25f, 2, 2);
        previous = .5f;
        historyCount = 2;
    }
    Mapping(f, native, "none", "none");
    Check(targets.live() == 4, "the last scene owns its history until the next frame");
    sample("history_detached");
    Check(!targets.live(), "the new render plan releases detached history");
    for (int i = 0; i < 3; ++i) {
        Mapping(f, native, parameters.string(), effect.string());
        Check(!targets.live(), "import alone does not allocate history targets");
        Mapping(f, native, "none", "none");
    }
    sample("history_unused");
    Check(!targets.live(), "unrendered assignments leave no cached targets");
    Mapping(f, native, parameters.string(), effect.string());
    frame("history_reattached", kSize, .5f, 0, 1, 1);
    Mapping(f, native, "none", "none");
    Mapping(f, native, parameters.string(), effect.string());
    Check(targets.live() == 4, "several imports before one draw retain only the previous scene");
    frame("history_rebound", kSize, .5f, 0, 1, 1);
    Mapping(f, native, parameters.string(), effect.string());
    frame("history_same_file", kSize, .5f, 0, 1, 1);
    Mapping(f, native, "none", "none");
    Check(PostDeviceReset(&app) && targets.live() == 4, "Reset restores the last rendered scene");
    sample("history_after_detach_reset");
    Check(!targets.live(), "the next plan retires restored history");
    app.FrameStepPlayback() = savedStep;
    app.PlaybackActive() = wasPlaying;
    app.PlaybackCursorSeconds() = savedCursor;
}

std::vector<DWORD> Offscreen(MmeRecordingDevice& device, UINT size,
                             const std::filesystem::path& path) {
    if (!device.offscreen || device.offscreenSize != size)
        std::fprintf(stderr, "offscreen expected=%u actual=%u texture=%p\n", size,
                     device.offscreenSize, device.offscreen);
    Check(device.offscreen && device.offscreenSize == size, "offscreen dimensions");
    Com<IDirect3DSurface9> surface, copy;
    Hr(device.offscreen->GetSurfaceLevel(0, surface.Out()), "offscreen surface");
    Hr(device.CreateOffscreenPlainSurface(size, size, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM,
                                          copy.Out(), nullptr),
       "oracle offscreen readback");
    Hr(device.GetRenderTargetData(surface.p, copy.p), "oracle offscreen pixels");
    Hr(D3DXSaveSurfaceToFileW(path.c_str(), kPngFormat, copy.p, nullptr, nullptr),
       "oracle offscreen PNG");
    D3DLOCKED_RECT lock{};
    Hr(copy->LockRect(&lock, nullptr, D3DLOCK_READONLY), "oracle offscreen lock");
    std::vector<DWORD> pixels(size * size);
    for (UINT y = 0; y < size; ++y)
        std::memcpy(pixels.data() + y * size, static_cast<const char*>(lock.pBits) + y * lock.Pitch,
                    size * 4);
    Hr(copy->UnlockRect(), "oracle offscreen unlock");
    Check(std::set<DWORD>(pixels.begin(), pixels.end()).size() > 1, "offscreen scene geometry");
    return pixels;
}

// Native EMM writers omit the path of scene-class carriers. Exercise both
// that roundtrip and the distinction between an absent path and explicit none.
template<class Sample>
void MappingDefaults(Fixture& f, NativeMmeOracle* native, const std::filesystem::path& output,
                     const std::filesystem::path& simple, const std::filesystem::path& multi,
                     Sample sample) {
    auto carrier = std::filesystem::path(ExpGetAcsFilename(0));
    auto ordinary = std::filesystem::path(ExpGetAcsFilename(1));
    carrier.replace_extension(".fx");
    ordinary.replace_extension(".fx");
    std::filesystem::copy_file(simple, ordinary);
    std::ofstream(carrier) << R"FX(
float Script : STANDARDSGLOBAL < string ScriptClass="scene";
 string ScriptOrder="postprocess"; string ScriptOutput="color"; > = 0.8;
texture Screen : RENDERCOLORTARGET < string Format="A8R8G8B8"; >;
texture Depth : RENDERDEPTHSTENCILTARGET < string Format="D24S8"; >;
texture SceneColor : OFFSCREENRENDERTARGET < string Format="A8R8G8B8";
 float4 ClearColor={0,0,0,0}; float ClearDepth=1;
 string DefaultEffect="self=hide;*=offscreen_child.fx;"; >;
texture MaskColor : OFFSCREENRENDERTARGET < string Format="A8R8G8B8";
 float4 ClearColor={0,0,0,0}; float ClearDepth=1;
 string DefaultEffect="self=hide;*=offscreen_child.fx;"; >;
sampler S = sampler_state { Texture=<Screen>; MinFilter=POINT; MagFilter=POINT; };
sampler C = sampler_state { Texture=<SceneColor>; MinFilter=POINT; MagFilter=POINT; };
sampler M = sampler_state { Texture=<MaskColor>; MinFilter=POINT; MagFilter=POINT; };
float2 Size : VIEWPORTPIXELSIZE;
struct V { float4 p:POSITION; float2 uv:TEXCOORD0; };
V VS(float4 p:POSITION, float2 uv:TEXCOORD0) {
 V o; o.p=p; o.uv=uv+0.5/Size; return o;
}
float4 PS(float2 uv:TEXCOORD0):COLOR {
 return float4(tex2D(S,uv).rgb*0.5+tex2D(C,uv).rgb*0.3+tex2D(M,uv).rgb*0.2,1);
}
technique Post < string Script="RenderColorTarget0=Screen;RenderDepthStencilTarget=Depth;"
 "Clear=Color;Clear=Depth;ScriptExternal=Color;RenderColorTarget0=;"
 "RenderDepthStencilTarget=;Pass=P;"; > {
 pass P < string Script="Draw=Buffer;"; > {
  ZEnable=false; AlphaBlendEnable=false; CullMode=None;
  VertexShader=compile vs_3_0 VS(); PixelShader=compile ps_3_0 PS();
 }
}
)FX";
    auto load = [&](const std::filesystem::path& path) {
        if (native) native->LoadMapping(path, f.window);
        else Check(::mme::MmeEmmLoad(path.string().c_str()), "default EMM load");
    };
    auto write = [&](const std::string& main, const std::string& owners = "") {
        const auto path = f.directory / "defaults.emm";
        std::ofstream file(path);
        file << "[Info]\nVersion=3\n[Object]\nPmd0=" << ExpGetPmdFilename(0)
             << "\nAcs0=" << ExpGetAcsFilename(0) << "\nAcs1=" << ExpGetAcsFilename(1)
             << "\n[Effect]\n" << main << owners;
        file.close();
        Check(file.good(), "write default EMM");
        load(path);
    };
    const auto ownerRows =
        "[Effect@SceneColor]\nOwner=Acs0\nAcs0.show=false\nPmd0=" + multi.string() +
        "\nPmd0[0]=" + simple.string() +
        "\n[Effect@MaskColor]\nOwner=Acs0\nAcs0.show=false\nPmd0=" + multi.string() + "\n";
    const std::string rows = "Default=none\nPmd0=none\nAcs1=none\nAcs0.show=true\n";
    write(rows + "Acs0=" + carrier.string() + "\n", ownerRows);
    const auto assigned = sample("defaults_scene_explicit");
    const auto saved = output / "defaults_saved.emm";
    if (native) native->SaveMapping(saved);
    else Check(::mme::MmeEmmSave(saved.string().c_str()), "save default EMM");
    ::mme::EmmFile parsed;
    Check(parsed.Load(saved.string().c_str()), "parse default EMM roundtrip");
    bool omitted = false;
    for (const auto& section : parsed.effectSections()) {
        if (!section.isDefault()) continue;
        for (const auto& entry : section.entries) {
            for (const auto& object : parsed.objectRecords())
                if (!object.isModel && object.objectPath == ExpGetAcsFilename(0) &&
                    entry.key == "Acs" + std::to_string(object.slot))
                    omitted = entry.effectPath.empty();
        }
    }
    Check(omitted, "native-style scene carrier path omission");
    Mapping(f, native, "none", multi.string());
    sample("defaults_replaced");
    load(saved);
    SameImage(assigned, sample("defaults_saved_reload"), "scene carrier EMM roundtrip");
    write(rows, ownerRows);
    SameImage(assigned, sample("defaults_omitted"), "omitted scene carrier with Owner rows");
    write(rows, ownerRows);
    SameImage(assigned, sample("defaults_repeat"), "replacement EMM retains identical owner graph");
    write(rows);
    const auto reset = sample("defaults_owner_reset");
    Check(reset.color != assigned.color, "omitted Owner rows must reset offscreen overrides");
    Mapping(f, native, "none", "none");
    const auto none = sample("defaults_none");
    Check(none.color != reset.color, "explicit none disables same-name scene effect");
    write("Default=none\nPmd0=none\nAcs0=none\nAcs1=" + ordinary.string() + "\n");
    const auto object = sample("defaults_object_explicit");
    write("Default=none\nPmd0=none\nAcs0=none\n");
    SameImage(object, sample("defaults_object_omitted"), "ordinary same-name default");
    Mapping(f, native, simple.string(), "none");
    const auto fallback = sample("defaults_global_explicit");
    write("Default=" + simple.string() + "\nAcs0=none\nAcs1=none\n");
    SameImage(fallback, sample("defaults_global_omitted"), "new EMM default for absent model row");
    write("Default=none\nAcs0=none\nAcs1=none\n");
    SameImage(none, sample("defaults_global_cleared"), "removed EMM default does not retain old effect");
    std::filesystem::remove(carrier);
    std::filesystem::remove(ordinary);
}

int Run(const std::filesystem::path& modelFile, const std::filesystem::path& dll,
        const std::filesystem::path& output, const std::filesystem::path& modelEffect,
        const std::filesystem::path& sceneEffect, bool targetsOnly) {
    Fixture f;
    if (!f.ready)
        return 77;
    D3DCAPS9 caps{};
    Hr(f.device->GetDeviceCaps(&caps), "oracle caps");
    if (!targetsOnly && (caps.DeviceType == D3DDEVTYPE_NULLREF || (caps.PixelShaderVersion >> 8 & 255) < 3))
        return 77;
    auto path = modelFile;
    if (path.empty()) {
        path = f.directory / "model.pmd";
        WriteModel(path);
    }
    auto& model = f.LoadModelFile(path, 0, 1);
    MmeRecordingDevice recording(f.device);
    recording.capturePasses = !modelEffect.empty() || !sceneEffect.empty();
    f.device = &recording;
    f.renderer->device = &recording;
    struct DeviceLifetime {
        Fixture& fixture;
        ~DeviceLifetime() {
            auto* device = static_cast<MmeRecordingDevice*>(fixture.device);
            fixture.device = device->real;
            fixture.renderer->device = fixture.device;
        }
    } deviceLifetime{f};
    SharedToons toons(f);
    auto& app = *f.app;
    app.ResetSceneLight();
    app.CameraMode() = 1;
    app.PlaybackActive() = 1;
    app.CameraFov() = 30;
    app.ShadowDistance() = .01125f;
    app.SelfShadowMode() = 2;
    app.CameraDistance() = 0;
    app.state.selfShadowEnabled = 1;
    app.SetSelectedModelSlot(0);
    f.renderer->maxAnisotropy = caps.MaxAnisotropy;
    SeekModelFrame(model, 0, 0);
    ModelApplyMorphs(&model);
    SetPhysicsMode(&model, 0, app.ModelSlots(), 0);
    SetPhysicsMode(&model, 1, app.ModelSlots(), 0);
    model.shadowEnabled = 1;
    D3DXMATRIX world, view, projection;
    D3DXMatrixIdentity(&world);
    std::memcpy(&app.ViewRotationTransform(), &world, sizeof world);
    const bool pmx = model.physicsMode == 2;
    const D3DXVECTOR3 center(pmx ? 0.0f : 1.0f, pmx ? 10.0f : .5f, 0);
    const D3DXVECTOR3 eye(center.x, center.y, pmx ? -45.0f : -5.0f), up(0, 1, 0);
    app.ViewOffsetX() = eye.x;
    app.ViewOffsetY() = center.y;
    std::memcpy(app.CameraPosition(), &center, sizeof center);
    app.CameraDistance() = eye.z;
    D3DXMatrixLookAtLH(&view, &eye, &center, &up);
    D3DXMatrixPerspectiveFovLH(&projection, 3.14159265358979323846f / 6, 1, .1f, 1000);
    UpdateModelVertexBuffers(&app, &model, &world._11);
    std::optional<CompositeScene> composite;
    if (!targetsOnly)
        composite.emplace(f);
    StandardEffect effect(*f.renderer, f.device, 3);
    if (!output.empty())
        std::filesystem::create_directories(output);
    std::unique_ptr<NativeMmeOracle> native;
    if (!dll.empty())
        native = std::make_unique<NativeMmeOracle>(dll);
    SetMmeOracle(native.get());
    struct ResetOracle {
        ~ResetOracle() { SetMmeOracle(nullptr); }
    } resetOracle;
    auto sample = [&](const std::string& name, UINT size = kSize) {
        recording.draws.clear();
        auto image = Draw(f, effect, view, projection, world, output, name, nullptr, size);
        recording.SaveDraws(output / (name + ".draws"));
        std::ofstream light(output / (name + ".light"), std::ios::binary);
        light.write(reinterpret_cast<const char*>(&image.light), sizeof(image.light));
        Check(light.good(), "write light matrix");
        return image;
    };
    const auto plain = targetsOnly ? Image{} : sample("unhosted");
    EnableWindow(GetDlgItem(f.window, panel::kCurrentFrameEdit), FALSE);
    MmeHostInitializeRuntime(GetModuleHandleW(nullptr));
    mikudancestudio::mme::OnDeviceCreated(&app, f.window);
    struct HostLifetime {
        MMDApp& app;
        ~HostLifetime() {
            mikudancestudio::mme::OnDeviceDestroyed(&app);
            MmeHostShutdownRuntime();
        }
    } host{app};
    if (targetsOnly) {
        VerifyChildTargets(f, native.get(), recording);
        return dialogs ? 1 : 0;
    }
    auto baseline = sample("unassigned");
    SameImage(plain, baseline, "unassigned effect engine changed standard scene");
    if (!modelEffect.empty() || !sceneEffect.empty()) {
        Mapping(f, native.get(), modelEffect.empty() ? "none" : modelEffect.string(),
                sceneEffect.empty() ? "none" : sceneEffect.string());
        const auto assigned = sample("external");
        const auto repeat = sample("external_repeat");
        SameImage(assigned, repeat, "external effect repeated frame");
        Check(assigned.color != baseline.color, "external effect must change pixels");
        // Real packages can depend on target history and restored device state.
        // Compare each lifecycle stage with the native engine in the runner.
        VerifyReset(f, effect, view, projection, world, output, "external_reset", false);
        recording.SaveDraws(output / "external_reset.draws");
        Check(recording.readbacks > 0, "external effect pass readbacks");
        Mapping(f, native.get(), "none", "none");
        SameImage(baseline, sample("external_detached"), "external effect detach");
        std::ofstream report(output / "report.json");
        report << "{\"native\":" << (native ? "true" : "false")
               << ",\"failures\":0,\"up_draws\":" << recording.screenDraws << "}\n";
        Check(report.good() && dialogs == 0, "external effect completion");
        return 0;
    }
    const auto simple = f.directory / "simple.fx";
    const auto multi = f.directory / "multi.fx";
    WriteEffect(simple, false);
    WriteEffect(multi, true);
    Mapping(f, native.get(), simple.string(), "none");
    const auto material = sample("material");
    Check(material.color != baseline.color, "model assignment must change pixels");
    Mapping(f, native.get(), simple.string(), "none", SubsetAssignment::Standard);
    const auto subsetNone = sample("subset_none");
    Check(subsetNone.color != material.color,
          "explicit none must override the whole-object effect");
    Mapping(f, native.get(), simple.string(), "none", SubsetAssignment::Effect);
    sample("subset");
    Mapping(f, native.get(), "none", simple.string());
    const auto accessory = sample("accessory");
    Check(accessory.color != baseline.color, "accessory assignment must change pixels");
    Mapping(f, native.get(), multi.string(), simple.string());
    sample("multipass");
    const auto parameters = f.directory / "parameters.fx";
    WriteParameterEffect(parameters);
    Mapping(f, native.get(), parameters.string(), parameters.string(), SubsetAssignment::Inherit,
            true);
    const auto parameterImage = sample("parameters");
    app.PlaybackActive() = 1;
    app.FrameStepPlayback() = 1;
    app.PlaybackCursorSeconds() = .25f;
    const auto recorded = sample("recording");
    SameImage(recorded, sample("recording_repeat"), "recording time stays fixed between steps");
    app.PlaybackCursorSeconds() = .375f;
    Check(recorded.color != sample("recording_next").color, "time uniforms follow the AVI cursor");
    app.FrameStepPlayback() = 0;
    app.PlaybackActive() = 0;
    app.PlaybackCursorSeconds() = 0;
    SameImage(parameterImage, sample("recording_return"), "return to the editor frame");
    const float alpha = model.materials[0].diffuse[3];
    model.materials[0].diffuse[3] = alpha * .4f;
    const auto transparent = sample("transparent");
    Check(parameterImage.color != transparent.color, "transparent material must change pixels");
    model.materials[0].diffuse[3] = alpha;
    const auto savedLight = app.SceneLight();
    app.SceneLight().Diffuse.r = .2f;
    app.SceneLight().Direction.x = .4f;
    const auto savedView = view;
    const D3DXVECTOR3 shiftedEye(eye.x + 1, eye.y, eye.z);
    D3DXMatrixLookAtLH(&view, &shiftedEye, &center, &up);
    const auto changedParameters = sample("parameters_changed");
    Check(parameterImage.color != changedParameters.color,
          "changed matrices and light must change pixels");
    app.SceneLight() = savedLight;
    view = savedView;
    Mapping(f, native.get(), "none", "none");
    const auto detached = sample("detached");
    SameImage(baseline, detached, "detaching assignments changed baseline");
    const auto fixed = WriteOffscreenEffect(f);
    recording.offscreen = nullptr;
    Mapping(f, native.get(), fixed.string(), "none");
    const auto fixedImage = sample("offscreen");
    const auto fixedPixels = Offscreen(recording, 64, output / "offscreen_target.png");
    const auto fixedRepeat = sample("offscreen_repeat");
    SameImage(fixedImage, fixedRepeat, "offscreen repeat image");
    Check(fixedPixels == Offscreen(recording, 64, output / "offscreen_repeat_target.png"),
          "offscreen repeat pixels");
    VerifyReset(f, effect, view, projection, world, output);
    Check(fixedPixels == Offscreen(recording, 64, output / "offscreen_reset_target.png"),
          "offscreen Reset pixels");
    recording.offscreen = nullptr;
    const auto relative = WriteOffscreenEffect(f, true);
    Mapping(f, native.get(), relative.string(), "none");
    sample("relative");
    Offscreen(recording, 256, output / "relative_target.png");
    sample("resized", 256);
    Offscreen(recording, 128, output / "resized_target.png");
    sample("restored");
    Offscreen(recording, 256, output / "restored_target.png");
    VerifyReset(f, effect, view, projection, world, output, "relative_reset");
    Offscreen(recording, 256, output / "relative_reset_target.png");
    // Scene effects leave unrelated constant registers behind. Compare the
    // shaders' actual inputs and target readbacks, as for external packages.
    recording.capturePasses = true;
    VerifyFrameHistory(f, native.get(), model, recording, parameters, sample);
    MappingDefaults(f, native.get(), output, simple, multi, sample);
    Mapping(f, native.get(), "none", simple.string());
    Check(sample("atomic_accessory_assigned").color != baseline.color,
          "atomic accessory reload needs an assigned effect");
    auto* reloadedAccessory = mdl::Accessory(app.AccessorySlot(0));
    auto* previousMesh = static_cast<ID3DXMesh*>(reloadedAccessory->mesh);
    ID3DXMesh* replacementMesh = nullptr;
    Hr(previousMesh->CloneMeshFVF(previousMesh->GetOptions(), previousMesh->GetFVF(),
                                 f.device, &replacementMesh), "replace accessory geometry");
    previousMesh->Release();
    reloadedAccessory->mesh = replacementMesh;
    SameImage(baseline, sample("atomic_accessory_replaced"),
              "same-address accessory replacement retained its old effect assignment");
    // A PMM reload can replace a model between frames at the same address.
    // Keep the old geometry bound/alive to cover real D3D resource references
    // in addition to the cache's own reference. The old assignment must die.
    Mapping(f, native.get(), relative.string(), "none");
    const auto beforeReplacement = sample("atomic_model_assigned");
    Check(beforeReplacement.color != baseline.color, "atomic reload needs an assigned effect");
    Com<IDirect3DVertexBuffer9> previousGeometry;
    previousGeometry.p = static_cast<IDirect3DVertexBuffer9*>(model.vertexBuffer);
    previousGeometry->AddRef();
    ModelDispose(&model);
    std::memset(&model, 0, sizeof(model));
    ModelInitDefaults(&model);
    Check(ModelLoadPMD(&model, f.window, path.c_str(), f.renderer.get(), 0, 1,
                       f.physics.get(), app.PathWorkspace()), "reload model at the same address");
    model.comboSelIndex = model.comboSelIndex2 = 1;
    SeekModelFrame(model, 0, 0);
    ModelApplyMorphs(&model);
    SetPhysicsMode(&model, 0, app.ModelSlots(), 0);
    SetPhysicsMode(&model, 1, app.ModelSlots(), 0);
    model.shadowEnabled = 1;
    UpdateModelVertexBuffers(&app, &model, &world._11);
    Check(model.vertexBuffer != previousGeometry.p, "replacement must have new geometry");
    SameImage(baseline, sample("atomic_model_replaced"),
              "same-address model replacement retained its old effect assignment");
    Mapping(f, native.get(), relative.string(), "none");
    SameImage(fixedImage, sample("atomic_model_reassigned"), "same-address model reassignment");
    // Let the production host observe deletion before releasing the old ID.
    // Reapply the same EMM explicitly after loading the replacement model.
    app.ModelSlot(0) = nullptr;
    for (int id : {panel::kMainComboModel, panel::kMainComboGround, panel::kMainComboNormal})
        SendDlgItemMessageA(f.window, id, CB_DELETESTRING, 1, 0);
    sample("model_removed");
    ModelDispose(&model);
    ::operator delete(&model);
    auto& replacement = f.LoadModelFile(path, 0, 1);
    SeekModelFrame(replacement, 0, 0);
    ModelApplyMorphs(&replacement);
    SetPhysicsMode(&replacement, 0, app.ModelSlots(), 0);
    SetPhysicsMode(&replacement, 1, app.ModelSlots(), 0);
    replacement.shadowEnabled = 1;
    UpdateModelVertexBuffers(&app, &replacement, &world._11);
    sample("model_loaded");
    recording.offscreen = nullptr;
    Mapping(f, native.get(), relative.string(), "none");
    const auto reloaded = sample("model_reassigned");
    SameImage(fixedImage, reloaded, "model reload with the same effect");
    Offscreen(recording, 256, output / "model_reassigned_target.png");
    std::ofstream report(output / "report.json");
    report << "{\"native\":" << (native ? "true" : "false") << ",\"failures\":0}\n";
    Check(dialogs == 0, "MME oracle unexpected dialogs");
    return 0;
}
}
int wmain(int argc, wchar_t** argv) {
    SetEnvironmentVariableA("OMP_NUM_THREADS", "1");
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    const auto hook =
        SetWindowsHookExW(WH_CBT, CloseUnexpectedDialog, nullptr, GetCurrentThreadId());
    int result = 1;
    try {
        std::filesystem::path model, dll, output, modelEffect, sceneEffect;
        const bool targetsOnly = argc > 1 && std::wstring(argv[1]) == L"--targets-only";
        const int first = targetsOnly ? 2 : 1;
        Check((argc - first) % 2 == 0, "expected oracle option/path pairs");
        for (int i = first; i + 1 < argc; i += 2) {
            const std::wstring option(argv[i]);
            const auto path = std::filesystem::absolute(argv[i + 1]);
            if (option == L"--model")
                model = path;
            else if (option == L"--mme-original")
                dll = path;
            else if (option == L"--output")
                output = path;
            else if (option == L"--model-effect")
                modelEffect = path;
            else if (option == L"--scene-effect")
                sceneEffect = path;
            else
                throw std::runtime_error("unknown MME oracle option");
        }
        const bool temporary = output.empty();
        if (temporary)
            output = std::filesystem::temp_directory_path() /
                     ("mds-mme-images-" + std::to_string(GetCurrentProcessId()));
        result = Run(model, dll, output, modelEffect, sceneEffect, targetsOnly);
        if (temporary && result == 0) {
            std::error_code ignored;
            std::filesystem::remove_all(output, ignored);
        }
    } catch (const std::exception& e) {
        std::fprintf(stderr, "MME oracle: %s\n", e.what());
    }
    UnhookWindowsHookEx(hook);
    return result;
}
