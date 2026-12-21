#include "pass_planner.h"
#include "material_bind.h"
#include "mme_context.h"
#include "mme_globals.h"
#include "model_data.h"
#include "sas_exec.h"
#include "mmhack_api.h"
#include "mikudancestudio/globals.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include <memory>
#include "d3d9_device_fixture.hpp"
#include <d3dx9.h>
#include <cstdio>
#include <cstring>

namespace {
template<class T> struct Com {
    T* p = nullptr;
    ~Com() { if (p) p->Release(); }
    T* operator->() const { return p; }
};
struct GeometryDevice : SnapshotDeviceFixture {
    using SnapshotDeviceFixture::SnapshotDeviceFixture;
    int draws = 0;
    bool fail = false;

    HRESULT STDMETHODCALLTYPE DrawIndexedPrimitive(D3DPRIMITIVETYPE type, INT base, UINT first,
                                                    UINT count, UINT start, UINT primitives) override {
        ++draws;
        if (fail)
            return E_FAIL;
        return real->DrawIndexedPrimitive(type, base, first, count, start, primitives);
    }
};

struct Window {
    HWND handle = CreateWindowW(L"STATIC", L"MME buffer regression", WS_OVERLAPPED,
                                0, 0, 64, 64, nullptr, nullptr,
                                GetModuleHandleW(nullptr), nullptr);
    ~Window() { if (handle) DestroyWindow(handle); }
};
struct Module {
#ifdef _WIN64
    HMODULE handle = LoadLibraryW(L"d3dx9_43.dll");
#else
    HMODULE handle = LoadLibraryW(L"d3dx9_32.dll");
#endif
    ~Module() { if (handle) FreeLibrary(handle); }
};
}

