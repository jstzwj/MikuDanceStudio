// Exercise the production loader with real D3DX, files and include resolution.
// Native references: x86 MMEffect RVA 0xCD10 (A), x64 RVA 0xC16A (W).
#include "effect_engine.h"
#include "material_bind.h"
#include "model_data.h"
#include "mikudancestudio/globals.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include <cmath>
#include "d3d9_device_fixture.hpp"
#include "mme_context.h"
#include "sas_exec.h"
#include "mme_globals.h"
#include "mme_util.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <vector>

namespace {
void Check(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
template <class T> struct Com {
    T* p = nullptr;
    ~Com() {
        if (p)
            p->Release();
    }
};
struct Window {
    HWND handle = CreateWindowW(L"STATIC", L"Effect path regression", WS_OVERLAPPED, 0, 0, 64, 64,
                                nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    ~Window() {
        if (handle)
            DestroyWindow(handle);
    }
};
struct Runtime {
    explicit Runtime(IDirect3DDevice9* device) {
        mme::g_context = new mme::MmeContext(device);
        mme::MmeEngineInit(device, false);
    }
    ~Runtime() {
        mme::MmeEngineTerm();
        if (mme::g_effectPool) {
            mme::g_effectPool->Release();
            mme::g_effectPool = nullptr;
        }
        if (mme::g_offscreenSurface) {
            mme::g_offscreenSurface->Release();
            mme::g_offscreenSurface = nullptr;
        }
        delete mme::g_context;
        mme::g_context = nullptr;
    }
};
struct Files {
    std::filesystem::path directory = std::filesystem::temp_directory_path() /
                                      ("mme-path-" + std::to_string(GetCurrentProcessId()));
    ~Files() {
        std::error_code error;
        std::filesystem::remove_all(directory, error);
    }
};
void Write(const std::filesystem::path& path, const char* text) {
    std::ofstream output(path, std::ios::binary);
    output << text;
    Check(output.good(), "write effect fixture");
}
bool Representable(const std::wstring& value) {
    return mme::MmeAnsiToWide(mme::MmeWideToAnsi(value.c_str()).c_str()) == value;
}
std::wstring NonAsciiName() {
    // Always exercise Japanese paths when the process ACP supports them.
    // On other legacy locales, use a representable non-ASCII name to catch
    // the same UTF-8/ANSI mismatch without changing the machine's locale.
    for (const wchar_t* candidate : {L"\u65e5\u672c\u8a9e", L"\u00e9", L"\u0416", L"\u03a9",
                                     L"\u011f", L"\u05d0", L"\u0639", L"\u0e01"}) {
        if (Representable(candidate))
            return candidate;
    }
    throw std::runtime_error("no non-ASCII name representable in the process ACP");
}

void CompilePaths() {
    // This checks the native file/compiler path even on a locked desktop.
    // IUnknown is the SDK compiler interface's prefix; only Release is used.
    const auto runtime = GetModuleHandleW(sizeof(void*) == 8 ? L"d3dx9_43.dll" : L"d3dx9_32.dll");
    using CompileA =
        HRESULT(WINAPI*)(LPCSTR, const D3DXMACRO*, ID3DXInclude*, DWORD, IUnknown**, ID3DXBuffer**);
    using CompileW = HRESULT(WINAPI*)(LPCWSTR, const D3DXMACRO*, ID3DXInclude*, DWORD, IUnknown**,
                                      ID3DXBuffer**);
    const auto compileA =
        reinterpret_cast<CompileA>(GetProcAddress(runtime, "D3DXCreateEffectCompilerFromFileA"));
    const auto compileW =
        reinterpret_cast<CompileW>(GetProcAddress(runtime, "D3DXCreateEffectCompilerFromFileW"));
    Check(compileA && compileW, "native compiler exports are available");
    Files files;
    struct RestoreDirectory {
        std::filesystem::path previous = std::filesystem::current_path();
        ~RestoreDirectory() {
            std::error_code error;
            std::filesystem::current_path(previous, error);
        }
    } restore;
    const auto nonAscii = NonAsciiName();
    for (const auto& folder : {std::wstring(L"ascii"), nonAscii}) {
        const auto directory = files.directory / folder;
        std::filesystem::create_directories(directory);
        // Original MMEffect supplies this CWD to the older native compiler.
        Check(SetCurrentDirectoryA(mme::MmeWideToAnsi(directory.c_str()).c_str()) != FALSE,
              "set original ANSI include directory");
        Write(directory / "common.fxh", "#define VALUE 42\n");
        for (const auto& name : {std::wstring(L"plain.fx"), nonAscii + L".fx"}) {
            const auto path = directory / name;
            Check(Representable(path.wstring()), "native compiler path roundtrips through ACP");
            for (bool missingInclude : {false, true}) {
                Write(
                    path,
                    missingInclude
                        ? "#include \"missing_include.fxh\"\ntechnique Main { pass P {} }\n"
                        : "#include \"common.fxh\"\nfloat Marker = VALUE;\ntechnique Main { pass P {} }\n");
                const auto ansi = mme::MmeWideToAnsi(path.c_str());
                Com<IUnknown> compiler;
                Com<ID3DXBuffer> errors;
#if defined(_M_X64)
                const HRESULT result = compileW(mme::MmeAnsiToWide(ansi.c_str()).c_str(), nullptr,
                                                nullptr, 0x1000, &compiler.p, &errors.p);
#else
                const HRESULT result =
                    compileA(ansi.c_str(), nullptr, nullptr, 0, &compiler.p, &errors.p);
#endif
                if (!missingInclude) {
                    if (FAILED(result) && errors.p)
                        std::fprintf(stderr, "%s\n",
                                     static_cast<const char*>(errors.p->GetBufferPointer()));
                    Check(result == S_OK && compiler.p,
                          "native compiler opens non-ASCII effect and relative include");
                } else {
                    Check(FAILED(result) && !compiler.p && errors.p &&
                              std::strstr(static_cast<const char*>(errors.p->GetBufferPointer()),
                                          "missing_include.fxh"),
                          "native compiler preserves include failure diagnostic");
                }
            }
        }
    }
    std::printf("Native compiler paths: ACP=%u, 4 paths and include failures passed\n", GetACP());
}
float Read(ID3DXEffect* effect, const char* name) {
    float value = -1;
    Check(SUCCEEDED(effect->GetFloat(name, &value)), "read compiled effect parameter");
    return value;
}

void CheckFileTextures(IDirect3DDevice9* device, const std::filesystem::path& dir) {
    std::filesystem::create_directories(dir);
    const auto image = dir / "shared.png";
    std::filesystem::copy_file(std::filesystem::path(__FILE__).parent_path().parent_path() /
                                   "res" / "assets" / "toon01.png", image);
    const auto path = dir / "shared.fx";
    Write(path, R"(
        texture2D A < string ResourceName = "shared.png"; int Width = 16; int Height = 16; >;
        texture2D B < string ResourceName = "shared.png"; int Width = 16; int Height = 16; >;
        texture2D C < string ResourceName = "shared.png"; int Width = 32; int Height = 16; >;
        technique Main { pass P {} }
    )");
    const auto name = mme::MmeWideToAnsi(path.c_str());
    WIN32_FILE_ATTRIBUTE_DATA info{};
    Check(GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info),
          "read effect file time");
    const auto stamp = (std::uint64_t(info.ftLastWriteTime.dwHighDateTime) << 32) |
                       info.ftLastWriteTime.dwLowDateTime;
    Check(mme::MmeEngineQueryFileStamp(name) == stamp, "full Windows last-write time");

    auto source = mme::MmeEngineLoadEffectFile(device, name);
    Check(source && source->sas && source->sas->resources.size() == 3, "file texture parameters");
    auto first = mme::MmeEngineCreateEffectInstance(device, source);
    auto clone = mme::MmeEngineCreateEffectInstance(device, source);
    Check(first && clone && first->effect != clone->effect, "independent effect instances");
    const auto& resources = first->sas->resources;
    auto* shared = resources[0].texture.get();
    Check(shared && shared == resources[1].texture.get() && shared != resources[2].texture.get() &&
              shared == clone->sas->resources[0].texture.get(), "typed texture cache and clone sharing");
    std::weak_ptr<IDirect3DBaseTexture9> previous = resources[0].texture;
    std::filesystem::last_write_time(image, std::filesystem::last_write_time(image) +
                                              std::chrono::seconds(2));
    auto changed = mme::MmeEngineCreateEffectInstance(device, source);
    Check(changed && changed->sas->resources[0].texture.get() != shared, "updated texture file");
    mme::MmeEngineClearCaches();
    auto fresh = mme::MmeEngineLoadEffectFile(device, name);
    Check(fresh && fresh->sas && fresh->sas->resources[0].texture != changed->sas->resources[0].texture,
          "reload all invalidates cached images");
    changed.reset();
    first.reset();
    source.reset();
    Check(!previous.expired(), "the clone still holds the old texture");
    clone.reset();
    Check(previous.expired(), "last user releases old texture");
}

// An effect without shaders needs only a device description and reference
// counting. Keep the D3DX compiler, parameter table and techniques real.
struct ScriptDevice : SnapshotDeviceFixture {
    ScriptDevice() : SnapshotDeviceFixture(nullptr) {}
    ~ScriptDevice() { mme::MmeEngineClearCaches(); }
    D3DMATRIX world{}, view{}, projection{};
    D3DLIGHT9 light{};
    HRESULT STDMETHODCALLTYPE GetTransform(D3DTRANSFORMSTATETYPE state, D3DMATRIX* matrix) override {
        switch (state) {
        case D3DTS_WORLD: *matrix = world; break;
        case D3DTS_VIEW: *matrix = view; break;
        case D3DTS_PROJECTION: *matrix = projection; break;
        default: return D3DERR_INVALIDCALL;
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetLight(DWORD index, D3DLIGHT9* value) override {
        if (index != 0)
            return D3DERR_INVALIDCALL;
        *value = light;
        return S_OK;
    }
    struct ClearCall {
        DWORD flags;
        D3DCOLOR color;
        float depth;
    };
    std::vector<ClearCall> clears;
    HRESULT STDMETHODCALLTYPE Clear(DWORD, const D3DRECT*, DWORD flags, D3DCOLOR color,
                                    float depth, DWORD) override {
        clears.push_back({flags, color, depth});
        return S_OK;
    }
    unsigned restoredTargets = 0;
    unsigned restoredViewports = 0;
    HRESULT STDMETHODCALLTYPE SetRenderTarget(DWORD slot, IDirect3DSurface9* target) override {
        if (slot == 1 && !target)
            ++restoredTargets;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetViewport(const D3DVIEWPORT9*) override {
        ++restoredViewports;
        return S_OK;
    }
    ULONG refs = 1;
    HRESULT STDMETHODCALLTYPE CreateVertexDeclaration(const D3DVERTEXELEMENT9*,
                                                       IDirect3DVertexDeclaration9**) override {
        return D3DERR_NOTAVAILABLE;
    }
    HRESULT STDMETHODCALLTYPE GetViewport(D3DVIEWPORT9* view) override {
        *view = {0, 0, 64, 64, 0, 1};
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override { return --refs; }
    HRESULT STDMETHODCALLTYPE GetDeviceCaps(D3DCAPS9* caps) override {
        *caps = {};
        caps->DeviceType = D3DDEVTYPE_HAL;
        caps->VertexShaderVersion = D3DVS_VERSION(3, 0);
        caps->PixelShaderVersion = D3DPS_VERSION(3, 0);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetCreationParameters(D3DDEVICE_CREATION_PARAMETERS* args) override {
        *args = {};
        args->DeviceType = D3DDEVTYPE_HAL;
        args->BehaviorFlags = D3DCREATE_SOFTWARE_VERTEXPROCESSING;
        return S_OK;
    }
};

void CheckMatrixBindings(ScriptDevice& device, mme::ModelData& model, mme::MaterialBinding& binding) {
    D3DXMATRIX frame, view, projection, local;
    D3DXMatrixRotationY(&frame, 0.37f);
    frame._41 = 3.25f;
    frame._43 = -1.8f;
    D3DXMatrixRotationX(&view, -0.28f);
    view._43 = 12.3f;
    D3DXMatrixPerspectiveFovLH(&projection, 0.59f, 1.6f, 0.1f, 700.0f);
    device.world = frame;
    device.view = view;
    device.projection = projection;
    device.light.Direction = {2, -3, 1};
    auto& scene = mme::g_sceneTransforms;
    scene.captureCamera(device);
    D3DXMatrixRotationZ(&scene.light.view, 0.43f);
    D3DXMatrixScaling(&scene.light.projection, 0.1f, 0.1f, 0.03f);
    D3DXMatrixMultiply(&scene.light.viewProjection, &scene.light.view, &scene.light.projection);

    D3DXMatrixRotationZ(&local, -0.78f);
    local._42 = 6.8f;
    auto& snap = model.snapshot();
    snap.model_world = local;
    auto* effect = binding.effect;
    D3DXMATRIX inverse, worldView, cameraVP, expected, alternate;
    D3DXMatrixInverse(&inverse, nullptr, &frame);
    D3DXMatrixMultiply(&worldView, &frame, &view);
    D3DXMatrixMultiply(&cameraVP, &worldView, &projection);

    // Effect draws supply their own light WVP, independent of the frame's light VP.
    D3DXMATRIX captured;
    D3DXMatrixTranslation(&captured, 8, -2, 5);
    snap.light_view_projection = captured;
    mme::MmeBindFrameParameters(&model, &binding, nullptr);
    mme::MmeBindModelParameters(&model, &binding, snap);
    const auto checkMatrix = [&](const char* name, const D3DXMATRIX& value) {
        D3DXMATRIX actual;
        Check(effect->GetMatrix(name, &actual) == S_OK &&
              std::memcmp(&actual, &value, sizeof value) == 0, name);
    };
    checkMatrix("CameraView", worldView);
    checkMatrix("CameraProj", projection);
    checkMatrix("VP", cameraVP);
    D3DXMatrixMultiply(&expected, &local, &cameraVP);
    D3DXMatrixMultiply(&alternate, &local, &worldView);
    D3DXMatrixMultiply(&alternate, &alternate, &projection);
    Check(std::memcmp(&expected, &alternate, sizeof expected) != 0,
          "Test inputs must distinguish the two WVP evaluation orders");
    checkMatrix("WVP", expected);
    D3DXMatrixMultiply(&expected, &local, &worldView);
    D3DXMatrixInverse(&expected, nullptr, &expected);
    D3DXMatrixTranspose(&expected, &expected);
    checkMatrix("Normal", expected);
    D3DXMatrixMultiply(&expected, &local, &scene.light.view);
    checkMatrix("LightWV", expected);
    checkMatrix("LightProj", scene.light.projection);
    checkMatrix("ShadowWVP", captured);
    D3DXVECTOR3 direction(2, -3, 1);
    D3DXVec3TransformNormal(&direction, &direction, &inverse);
    float position[4]{};
    Check(effect->GetFloatArray("LightPos", position, 4) == S_OK, "LightPos");
    Check(position[0] == -direction.x && position[1] == -direction.y &&
          position[2] == -direction.z && position[3] == 0, "Light position retains magnitude");
}

void CheckSemanticParameters(ScriptDevice* device, const std::filesystem::path& directory) {
    const auto path = directory / "parameters.fx";
    Write(path, R"fx(
        float4x4 CameraView : VIEW;
        float4x4 CameraProj : PROJECTION;
        float4x4 Normal : WORLDVIEWINVERSETRANSPOSE;
        float4x4 LightWV : WORLDVIEW < string Object = "Light"; >;
        float4x4 LightProj : PROJECTION < string Object = "Light"; >;
        float4 LightPos : POSITION < string Object = "Light"; >;
        float4x4 W : WORLD;
        float4x4 MatWorld;
        float4x4 matWorldViewProj;
        float4x4 matLightViewProj;
        float4 Place;
        float4 LightDir;
        float2 Pointer : MOUSEPOSITION;
        float4 TexCMul;
        float4 SphCMul;
        float4 TexCAdd;
        int VertexCount;
        float4x4 matRotate : VIEWPROJECTION;
        float4x4 Inv : WORLDINVERSETRANSPOSE;
        float4x4 VP : VIEWPROJECTION;
        float4x4 WVP : WORLDVIEWPROJECTION;
        float4x4 Shadow : VIEWPROJECTION < string Object = "Light"; >;
        float4x4 ShadowWVP : WORLDVIEWPROJECTION < string Object = "Light"; >;
        float3 Eye : POSITION < string Object = "Camera"; >;
        float4 Sun : DIFFUSE < string Object = "Light"; >;
        float4 Tint : MULTIPLYINGTEXTURE;
        float3 MaterialColor : DIFFUSE < string Object = "Geometry"; >;
        float4x4 Bone : CONTROLOBJECT < string name = "(self)"; string item = "hand"; >;
        float Morph : CONTROLOBJECT < string name = "(self)"; string item = "smile"; >;
        float T : TIME;
        float DT : ELAPSEDTIME;
        float T2 : TIME2;
        float Synced : TIME < bool SyncInEditMode = true; >;
        float RealDelta : ELAPSEDTIME2 < bool syncineditmode = false; >;
        float3 MissingObject : DIFFUSE = {0.2, 0.4, 0.6};
        float3 InvalidObject : POSITION < string Object = "Geometry"; > = {0.2, 0.4, 0.6};
        float DT2 : ELAPSEDTIME2;
        bool Visible : CONTROLOBJECT < string name = "(self)"; >;
        float3 Location : CONTROLOBJECT < string name = "(OffscreenOwner)"; >;
        float Scale : CONTROLOBJECT < string name = "(self)"; >;
        float4x4 ParentBone : CONTROLOBJECT <
            string name = "(AttachedModel)"; string item = "(AttachedBone)"; >;
        float Fallback : CONTROLOBJECT < string name = "missing.x"; >;
        technique Main { pass P {} }
    )fx");
    auto source = mme::MmeEngineLoadEffectFile(device, mme::MmeWideToAnsi(path.c_str()));
    Check(source && source->effect && source->sas, "compile semantic parameters");
    auto* effect = source->effect;
    mme::MaterialBinding binding;
    binding.effect = effect;
    binding.sas = source->sas;
    auto app = std::make_unique<mikudancestudio::MMDApp>();
    std::memset(&app->state, 0, sizeof app->state);
    mikudancestudio::g_Block = app.get();
    auto record = std::make_unique<mikudancestudio::mdl::ModelRecord>();
    mikudancestudio::mdl::BoneRecord bone{};
    mikudancestudio::mdl::MorphRecord morph{};
    mikudancestudio::mdl::ModelMaterialRecord material{};
    strcpy_s(bone.name, "hand");
    bone.position[0] = 3.0f;
    bone.matInit[0] = bone.matInit[5] = bone.matInit[10] = bone.matInit[15] = 1;
    bone.matInit[12] = 4.0f;
    strcpy_s(morph.name, "smile");
    morph.value = 0.375f;
    material.diffuse[1] = 0.625f;
    record->boneTable = &bone;
    record->morphs = &morph;
    record->materials = &material;
    record->boneCount = record->morphCount = record->materialCount = 1;
    record->loadComplete = 1;
    app->ModelSlot(2) = record.get();
    mme::ModelData model(nullptr, reinterpret_cast<uintptr_t>(record.get()), "model.pmx", 1, 0, nullptr);
    model.setPlan({0, 0});
    mme::ModelData owner(nullptr, 2, "owner.pmx", 1, 0, nullptr);
    auto& snap = model.snapshot();
    snap.draw_type = 2;
    snap.effect_file_used = 1;
    snap.subset_index = 0;
    snap.texture_multiply = {0.25f, 0.5f, 0.75f, 1.0f};
    D3DXMATRIX world, camera, projection, shadow, lightWorld;
    D3DXMatrixScaling(&world, 2, 4, 8);
    D3DXMatrixTranslation(&camera, -1, -2, -3);
    D3DXMatrixTranslation(&projection, 4, 5, 6);
    D3DXMatrixTranslation(&shadow, 7, 8, 9);
    D3DXMatrixTranslation(&lightWorld, 10, 11, 12);
    snap.model_world = world;
    snap.effect_world = lightWorld;
    snap.rotation = shadow;
    snap.light_view_projection = lightWorld;
    mme::g_sceneTransforms.camera.view = camera;
    mme::g_sceneTransforms.camera.viewProjection = projection;
    mme::g_sceneTransforms.light.viewProjection = shadow;
    mme::g_sceneTransforms.deviceLight.Diffuse = {0.5f, 0.25f, 0.0f, 0.125f};
    mme::g_sceneTransforms.world.inverse = mme::ObjectPlanState::Identity();
    mme::g_sceneTransforms.deviceLight.Direction = {0, -3, 0};
    mme::g_mouseX = 0.375f;
    mme::g_mouseY = -0.625f;
    auto matrix = [&](const char* name) {
        D3DXMATRIX result;
        Check(effect->GetMatrix(name, &result) == S_OK, name);
        return result;
    };
    auto advance = [&](DWORD tick, float cursor, bool edit, float time, float delta, float dt2) {
        mme::g_effectTime.advance(tick, cursor, edit);
        mme::MmeBindFrameParameters(&model, &binding, nullptr);
        mme::MmeBindModelParameters(&model, &binding, snap);
        mme::MmeBindPassParameters(&model, &binding, snap);
        Check(Read(effect, "T") == time && Read(effect, "DT") == delta &&
                  Read(effect, "T2") == cursor && Read(effect, "DT2") == dt2 &&
                  Read(effect, "Synced") == cursor && Read(effect, "RealDelta") == delta,
              "time semantics during editing, playback, seek and stop");
    };
    mme::g_effectTime = {};
    advance(0xfffffff0u, 2.0f, true, 0.0f, 1.0f / 30, 0.0f);
    advance(9, 3, true, 0.025f, 0.025f, 1);
    advance(109, 3, false, 3, 0.1f, 0);
    advance(200, 1, false, 1, -2, -2);
    advance(325, 1, true, 0, 0.125f, 0);
    D3DXMATRIX inverseTranspose;
    D3DXMatrixInverse(&inverseTranspose, nullptr, &world);
    D3DXMatrixTranspose(&inverseTranspose, &inverseTranspose);
    Check(matrix("MatWorld")._41 == 10 && matrix("matRotate")._41 == 4,
          "legacy names ignore case and explicit semantics have priority");
    Check(matrix("W")._22 == 4 && matrix("Inv")._33 == inverseTranspose._33 &&
              matrix("VP")._41 == 4 && matrix("WVP")._42 == 5 &&
              matrix("Shadow")._43 == 9 && matrix("ShadowWVP")._41 == 10,
          "camera and light matrix sources");
    float v[4]{};
    Check(matrix("matWorldViewProj")._42 == 5 && matrix("matLightViewProj")._41 == 10,
          "named transforms use camera composition and the captured light transform");
    int count = 0;
    Check(effect->GetInt("VertexCount", &count) == S_OK && count == -1,
          "missing vertex stream is reported as unknown");
    float eye[3]{};
    Check(effect->GetFloatArray("Eye", eye, 3) == S_OK &&
              effect->GetFloatArray("Place", v, 4) == S_OK &&
              v[0] == eye[0] && v[1] == eye[1] && v[2] == eye[2] && v[3] == 1,
          "Place uses the camera position");
    Check(effect->GetFloatArray("LightDir", v, 4) == S_OK &&
              std::abs(v[1] + 1.0f) < 1e-5f && v[3] == 0,
          "LightDir uses a normalized direction");
    Check(effect->GetFloatArray("TexCMul", v, 4) == S_OK && v[2] == 0.75f,
          "named texture modulation matches the semantic");
    mme::g_mouseX = 0.5f;
    mme::g_effectTime.time = 7;
    for (auto name : {"MissingObject", "InvalidObject"})
        Check(effect->GetFloatArray(name, v, 3) == S_OK && v[1] == 0.4f,
              "unsupported Object must preserve the original parameter");
    Check(source->sas->log.find("annotation 'Object' is not found") != std::string::npos &&
          source->sas->log.find("object type 'Geometry' is not supported") != std::string::npos,
          "missing and unsupported objects produce separate warnings");
    Check(effect->GetFloatArray("Eye", v, 3) == S_OK &&
              std::abs(v[0] - 1) < 1e-5f && std::abs(v[1] - 2) < 1e-5f &&
              std::abs(v[2] - 3) < 1e-5f,
          "camera position from inverse view");
    Check(effect->GetFloatArray("Sun", v, 4) == S_OK && v[0] == 0.5f && v[3] == 1,
          "light color forces opaque alpha");
    Check(effect->GetFloatArray("Tint", v, 4) == S_OK && v[2] == 0.75f,
          "per-material texture modulation");
    Check(effect->GetFloatArray("MaterialColor", v, 3) == S_OK && v[1] == 0.625f,
          "material color follows the current subset");
    const auto originalWorld = matrix("WVP");
    snap.texture_multiply.b = 0.125f;
    snap.model_world.m[3][0] += 5.0f;
    mme::MmeBindPassParameters(&model, &binding, snap);
    Check(effect->GetFloatArray("Tint", v, 4) == S_OK && v[2] == 0.125f &&
              matrix("WVP")._41 == originalWorld._41,
          "Pass parameters refresh material values without rebinding the model transform");
    snap.texture_multiply.b = 0.375f;
    mme::MmeBindModelParameters(&model, &binding, snap);
    Check(effect->GetFloatArray("Tint", v, 4) == S_OK && v[2] == 0.125f &&
              matrix("WVP")._41 == originalWorld._41 + 5.0f,
          "Model parameters refresh the transform independently from material values");
    Check(effect->GetFloatArray("Pointer", v, 2) == S_OK &&
              v[0] == 0.375f && v[1] == -0.625f && Read(effect, "T") == 0,
          "draw and material updates preserve the frame input");
    snap.effect_file_used = false;
    snap.texture_add = {1, 1, 1, 1};
    mme::MmeBindPassParameters(&model, &binding, snap);
    Check(effect->GetFloatArray("TexCMul", v, 4) == S_OK && v[0] == 1 && v[2] == 1 &&
          effect->GetFloatArray("TexCAdd", v, 4) == S_OK && v[0] == 0 && v[3] == 0,
          "fixed-function draws ignore the previous effect colors");
    snap.effect_file_used = true;
    snap.model_world = world;

    model.setPlan({0, 0, true, world});
    owner.setPlan({0, -1, true, shadow});
    mme::MmeBindFrameParameters(&model, &binding, &owner);
    Check(effect->GetFloatArray("Pointer", v, 2) == S_OK &&
              v[0] == 0.5f && Read(effect, "T") == 7,
          "frame parameters refresh the cached cursor and clock");
    BOOL visible = FALSE;
    Check(effect->GetBool("Visible", &visible) == S_OK && visible &&
              Read(effect, "Scale") == 2 && Read(effect, "Fallback") == 10,
          "control visibility, scale and missing accessory");
    Check(effect->GetFloatArray("Location", v, 3) == S_OK && v[0] == 7 && v[2] == 9,
          "offscreen owner translation");
    Check(matrix("Bone")._41 == 7 && Read(effect, "Morph") == 0.375f,
          "control items resolve bone transforms and morph weights");
    morph.value = 0.875f;
    model.setPlan({0, 0, false, world});
    mme::MmeBindFrameParameters(&model, &binding, nullptr);
    Check(Read(effect, "Morph") == 0.875f, "same binding reads the new morph value");
    Check(effect->GetBool("Visible", &visible) == S_OK && !visible &&
              effect->GetFloatArray("Location", v, 3) == S_OK && v[0] == 0 && v[2] == 0,
          "refresh visibility and clear a departed owner");

    mme::MmeContext context(nullptr);
    context.modelRegistry.emplace(model.objectId(), &model);
    mikudancestudio::mdl::AccessoryRecord accessory{};
    accessory.parentModel = 0;
    accessory.parentBone = 0;
    mme::ModelData child(nullptr, reinterpret_cast<uintptr_t>(&accessory), "prop.x", 0, 0, nullptr);
    mme::g_context = &context;
    mme::MmeBindFrameParameters(&child, &binding, nullptr);
    auto accessorySnapshot = snap;
    accessorySnapshot.draw_type = 1;
    mme::MmeBindPassParameters(&child, &binding, accessorySnapshot);
    Check(effect->GetFloatArray("SphCMul", v, 4) == S_OK && v[0] == 1 && v[3] == 1 &&
          effect->GetFloatArray("TexCAdd", v, 4) == S_OK && v[1] == 0 && v[3] == 0,
          "accessories also use neutral texture modulation with an effect");
    Check(matrix("ParentBone")._41 == 7, "attached model and bone resolve together");
    accessory.parentModel = -1;
    mme::MmeBindFrameParameters(&child, &binding, nullptr);
    Check(matrix("ParentBone")._41 == 0, "detach clears the previous bone transform");
    CheckMatrixBindings(*device, model, binding);
    mme::g_context = nullptr;
    mikudancestudio::g_Block = nullptr;
}

void CheckScriptAnnotations(ScriptDevice* device, const std::filesystem::path& directory) {
    const auto path = directory / "scripts.fx";
    Write(path, R"fx(
        int Index = 7;
        int Count = 0;
        float4 Tint = {0.5, 1.25, -1, 1};
        technique Default { pass A {} pass B < string Script=""; > {} }
        technique Empty < string Script=""; > { pass C {} }
        technique Explicit < string Script=
            "LoopEnd=;LoopGetIndex=Index;LoopByCount=Count;Pass=Skip;LoopEnd=;"
            "Draw=Geometry;Pass=Paint;Pass=Skip;"; > {
            pass Paint < string Script="LoopByCount=Count;ClearSetColor=Tint;Clear=Color;"
                                      "Draw=Buffer;Draw=Geometry;"; > {}
            pass Skip {}
        }
    )fx");
    auto entry = mme::MmeEngineLoadEffectFile(device, mme::MmeWideToAnsi(path.c_str()));
    Check(entry && entry->sas && entry->sas->techniques.size() == 3, "load script annotations");
    auto& sas = *entry->sas;
    const auto& techniques = sas.techniques;
    Check(!techniques[0].script && techniques[0].passes[1].script.has_value() &&
              techniques[0].passes[1].script->empty() && techniques[1].script.has_value() &&
              techniques[1].script->empty() && sas.drawsGeometry, "preserve explicit empty scripts");
    Check(sas.log.find("unsupported script command: Draw=Geometry  (technique: Explicit)") != std::string::npos &&
              sas.log.find("unsupported script command: LoopByCount=Count  (pass: Paint, technique: Explicit)") != std::string::npos,
          "warn on commands outside their scope");

    using Draw = mme::SasDraw;
    using Calls = std::vector<std::pair<Draw, int>>;
    Calls calls;
    mme::SasHostCallbacks host{};
    host.ctx = &calls;
    host.RunPass = [](void* ctx, mme::SasEffect*, Draw draw, int pass) -> HRESULT {
        static_cast<Calls*>(ctx)->emplace_back(draw, pass);
        return draw == Draw::Buffer ? S_FALSE : S_OK;
    };
    mme::SasSetHostCallbacks(host);
    mme::SasRunState implicit;
    Check(mme::SasRunTechnique(sas, techniques[0], device, implicit, mme::SasRunMode::ToExternal) == S_OK &&
              calls.empty() && !implicit.suspended, "defer implicit passes until the scene has rendered");
    Check(mme::SasRunTechnique(sas, techniques[0], device, implicit) == S_OK &&
              calls == Calls{{Draw::Geometry, 0}}, "only a pass without Script draws by default");
    mme::SasRunState empty;
    calls.clear();
    Check(mme::SasRunTechnique(sas, techniques[1], device, empty) == S_OK && calls.empty(),
          "an empty technique script suppresses the default pass walk");

    mme::SasRunState run;
    const auto before = sas.log.size();
    const auto failure = mme::SasRunTechnique(sas, techniques[2], device, run, mme::SasRunMode::ToExternal);
    int index = -1;
    Check(sas.effect->GetInt("Index", &index) == S_OK && index == 0 && run.loopStack.empty(),
          "LoopGetIndex outside a loop returns zero and a stray LoopEnd is harmless");
    Check(failure == S_FALSE && sas.runFailed && !run.suspended && calls == Calls{{Draw::Buffer, 0}} &&
              !device->clears.empty() && device->clears.back().color == 0xff7fff00, "stop both scripts on the first draw failure");
    Check(sas.log.substr(before) == sas.path +
              ":\nDirectX Error: Call successful, but returned FALSE [00000001]  (technique: Explicit, pass: Paint)\n",
          "report the failing draw once with its technique and pass");
    const auto after = sas.log.size();
    Check(mme::SasRunTechnique(sas, techniques[0], device, implicit) == S_OK &&
              calls.size() == 1 && sas.log.size() == after, "a disabled effect stays silent until reload");
    mme::SasSetHostCallbacks({});

    const auto invalid = directory / "invalid-script.fx";
    Write(invalid, R"fx(
        float4 Color;
        technique Bad < string Script="LoopGetIndex=Missing;Pass=Unknown;LoopByCount=Color;"; > {
            pass P < string Script="ClearSetDepth=Missing;bad syntax;ClearSetColor=Unreached;"; > {}
        }
    )fx");
    auto rejected = mme::MmeEngineLoadEffectFile(device, mme::MmeWideToAnsi(invalid.c_str()));
    Check(rejected && !rejected->sas, "a script error rejects the effect");
    const auto& log = rejected->errorText;
    Check(log.find("unknown parameter name: Missing  (technique: Bad)") != std::string::npos &&
              log.find("unknown pass name: Unknown") != std::string::npos &&
              log.find("type of loop count must be 'int' or 'bool': Color") != std::string::npos &&
              log.find("unknown parameter name: Missing  (pass: P, technique: Bad)") != std::string::npos &&
              log.find("script syntax error: bad syntax") != std::string::npos &&
              log.find("Unreached") == std::string::npos, "collect semantic errors up to the syntax error");
}

void CheckScriptPasses(ScriptDevice* device, const std::filesystem::path& directory) {
    const auto path = directory / "loops.fx";
    Write(path, R"(
        int OuterCount = 2;
        int InnerCount = 2;
        int OuterIndex = 0;
        int InnerIndex = 0;
        int Disabled = -1;
        technique Main { pass A {} pass B {} }
    )");
    auto source = mme::MmeEngineLoadEffectFile(device, mme::MmeWideToAnsi(path.c_str()));
    Check(source && source->sas && source->sas->techniques.size() == 1, "load loop effect");
    const auto name = mme::MmeWideToAnsi(path.c_str());
    Check(mme::MmeEngineLoadEffectFile(device, name) == source, "same file version reuses effect");
    const auto stamp = std::filesystem::last_write_time(path);
    std::filesystem::last_write_time(path, stamp + std::chrono::seconds(2));
    auto next = mme::MmeEngineLoadEffectFile(device, name);
    Check(next && next != source && next->effect && next->fileStamp != source->fileStamp,
          "a new assignment sees the updated file while the old effect is alive");
    mme::MmeEngineUnloadEffectFile(name, source);
    Check(mme::MmeEngineLoadEffectFile(device, name) == next,
          "retiring an older assignment preserves the new file version");
    auto* sas = source->sas;
    auto& tech = sas->techniques.front();
    Check(mme::SasCompileScript(*sas, tech, "Clear=Color;Clear=Depth;") &&
              tech.script->size() == 2 && tech.script->at(0).op == mme::SasOp::ClearColor &&
              tech.script->at(1).op == mme::SasOp::ClearDepth, "compile separate color and depth clears");
    mme::SasRunState clear;
    clear.clearColor = 0xff102030;
    clear.clearDepth = 0.25f;
    Check(mme::SasRunTechnique(*sas, tech, device, clear) == S_OK &&
              device->clears.size() == 2 && device->clears[0].flags == D3DCLEAR_TARGET &&
              device->clears[0].color == clear.clearColor && device->clears[0].depth == 1.0f &&
              device->clears[1].flags == (D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL) &&
              device->clears[1].color == 0 && device->clears[1].depth == clear.clearDepth,
          "each script clear submits only its own value");
    const char* script =
        "LoopByCount=Disabled;LoopByCount=InnerCount;Pass=A;LoopEnd=;LoopEnd=;"
        "LoopByCount=OuterCount;LoopGetIndex=OuterIndex;Pass=B;"
        "LoopByCount=InnerCount;LoopGetIndex=InnerIndex;ScriptExternal=Color;"
        "Pass=A;LoopEnd=;LoopEnd=;Pass=B;";
    Check(mme::SasCompileScript(*sas, tech, script) &&
              tech.script->at(2).handle == tech.passes[0].handle &&
              tech.script->at(7).handle == tech.passes[1].handle,
          "compile nested loops and named passes");

    std::vector<int> passes;
    mme::SasHostCallbacks host{};
    host.ctx = &passes;
    host.RunPass = [](void* ctx, mme::SasEffect*, mme::SasDraw, int pass) -> HRESULT {
        static_cast<std::vector<int>*>(ctx)->push_back(pass);
        return S_OK;
    };
    mme::SasSetHostCallbacks(host);
    mme::SasRunState state;
    Check(mme::SasRunTechnique(*sas, tech, device, state, mme::SasRunMode::ToExternal) == S_OK &&
              state.suspended && state.commandIndex == 11 &&
              state.loopStack.size() == 2 && passes == std::vector<int>{1},
          "skip disabled loop and suspend inside the inner loop");
    const auto hr = mme::SasRunTechnique(*sas, tech, device, state);
    mme::SasSetHostCallbacks({});
    Check(hr == S_OK && !state.suspended && state.loopStack.empty() &&
              state.commandIndex == tech.script->size() &&
              passes == std::vector<int>{1, 0, 0, 1, 0, 0, 1},
          "resume each named pass in loop order");
    int outer = -1, inner = -1;
    Check(sas->effect->GetInt("OuterIndex", &outer) == S_OK && outer == 1 &&
              sas->effect->GetInt("InnerIndex", &inner) == S_OK && inner == 1,
          "loop indices use the innermost active loop");

    passes.clear();
    mme::SasSetHostCallbacks(host);
    mme::SasRunState live;
    Check(mme::SasRunTechnique(*sas, tech, device, live, mme::SasRunMode::ToExternal) == S_OK &&
              live.suspended && live.loopStack.size() == 2, "pause with both counts captured");
    Check(sas->effect->SetInt("OuterCount", 0) == S_OK && sas->effect->SetInt("InnerCount", 1) == S_OK,
          "change the loop counts while the scene is drawn");
    const auto resumed = mme::SasRunTechnique(*sas, tech, device, live);
    mme::SasSetHostCallbacks({});
    Check(resumed == S_OK && live.loopStack.empty() && passes == std::vector<int>{1, 0, 0, 1, 0, 1},
          "active loops retain their counts and re-entered loops read the new value");
    Check(sas->effect->SetInt("OuterCount", 2) == S_OK, "restore the outer count before testing failure");

    passes.clear();
    host.RunPass = [](void* ctx, mme::SasEffect*, mme::SasDraw, int pass) -> HRESULT {
        static_cast<std::vector<int>*>(ctx)->push_back(pass);
        return E_FAIL;
    };
    mme::SasRunState failed;
    failed.saved.mask = mme::MmeTargetSet::all;
    failed.redirectedMask = mme::MmeTargetSet::colorBit(1);
    mme::SasSetHostCallbacks(host);
    const auto failure = mme::SasRunTechnique(*sas, tech, device, failed);
    mme::SasSetHostCallbacks({});
    Check(failure == E_FAIL && sas->runFailed && passes == std::vector<int>{1} &&
              sas->log.find("An undetermined error occurred [80004005]  (technique: Main, pass: B)") !=
                  std::string::npos &&
              !failed.suspended && !failed.redirectedMask && device->restoredTargets == 1 &&
              device->restoredViewports == 1,
          "failed pass stops dispatch and restores targets and viewport once");
}

void Exercise(IDirect3DDevice9* device) {
    Files files;
    const auto nonAscii = NonAsciiName();
    const auto originalDirectory = std::filesystem::current_path();
    CheckFileTextures(device, files.directory / "textures");
    for (const auto& folder : {std::wstring(L"ascii"), nonAscii}) {
        const auto directory = files.directory / folder;
        std::filesystem::create_directories(directory);
        Write(directory / "common.fxh", "#define INCLUDED_VALUE 42\n");
        for (const auto& name : {std::wstring(L"plain.fx"), nonAscii + L".fx"}) {
            const auto path = directory / name;
            Write(path, "#include \"common.fxh\"\n"
                        "#ifndef _INDEX\n#error missing original _INDEX macro\n#endif\n"
                        "float Marker = INCLUDED_VALUE;\n"
                        "#ifdef MME_MIPMAP\nfloat Mipmap = 1;\n#else\nfloat Mipmap = 0;\n#endif\n"
                        "technique Main { pass P {} }\n");
            Check(Representable(path.wstring()), "effect path roundtrips through original ACP");
            const auto ansi = mme::MmeWideToAnsi(path.c_str());
            for (unsigned char debug : {0, 1}) {
                for (unsigned char mipmap : {0, 1}) {
                    mme::MmeEngineClearCaches();
                    mme::g_debugMode = debug;
                    mme::g_engineMipFilterOk = mipmap;
                    auto loaded = mme::MmeEngineLoadEffectFile(device, ansi);
                    if (!loaded || !loaded->effect) {
                        std::fprintf(stderr, "ACP=%u debug=%u mipmap=%u: %s\n", GetACP(), debug,
                                     mipmap, loaded ? loaded->errorText.c_str() : "null entry");
                        Check(false, "load effect from representable non-ASCII paths");
                    }
                    Check(loaded->fileStamp != 0 && loaded->errorText.empty(),
                          "successful file gate and compile");
                    Check(Read(loaded->effect, "Marker") == 42 &&
                              Read(loaded->effect, "Mipmap") == mipmap,
                          "relative include and original macro definitions");
                    Check(mme::MmeEngineLoadEffectFile(device, ansi) == loaded,
                          "repeated load reuses the compiled source");
                    Check(std::filesystem::current_path() == originalDirectory,
                          "successful load restores working directory");
                }
            }
            mme::MmeEngineClearCaches();
            mme::g_debugMode = mme::g_engineMipFilterOk = 0;
            Write(path, "#include \"missing_include.fxh\"\ntechnique Main { pass P {} }\n");
            auto failure = mme::MmeEngineLoadEffectFile(device, ansi);
            Check(failure && !failure->effect && failure->fileStamp != 0 &&
                      failure->errorText.find("missing_include.fxh") != std::string::npos,
                  "include failure retains native compiler diagnostic");
            Check(std::filesystem::current_path() == originalDirectory,
                  "failed load restores working directory");
            mme::MmeEngineUnloadEffectFile(ansi, failure);
            Write(path, "float Marker = 7; technique Main { pass P {} }\n");
            auto retry = mme::MmeEngineLoadEffectFile(device, ansi);
            Check(retry && retry->effect && Read(retry->effect, "Marker") == 7,
                  "corrected effect loads after failed entry invalidation");
        }
    }
    const auto missing = mme::MmeWideToAnsi((files.directory / "missing.fx").c_str());
    auto entry = mme::MmeEngineLoadEffectFile(device, missing);
    Check(entry && !entry->effect && entry->fileStamp == 0 && entry->errorText.empty(),
          "missing files stop at the original ANSI file gate");
    // The original also rejects paths that the active ANSI code page cannot
    // represent; switching only the compiler to W must not bypass that gate.
    if (!Representable(L"\u65e5\u672c\u8a9e")) {
        const auto path = files.directory / L"\u65e5\u672c\u8a9e.fx";
        Write(path, "technique Main { pass P {} }\n");
        const auto ansi = mme::MmeWideToAnsi(path.c_str());
        auto rejected = mme::MmeEngineLoadEffectFile(device, ansi);
        Check(rejected && !rejected->effect && rejected->fileStamp == 0,
              "unrepresentable Japanese paths retain the original ACP limitation");
    }
    mme::MmeEngineClearCaches();
    std::printf("Effect paths: ACP=%u, 16 loads, 4 include failures and retries passed\n",
                GetACP());
}
} // namespace

int main(int argc, char** argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    try {
        if (argc == 2 && std::strcmp(argv[1], "--compiler") == 0) {
            CompilePaths();
            Files files;
            std::filesystem::create_directories(files.directory);
            ScriptDevice device;
            CheckScriptPasses(&device, files.directory);
            CheckScriptAnnotations(&device, files.directory);
            CheckSemanticParameters(&device, files.directory);
            mme::MmeEngineClearCaches();
            Check(device.refs == 1, "script effect releases its device");
            return 0;
        }
        Window window;
        Com<IDirect3D9> d3d;
        d3d.p = Direct3DCreate9(D3D_SDK_VERSION);
        if (!window.handle || !d3d.p)
            return 77;
        D3DPRESENT_PARAMETERS pp{};
        pp.Windowed = TRUE;
        pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
        pp.hDeviceWindow = window.handle;
        pp.BackBufferWidth = pp.BackBufferHeight = 64;
        pp.BackBufferFormat = D3DFMT_A8R8G8B8;
        Com<IDirect3DDevice9> device;
        // The full SAS loader needs HAL capabilities, unlike the raw compile
        // probe; do not substitute NULLREF and claim an equivalent result.
        const HRESULT result = d3d.p->CreateDevice(
            0, D3DDEVTYPE_HAL, window.handle, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &device.p);
        if (FAILED(result)) {
            std::printf("SKIP: HAL device unavailable (%08lx)\n", result);
            return 77;
        }
        Runtime runtime(device.p);
        Exercise(device.p);
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "Effect paths: %s\n", error.what());
        return 1;
    }
}