// A real HAL test: shader compilation and successful DrawPrimitiveUP alone do
// not prove that a pixel survived depth/stencil/scissor tests. Exercise the
// production Draw=Buffer callback against a deliberately hostile host state.
int main() {
    Window window;
    Module d3dx;
    if (!d3dx.handle) {
        std::fprintf(stderr, "Required D3DX runtime is unavailable\n");
        return 1;
    }
    if (!window.handle) {
        std::puts("SKIP: test window unavailable");
        return 77;
    }
    Com<IDirect3D9> d3d;
    d3d.p = Direct3DCreate9(D3D_SDK_VERSION);
    if (!d3d.p) {
        std::puts("SKIP: Direct3D unavailable");
        return 77;
    }
    D3DPRESENT_PARAMETERS pp = {};
    pp.BackBufferWidth = pp.BackBufferHeight = 64;
    pp.BackBufferFormat = D3DFMT_A8R8G8B8;
    pp.BackBufferCount = 1;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.hDeviceWindow = window.handle;
    pp.Windowed = TRUE;
    pp.EnableAutoDepthStencil = TRUE;
    pp.AutoDepthStencilFormat = D3DFMT_D24S8;
    pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    Com<IDirect3DDevice9> device;
#define REQUIRE_HR(call) do { const HRESULT result = (call); if (FAILED(result)) { \
    std::fprintf(stderr, "%s failed: 0x%08lX\n", #call, static_cast<unsigned long>(result)); return 1; } } while (0)
    const HRESULT deviceResult = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL,
        window.handle, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &device.p);
    if (FAILED(deviceResult)) {
        std::printf("SKIP: required HAL device unavailable: 0x%08lX\n",
                    static_cast<unsigned long>(deviceResult));
        return 77;
    }

    using CreateEffect = HRESULT (WINAPI*)(IDirect3DDevice9*, LPCVOID, UINT,
        const D3DXMACRO*, ID3DXInclude*, DWORD, ID3DXEffectPool*, ID3DXEffect**, ID3DXBuffer**);
    const auto createEffect = reinterpret_cast<CreateEffect>(
        GetProcAddress(d3dx.handle, "D3DXCreateEffect"));
    if (!createEffect) return 1;
    const char source[] =
        "float4 VS(float4 p : POSITION) : POSITION { return p; }\n"
        "float4 PS() : COLOR0 { return float4(0,1,0,1); }\n"
        "technique T { pass P { VertexShader=compile vs_3_0 VS();"
        "PixelShader=compile ps_3_0 PS(); } }\n";
    Com<ID3DXEffect> effect;
    Com<ID3DXBuffer> errors;
    HRESULT compiled = createEffect(device.p, source, static_cast<UINT>(std::strlen(source)),
        nullptr, nullptr, 0, nullptr, &effect.p, &errors.p);
    if (FAILED(compiled)) {
        std::fprintf(stderr, "Effect compilation: %s\n",
                     errors.p ? static_cast<const char*>(errors->GetBufferPointer()) : "failed");
        return 1;
    }
    REQUIRE_HR(effect->SetTechnique(effect->GetTechnique(0)));
    Com<IDirect3DVertexDeclaration9> declaration;
    const D3DVERTEXELEMENT9 elements[] = {
        {0, 0, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0},
        D3DDECL_END()
    };
    REQUIRE_HR(device->CreateVertexDeclaration(elements, &declaration.p));
    Com<IDirect3DVertexBuffer9> vertices;
    Com<IDirect3DIndexBuffer9> indices;
    REQUIRE_HR(device->CreateVertexBuffer(256, 0, 0, D3DPOOL_MANAGED, &vertices.p, nullptr));
    REQUIRE_HR(device->CreateIndexBuffer(12, 0, D3DFMT_INDEX16, D3DPOOL_MANAGED, &indices.p, nullptr));
    REQUIRE_HR(device->SetVertexDeclaration(declaration.p));
    REQUIRE_HR(device->SetStreamSource(0, vertices.p, 12, 32));
    REQUIRE_HR(device->SetIndices(indices.p));
    REQUIRE_HR(device->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE));
    REQUIRE_HR(device->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESS));
    REQUIRE_HR(device->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID));
    REQUIRE_HR(device->SetRenderState(D3DRS_LIGHTING, TRUE));
    REQUIRE_HR(device->SetRenderState(D3DRS_STENCILENABLE, TRUE));
    REQUIRE_HR(device->SetRenderState(D3DRS_STENCILFUNC, D3DCMP_NEVER));
    REQUIRE_HR(device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE));
    REQUIRE_HR(device->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL,
                           0xffff0000, 0.0f, 0));
    const RECT centerScissor = {16, 16, 48, 48};
    REQUIRE_HR(device->SetScissorRect(&centerScissor));
    REQUIRE_HR(device->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE));
    REQUIRE_HR(device->SetRenderState(D3DRS_MULTISAMPLEANTIALIAS, TRUE));
    REQUIRE_HR(device->BeginScene());
    HRESULT drawn = mme::SasDefaultDrawBufferPass(effect.p, device.p, 0);
    REQUIRE_HR(device->EndScene());
    REQUIRE_HR(drawn);

    int failures = 0;
    const auto check = [&](bool ok, const char* message) {
        if (!ok) { std::fprintf(stderr, "%s\n", message); ++failures; }
    };
    const D3DRENDERSTATETYPE states[] = {D3DRS_ZENABLE, D3DRS_FILLMODE, D3DRS_LIGHTING,
        D3DRS_STENCILENABLE, D3DRS_SCISSORTESTENABLE, D3DRS_MULTISAMPLEANTIALIAS};
    const DWORD expected[] = {D3DZB_TRUE, D3DFILL_SOLID, TRUE, TRUE, TRUE, TRUE};
    for (int i = 0; i < 6; ++i) {
        DWORD actual = 0;
        REQUIRE_HR(device->GetRenderState(states[i], &actual));
        if (actual != expected[i]) {
            std::fprintf(stderr, "Render state %u not restored: %lu != %lu\n",
                         static_cast<unsigned>(states[i]), actual, expected[i]);
            ++failures;
        }
    }
    Com<IDirect3DVertexDeclaration9> restoredDecl;
    Com<IDirect3DVertexBuffer9> restoredStream;
    Com<IDirect3DIndexBuffer9> restoredIndices;
    UINT offset = 0, stride = 0;
    REQUIRE_HR(device->GetVertexDeclaration(&restoredDecl.p));
    REQUIRE_HR(device->GetStreamSource(0, &restoredStream.p, &offset, &stride));
    REQUIRE_HR(device->GetIndices(&restoredIndices.p));
    check(restoredDecl.p == declaration.p, "Vertex declaration not restored");
    check(restoredStream.p == vertices.p && offset == 12 && stride == 32,
          "Stream 0 buffer/offset/stride not restored");
    check(restoredIndices.p == indices.p, "Index buffer not restored");

    Com<IDirect3DSurface9> backBuffer;
    Com<IDirect3DSurface9> readback;
    REQUIRE_HR(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &backBuffer.p));
    REQUIRE_HR(device->CreateOffscreenPlainSurface(64, 64, D3DFMT_A8R8G8B8,
                                                  D3DPOOL_SYSTEMMEM, &readback.p, nullptr));
    REQUIRE_HR(device->GetRenderTargetData(backBuffer.p, readback.p));
    D3DLOCKED_RECT locked = {};
    REQUIRE_HR(readback->LockRect(&locked, nullptr, D3DLOCK_READONLY));
    DWORD pixel = 0;
    DWORD outsidePixel = 0;
    std::memcpy(&pixel, static_cast<const char*>(locked.pBits) + 32 * locked.Pitch + 32 * 4, 4);
    std::memcpy(&outsidePixel, static_cast<const char*>(locked.pBits) + 8 * locked.Pitch + 8 * 4, 4);
    REQUIRE_HR(readback->UnlockRect());
    std::printf("Draw=Buffer center pixel: 0x%08lX (expected green 0xFF00FF00)\n", pixel);
    check((pixel & 0x00ffffff) == 0x0000ff00,
          "Draw=Buffer did not cover the center pixel with host depth testing enabled");
    check((outsidePixel & 0x00ffffff) == 0x00ff0000,
          "Draw=Buffer changed a pixel outside the host scissor rectangle");

    // Exercise the actual semantic resolver/binder, not a parallel copy of
    // its size selection. Intermediate pass viewports must not replace the
    // BeginScene size or the active offscreen turn's size.
    {
        const char geometrySource[] = R"(
            struct Output { float4 p : POSITION; float ok : TEXCOORD0; };
            Output VS(float4 p : POSITION, float index : PSIZE15) {
                Output o;
                o.p = p;
                o.ok = abs(index - (p.x > 0 ? 2 : p.y > 0 ? 1 : 0)) < 0.01 ? 1 : 0;
                return o;
            }
            float4 PS(float ok : TEXCOORD0) : COLOR0 { return float4(1-ok,ok,0,1); }
            technique Main < string MMDPass = "object"; > {
                pass P { VertexShader=compile vs_3_0 VS(); PixelShader=compile ps_3_0 PS(); }
            }
            technique Empty < string MMDPass = "shadow"; > {}
            technique Outline < string MMDPass = "edge"; > {
                pass P { VertexShader=compile vs_3_0 VS(); PixelShader=compile ps_3_0 PS(); }
            }
        )";
        Com<ID3DXEffect> geometry;
        REQUIRE_HR(createEffect(device.p, geometrySource, sizeof(geometrySource)-1,
            nullptr, nullptr, 0, nullptr, &geometry.p, nullptr));
        using Parsed = std::unique_ptr<mme::SasEffect, decltype(&mme::SasUnload)>;
        Parsed parsed(mme::SasParse(geometry.p, "geometry.fx", device.p), &mme::SasUnload);
        if (!parsed || parsed->techniques.empty() || parsed->techniques[0].passes.empty() ||
            !parsed->techniques[0].passes[0].needsPsize15) {
            std::fprintf(stderr, "PSIZE15 input was not recognized\n");
            return 1;
        }

        GeometryDevice recording(device.p);
        mme::MmeContext context(&recording);
        mme::ModelData model(&recording, 101, "geometry.x", 0, 1, nullptr);
        mme::EffectOwnerManager manager;
        struct RestoreGlobals {
            mme::MmeContext* context = mme::g_context;
            mme::EffectOwnerManager* manager = mme::g_ownerManager;
            ~RestoreGlobals() {
                mme::g_context = context;
                mme::g_ownerManager = manager;
            }
        } restore;
        mme::g_context = &context;
        mme::g_ownerManager = &manager;
        mme::SasEnsureHostCallbacksInstalled();
        auto* binding = mme::MmeEnsureMaterialBinding(0, &model, -1, geometry.p, "", nullptr);
        binding->sas = parsed.get();
        binding->drawTechniques.build(*parsed, 1);

        const float positions[] = {-1,-1,0, -1,3,0, 3,-1,0};
        const WORD order[] = {0,1,2};
        Com<IDirect3DVertexBuffer9> vb;
        Com<IDirect3DIndexBuffer9> ib;
        REQUIRE_HR(device->CreateVertexBuffer(sizeof positions, D3DUSAGE_WRITEONLY, D3DFVF_XYZ,
                                              D3DPOOL_MANAGED, &vb.p, nullptr));
        REQUIRE_HR(device->CreateIndexBuffer(sizeof order, D3DUSAGE_WRITEONLY, D3DFMT_INDEX16,
                                             D3DPOOL_MANAGED, &ib.p, nullptr));
        void* data = nullptr;
        REQUIRE_HR(vb->Lock(0, 0, &data, 0));
        std::memcpy(data, positions, sizeof positions);
        REQUIRE_HR(vb->Unlock());
        REQUIRE_HR(ib->Lock(0, 0, &data, 0));
        std::memcpy(data, order, sizeof order);
        REQUIRE_HR(ib->Unlock());
        REQUIRE_HR(device->SetStreamSource(0, vb.p, 0, 3 * sizeof(float)));
        REQUIRE_HR(device->SetFVF(D3DFVF_XYZ));
        REQUIRE_HR(device->SetIndices(ib.p));
        REQUIRE_HR(device->SetRenderState(D3DRS_ZENABLE, FALSE));
        REQUIRE_HR(device->SetRenderState(D3DRS_LIGHTING, FALSE));
        REQUIRE_HR(device->SetRenderState(D3DRS_STENCILENABLE, FALSE));
        REQUIRE_HR(device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE));
        REQUIRE_HR(device->Clear(0, nullptr, D3DCLEAR_TARGET, 0xffff0000, 1, 0));

        mme::RenderSnapshot snap{};
        snap.indexed = 1;
        snap.primitive_type = D3DPT_TRIANGLELIST;
        snap.vertex_count = 3;
        snap.primitive_count = 1;
        snap.effect_file_used = 1;
        auto draw = [&](int mode) {
            snap.draw_type = mode + 1;
            snap.draw_type_index = mode;
            mme::MmeDrawModel(&model, snap);
        };
        auto restored = [&] {
            Com<IDirect3DVertexBuffer9> stream;
            UINT offset = 0, stride = 0;
            DWORD fvf = 0;
            return device->GetStreamSource(1, &stream.p, &offset, &stride) == S_OK && !stream.p &&
                   device->GetFVF(&fvf) == S_OK && fvf == D3DFVF_XYZ && !context.activeDraw.model;
        };
        REQUIRE_HR(device->BeginScene());
        draw(mme::kSasPassObject);
        REQUIRE_HR(device->EndScene());
        check(recording.draws == 1 && !parsed->runFailed && restored(),
              "Geometry restores the declaration and removes the temporary index stream");
        REQUIRE_HR(device->GetRenderTargetData(backBuffer.p, readback.p));
        REQUIRE_HR(readback->LockRect(&locked, nullptr, D3DLOCK_READONLY));
        std::memcpy(&pixel, static_cast<const char*>(locked.pBits) + 32 * locked.Pitch + 32 * 4, 4);
        REQUIRE_HR(readback->UnlockRect());
        check((pixel & 0xffffff) == 0x00ff00, "PSIZE15 provides the three vertex indices in order");

        const char hostSource[] =
            "technique Host { pass Base { FillMode = SOLID; } pass Edge { FillMode = WIREFRAME; } }";
        Com<ID3DXEffect> host;
        REQUIRE_HR(createEffect(device.p, hostSource, sizeof(hostSource)-1, nullptr, nullptr,
                                0, nullptr, &host.p, nullptr));
        REQUIRE_HR(host->SetTechnique(host->GetTechnique(0)));
        REQUIRE_HR(device->BeginScene());
        UINT passCount = 0;
        REQUIRE_HR(host->Begin(&passCount, 0));
        REQUIRE_HR(host->BeginPass(1));
        auto* previousEffect = mme::g_currentEffect;
        mme::g_currentEffect = host.p;
        draw(mme::kSasPassEdge);
        mme::g_currentEffect = previousEffect;
        DWORD fill = 0;
        REQUIRE_HR(device->GetRenderState(D3DRS_FILLMODE, &fill));
        check(fill == D3DFILL_SOLID && recording.draws == 2 && restored(),
              "An edge pass reopens host pass zero and restores the vertex declaration");
        REQUIRE_HR(host->EndPass());
        REQUIRE_HR(host->End());

        recording.draws = 0;
        snap.subset_index = -1;
        draw(mme::kSasPassObject);
        check(recording.draws == 0, "A negative subset has no geometry");
        snap.subset_index = 0;
        draw(mme::kSasPassShadow);
        check(recording.draws == 0, "An intentionally empty technique suppresses geometry");
        draw(mme::kSasPassZplot);
        check(recording.draws == 1, "An unmatched technique forwards the original draw once");
        recording.fail = true;
        draw(mme::kSasPassObject);
        check(parsed->runFailed && recording.draws == 2 && restored(),
              "Pass failure cleans the index stream without replaying the failed draw");
        recording.fail = false;
        REQUIRE_HR(geometry->EndPass());
        REQUIRE_HR(geometry->End());
        draw(mme::kSasPassObject);
        check(recording.draws == 3 && parsed->runFailed && restored(),
              "Further draws bypass a failed effect");
        REQUIRE_HR(device->EndScene());
    }

    {
        const char viewportSource[] =
            "float2 ViewSize : VIEWPORTPIXELSIZE;\n"
            "float4 PS() : COLOR0 { return float4(ViewSize,0,1); }\n"
            "technique T { pass P { PixelShader=compile ps_3_0 PS(); } }\n";
        Com<ID3DXEffect> viewportEffect;
        REQUIRE_HR(createEffect(device.p, viewportSource,
            static_cast<UINT>(std::strlen(viewportSource)), nullptr, nullptr,
            0, nullptr, &viewportEffect.p, nullptr));
        Com<IDirect3DSurface9> largeTarget;
        Com<IDirect3DSurface9> offscreenTarget;
        REQUIRE_HR(device->CreateRenderTarget(1024, 512, D3DFMT_A8R8G8B8,
            D3DMULTISAMPLE_NONE, 0, FALSE, &largeTarget.p, nullptr));
        REQUIRE_HR(device->CreateRenderTarget(640, 360, D3DFMT_A8R8G8B8,
            D3DMULTISAMPLE_NONE, 0, FALSE, &offscreenTarget.p, nullptr));
        REQUIRE_HR(device->SetDepthStencilSurface(nullptr));
        REQUIRE_HR(device->SetRenderTarget(0, largeTarget.p));
        mme::MmeContext context(device.p);
        mme::ModelData model(device.p, 0, "viewport-test.x", 0, 0, nullptr);
        mme::MaterialBinding binding;
        binding.effect = viewportEffect.p;
        mme::RenderSnapshot snapshot{};
        snapshot.effect_file_used = 1;
        struct RestoreGlobals {
            mme::MmeContext* context = mme::g_context;
            D3DVIEWPORT9 viewport = mme::g_beginViewport;
            ~RestoreGlobals() {
                mme::g_context = context;
                mme::g_beginViewport = viewport;
            }
        } restoreGlobals;
        mme::g_context = &context;
        mme::g_beginViewport = {0, 0, 1024, 512, 0.0f, 1.0f};
        D3DVIEWPORT9 intermediate = {0, 0, 256, 128, 0.0f, 1.0f};
        REQUIRE_HR(device->SetViewport(&intermediate));
        mme::MmeBindModelParameters(&model, &binding, snapshot);
        mme::MmeBindPassParameters(&model, &binding, snapshot);
        const D3DXHANDLE viewSize = viewportEffect->GetParameterByName(nullptr, "ViewSize");
        check(viewSize != nullptr, "VIEWPORTPIXELSIZE test parameter missing");
        float size[2] = {};
        REQUIRE_HR(viewportEffect->GetFloatArray(viewSize, size, 2));
        check(size[0] == 1024 && size[1] == 512,
              "VIEWPORTPIXELSIZE must use BeginScene dimensions, not the 256x128 viewport");
        mme::SasResource offscreen;
        offscreen.surface = offscreenTarget.p; // borrowed; Com owns the surface
        context.currentBindingOffscreen = &offscreen;
        REQUIRE_HR(device->SetRenderTarget(0, offscreenTarget.p));
        intermediate.Width = 160;
        intermediate.Height = 90;
        REQUIRE_HR(device->SetViewport(&intermediate));
        mme::MmeBindModelParameters(&model, &binding, snapshot);
        mme::MmeBindPassParameters(&model, &binding, snapshot);
        REQUIRE_HR(viewportEffect->GetFloatArray(viewSize, size, 2));
        check(size[0] == 640 && size[1] == 360,
              "VIEWPORTPIXELSIZE must use offscreen turn dimensions, not the 160x90 viewport");
        context.currentBindingOffscreen = nullptr;
        std::printf("VIEWPORTPIXELSIZE offscreen binding: %.0fx%.0f (expected 640x360)\n",
                    size[0], size[1]);
    }

    {
        const char colorSource[] =
            "int VertexCount; float4 Outline : EDGECOLOR; float4 Shadow : GROUNDSHADOWCOLOR;\n"
            "float4 EgColor; float4 SpcColor; float4 DifColor; float4 ToonColor;\n"
            "technique T { pass P {} }\n";
        Com<ID3DXEffect> effect;
        REQUIRE_HR(createEffect(device.p, colorSource, sizeof(colorSource) - 1,
                                nullptr, nullptr, 0, nullptr, &effect.p, nullptr));
        auto app = std::make_unique<mikudancestudio::MMDApp>();
        std::memset(&app->state, 0, sizeof app->state);
        mikudancestudio::g_Block = app.get();
        mme::ModelData model(device.p, 0, "color-test.pmx", 1, 0, nullptr);
        mikudancestudio::g_Block = nullptr;
        mme::MaterialBinding binding;
        binding.effect = effect.p;
        mme::RenderSnapshot snap{};
        snap.draw_type = MMH_DRAW_EDGE;

        REQUIRE_HR(device->SetStreamSource(0, nullptr, 0, 0));
        mme::MmeBindModelParameters(&model, &binding, snap);
        int count = 0;
        REQUIRE_HR(effect->GetInt("VertexCount", &count));
        check(count == -1, "Unbound stream was cached as a zero-length mesh");

        struct Vertex { float x, y, z; DWORD color; };
        constexpr DWORD fvf = D3DFVF_XYZ | D3DFVF_DIFFUSE;
        const Vertex triangle[] = {{}, {}, {1, 1, 0, 0x80123456}};
        const WORD order[] = {1, 2, 0};
        Com<IDirect3DVertexBuffer9> vb;
        Com<IDirect3DIndexBuffer9> ib;
        REQUIRE_HR(device->CreateVertexBuffer(sizeof triangle, 0, fvf, D3DPOOL_MANAGED, &vb.p, nullptr));
        REQUIRE_HR(device->CreateIndexBuffer(sizeof order, 0, D3DFMT_INDEX16, D3DPOOL_MANAGED, &ib.p, nullptr));
        void* data = nullptr;
        REQUIRE_HR(vb->Lock(0, 0, &data, 0));
        std::memcpy(data, triangle, sizeof triangle);
        REQUIRE_HR(vb->Unlock());
        REQUIRE_HR(ib->Lock(0, 0, &data, 0));
        std::memcpy(data, order, sizeof order);
        REQUIRE_HR(ib->Unlock());
        REQUIRE_HR(device->SetFVF(fvf));
        REQUIRE_HR(device->SetStreamSource(0, vb.p, 0, sizeof(Vertex)));
        REQUIRE_HR(device->SetIndices(ib.p));
        snap.start_index = 1;
        D3DXMATRIX frame, draw, inverse, local, expected;
        D3DXMatrixRotationY(&frame, 0.37f);
        frame._41 = 3.25f;
        REQUIRE_HR(device->SetTransform(D3DTS_WORLD, &frame));
        auto& scene = mme::g_sceneTransforms;
        scene.captureCamera(*device.p);
        D3DXMatrixRotationZ(&scene.light.viewProjection, 0.43f);

        D3DXMatrixRotationZ(&draw, -0.78f);
        draw._42 = 6.8f;
        REQUIRE_HR(device->SetTransform(D3DTS_WORLD, &draw));
        mme::MmeUpdateModelRenderSnapshot(model, snap);
        D3DXMatrixInverse(&inverse, nullptr, &frame);
        D3DXMatrixMultiply(&local, &draw, &inverse);
        D3DXMatrixMultiply(&expected, &local, &scene.light.viewProjection);
        check(std::memcmp(&snap.model_world, &local, sizeof local) == 0 &&
              snap.effect_world._41 == 0 && snap.effect_world._42 == 0 && snap.effect_world._43 == 0 &&
              std::memcmp(&snap.light_view_projection, &expected, sizeof expected) == 0 &&
              snap.draw_type_index == 3, "Fixed-function model and light transforms");
        mme::MmeBindModelParameters(&model, &binding, snap);
        REQUIRE_HR(effect->GetInt("VertexCount", &count));
        check(count == 3, "Stream size was not retried after binding the mesh");

        D3DMATERIAL9 material{};
        material.Diffuse = {0.5f, 0.25f, 1, 0.75f};
        material.Ambient = {1, 0.5f, 0.25f, 1};
        material.Emissive.r = 0.25f;
        REQUIRE_HR(device->SetMaterial(&material));
        D3DLIGHT9 light{};
        light.Type = D3DLIGHT_DIRECTIONAL;
        light.Direction.z = 1;
        light.Ambient = {0.5f, 1, 1, 1};
        light.Diffuse = {1, 0.5f, 1, 1};
        REQUIRE_HR(device->SetLight(0, &light));
        mme::MmeBindPassParameters(&model, &binding, snap);
        float color[4]{};
        constexpr float unit = 1.0f / 255.0f;
        REQUIRE_HR(effect->GetFloatArray("Outline", color, 4));
        check(color[0] == 0x12 * unit && color[1] == 0x34 * unit &&
              color[2] == 0x56 * unit && color[3] == 0x80 * unit,
              "Edge color must use ARGB from the first indexed vertex");
        REQUIRE_HR(effect->GetFloatArray("EgColor", color, 4));
        check(color[0] == 0.5f && color[3] == 0.75f, "Fixed-function ambient and emission");
        REQUIRE_HR(effect->GetFloatArray("SpcColor", color, 4));
        check(color[3] == 0.1f, "Zero specular power fallback");
        REQUIRE_HR(effect->GetFloatArray("DifColor", color, 4));
        check(color[1] == 0.125f && color[3] == 1, "Fixed-function diffuse lighting");

        snap.draw_type = MMH_DRAW_SHADOW;
        mme::MmeBindPassParameters(&model, &binding, snap);
        REQUIRE_HR(effect->GetFloatArray("Shadow", color, 4));
        check(color[0] == 0.5f && color[2] == 0.25f && color[3] == 0x80 * unit * 0.65f,
              "Ground shadow uses ambient light and indexed vertex alpha");
        REQUIRE_HR(device->SetStreamSource(0, nullptr, 0, 0));
        check(model.vertexCount() == 3, "Valid model vertex count was lost after a stream change");

        snap.draw_type = MMH_DRAW_NORMAL_NOSELFSHADOW;
        snap.effect_file_used = false;
        for (int i = 0; i < 8; ++i) {
            Com<IDirect3DTexture9> toon;
            REQUIRE_HR(device->CreateTexture(2, 2, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED,
                                             &toon.p, nullptr));
            D3DLOCKED_RECT lock{};
            REQUIRE_HR(toon->LockRect(0, &lock, nullptr, 0));
            *static_cast<DWORD*>(lock.pBits) = 0;
            auto* bottom = static_cast<BYTE*>(lock.pBits) + lock.Pitch;
            *reinterpret_cast<DWORD*>(bottom) = 0x8000ff00 | (i << 16);
            REQUIRE_HR(toon->UnlockRect(0));
            REQUIRE_HR(device->SetTexture(0, toon.p));
            mme::MmeBindPassParameters(&model, &binding, snap);
            REQUIRE_HR(effect->GetFloatArray("ToonColor", color, 4));
            check(color[0] == i / 255.0f && color[1] == 1 && color[2] == 0 &&
                      color[3] == 128 / 255.0f, "New toon must have its own bottom-left sample");
            REQUIRE_HR(toon->LockRect(0, &lock, nullptr, 0));
            *reinterpret_cast<DWORD*>(static_cast<BYTE*>(lock.pBits) + lock.Pitch) = 0;
            REQUIRE_HR(toon->UnlockRect(0));
            mme::MmeBindPassParameters(&model, &binding, snap);
            REQUIRE_HR(effect->GetFloatArray("ToonColor", color, 4));
            check(color[1] == 1, "The first sample stays cached on the same texture");
            REQUIRE_HR(device->SetTexture(0, nullptr));
        }
        mme::MmeBindPassParameters(&model, &binding, snap);
        REQUIRE_HR(effect->GetFloatArray("ToonColor", color, 4));
        check(color[0] == 1 && color[1] == 1 && color[2] == 1 && color[3] == 1,
              "No bound toon returns white");
    }
    if (!failures) std::puts("MME Draw=Buffer HAL regression passed");
    return failures ? 1 : 0;
}
