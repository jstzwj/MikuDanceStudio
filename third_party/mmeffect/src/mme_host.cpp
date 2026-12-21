// Device callbacks shared by the renderer and the embedded effect engine.
#include "mme_host_api.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <wrl/client.h>

#include "mmhack_state.h"
#include "mme_abi.h"
#include "mmeffect/mme_ui.h"
#include "mmeffect/mme_util.h"
#include "mmeffect/mme_context.h"
#include "mmeffect/model_data.h"
#include "mmeffect/device_initialization.h"
#include "mmeffect/host_object_cache.h"
#include "mikudancestudio/model_layout.hpp"
#include "mikudancestudio/accessory_layout.hpp"

extern "C" void __cdecl MmeHostInitializeRuntime(HINSTANCE instance) {
    mme::MmeUiInitializeRuntime(instance);
}

extern "C" void __cdecl MmeHostShutdownRuntime() {
    mme::MmeUiShutdownRuntime();
}

namespace {

using Microsoft::WRL::ComPtr;
using mme::HostObjectKind;
using PathProvider = const wchar_t* (__cdecl*)(int);

struct MmeHostDeviceState {
    mme::DeviceInitialization initialization;
    IDirect3DSurface9* trackedRT = nullptr; // Borrowed identity of the main target.
    bool endSceneFired = false;
};

MmeHostDeviceState g_host;
PathProvider g_modelPath = nullptr;
PathProvider g_accessoryPath = nullptr;

std::vector<mme::HostObjectSource> SceneObjects()
{
    const int models = ExpGetPmdNum();
    const int accessories = ExpGetAcsNum();
    std::vector<mme::HostObjectSource> objects;
    objects.reserve(models + accessories);
    for (int i = 0; i < models; ++i) {
        auto* model = static_cast<mikudancestudio::mdl::ModelRecord*>(ExpGetPmdID(i));
        if (model)
            objects.push_back({reinterpret_cast<uintptr_t>(model), HostObjectKind::Model,
                               i, model->indexBuffer});
    }
    for (int i = 0; i < accessories; ++i) {
        auto* accessory = static_cast<mikudancestudio::mdl::AccessoryRecord*>(ExpGetAcsID(i));
        if (accessory)
            objects.push_back({reinterpret_cast<uintptr_t>(accessory), HostObjectKind::Accessory,
                               i, accessory->mesh});
    }
    return objects;
}

void RegisterObject(IDirect3DDevice9* device, mme::HostObject& object, int index)
{
    const bool model = object.kind == HostObjectKind::Model;
    const auto path = model ? g_modelPath : g_accessoryPath;
    const wchar_t* widePath = path ? path(index) : nullptr;
    // Keep the original path for file access and UI, even for non-SJIS names.
    if (widePath)
        object.filename = mme::MmeWideToAnsi(widePath);
    else if (const char* name = model ? ExpGetPmdFilename(index) : ExpGetAcsFilename(index))
        object.filename = name;

    const int count = model ? ExpGetPmdMatNum(index) : ExpGetAcsMatNum(index);
    if (model && widePath)
        MmhMaterialTableLoadFromFile(widePath, &object.materials);
    OnCreateModel(device, object.id, object.filename.c_str(), model, count, nullptr, nullptr);
    if (auto* context = mme::MmeGetContext(); widePath && context) {
        if (auto* entry = context->findModel(object.id))
            entry->setDisplayFilename(widePath);
    }
}

IDirect3DSurface9* CurrentRenderTarget(IDirect3DDevice9& device)
{
    ComPtr<IDirect3DSurface9> target;
    device.GetRenderTarget(0, &target);
    return target.Get();
}

void SyncSceneObjects(IDirect3DDevice9* device)
{
    g_mmh.objects.synchronize(SceneObjects(),
        [device](mme::HostObjectId id) { OnDeleteModel(device, id); },
        [device](mme::HostObject& object, int index) { RegisterObject(device, object, index); },
        [](const mme::HostObjectSource& source) {
            return source.kind == HostObjectKind::Model
                ? ExpGetPmdOrder(source.index) : ExpGetAcsOrder(source.index);
        });
}

} // namespace

void __cdecl MmeHostSetPathProviders(const wchar_t* (__cdecl* model_path)(int),
                                     const wchar_t* (__cdecl* acs_path)(int))
{
    g_modelPath = model_path;
    g_accessoryPath = acs_path;
}

void __cdecl MmeHostSetMainWindow(HWND window)
{
    g_mmh.mainWindow = window;
    if (g_mmh.presentWindow == nullptr)
        g_mmh.presentWindow = window;

    // [Original MMHack DllMain] Enable debug mode if MMEffect.debug exists in the EXE directory
    // (the x64 original checks beside MMHack.dll, which shares the host EXE directory).
    // Probe only once (the host bridge may call this function repeatedly during per-frame refresh).
    static bool debugProbed = false;
    if (!debugProbed) {
        debugProbed = true;
        if (!g_mmh.debugMode) {
            char modulePath[MAX_PATH];
            if (GetModuleFileNameA(nullptr, modulePath, MAX_PATH) > 0) {
                char* slash = strrchr(modulePath, '\\');
                std::string debugFile =
                    (slash != nullptr)
                        ? std::string(modulePath, slash - modulePath + 1) +
                              "MMEffect.debug"
                        : std::string("MMEffect.debug");
                FILE* fp = nullptr;
                if (fopen_s(&fp, debugFile.c_str(), "rb") == 0 && fp != nullptr) {
                    g_mmh.debugMode = true;
                    fclose(fp);
                }
            }
        }
    }
}

void __cdecl MmeHostSetStandardEffect(void* effect)
{
    if (!effect || g_mmh.currentEffect)
        return;
    auto* fx = static_cast<ID3DXEffect*>(effect);
    g_mmh.techniques.clear();
    for (const auto& technique : g_tecTable) {
        if (const auto handle = fx->GetTechniqueByName(technique.name))
            g_mmh.techniques[handle] = &technique;
    }
    g_mmh.currentEffect = fx;
}

void __cdecl MmeHostSetDrawnWindow(HWND window)
{
    g_mmh.presentWindow = window;
}

void __cdecl MmeHostNotifyPmmLoaded(const wchar_t* path)
{
    if (path == nullptr || path[0] == L'\0')
        return;
    g_mmh.loadedPMMFile = path;
    g_mmh.loadedPmmFlag = true;
}

void __cdecl MmeHostNotifyPmmSaved(const wchar_t* path)
{
    if (path == nullptr || path[0] == L'\0')
        return;
    g_mmh.savedPmmList.push_back(path);
}

void __cdecl MmeHostRecordTextureFile(const wchar_t* path, IDirect3DBaseTexture9* texture,
                                     IDirect3DTexture9* const* toonSlots)
{
    if (path && *path)
        MmhRecordTextureFile(path, texture, toonSlots);
}

int __cdecl MmeHostEffectsActive(void)
{
    return (g_host.initialization.IsReady() && !g_mmh.effectsDisabled) ? 1 : 0;
}

// ---------------------------------------------------------------------------
// Per-frame interception points
// ---------------------------------------------------------------------------

// [0x180003a20] Device Clear slot 43.
HRESULT __cdecl MmeHostClear(IDirect3DDevice9* device, unsigned long rect_count,
                               const D3DRECT* rects, unsigned long flags,
                               D3DCOLOR color, float z, unsigned long stencil)
{
    auto* surf = CurrentRenderTarget(*device);
    if (g_host.trackedRT == nullptr || !g_host.initialization.IsReady() ||
        g_mmh.effectsDisabled) {
        return device->Clear(rect_count, rects, flags, color, z, stencil);
    }
    int mainTarget = 0;
    if (surf == g_host.trackedRT && (flags & D3DCLEAR_TARGET) != 0) {
        g_mmh.clearColor = color;                // DAT_18006ccc4
        mainTarget = 1;
    }
    // Both native wrappers return the callback HRESULT unchanged (x64
    // 0x180003A20, x86 0x10003850), including device-loss failures.
    return OnClear(device, rect_count, rects, flags, color, z, stencil, mainTarget);
}

HRESULT __cdecl MmeHostBeginScene(IDirect3DDevice9* device, int not_edit_mode)
{
    g_host.endSceneFired = false;
    g_mmh.notEditMode = not_edit_mode;
    g_mmh.frameTime = ExpGetFrameTime();

    if (!g_host.initialization.EnsureReady(
        [device] { return Initialize(device); },
        [] {
            const char* msg = (g_mmh.currentEffect != nullptr)
                ? "Initialize Error"
                : "Initialize Error: failed to load default effect file. "
                  "Please check video card capability.";
            MessageBoxA(g_mmh.mainWindow, msg, "MikuMikuEffect", MB_ICONERROR);
            g_mmh.effectsDisabled = true;
        }))
        return S_OK; // Original failure returns 0 without real BeginScene.

    const HRESULT result = device->BeginScene();
    if (result != S_OK)
        return result;

    SyncSceneObjects(device);
    g_mmh.world.capture(*device);
    g_host.trackedRT = CurrentRenderTarget(*device);

    g_mmh.draw.subset = -1;
    g_mmh.draw.order = 0;
    OnBeginScene(device);
    return S_OK;
}

// [0x180003b50/0x180003bd0/0x180003c50] Slots 34/30/32: reading the tracked render target before EndScene
// triggers OnEndScene once, early (back-buffer capture/AVI sampling path).
void __cdecl MmeHostPreRenderTargetCopy(IDirect3DDevice9* device,
                                        IDirect3DSurface9* source)
{
    if (device == nullptr || source == nullptr)
        return;
    // MMHack's copy interceptors only fire when the copy reads the render
    // target captured at BeginScene (wrapper+0x20).
    if (!g_host.endSceneFired && source == g_host.trackedRT) {
        OnEndScene(device);
        g_host.endSceneFired = true;
    }
}

// [0x180003cb0] Device EndScene slot 42.
HRESULT __cdecl MmeHostEndScene(IDirect3DDevice9* device)
{
    if (!g_host.endSceneFired) {
        OnEndScene(device);
        g_host.endSceneFired = true;
    }
    return device->EndScene();
}

// ---------------------------------------------------------------------------
// Draw interception points
// ---------------------------------------------------------------------------

namespace {

IDirect3DBaseTexture9* BoundTexture(IDirect3DDevice9& device, DWORD stage)
{
    ComPtr<IDirect3DBaseTexture9> texture;
    device.GetTexture(stage, &texture);
    return texture.Get();
}

MmhDrawTextures FixedFunctionTextures(IDirect3DDevice9& device, bool model)
{
    MmhDrawTextures textures;
    textures.diffuse = !model;
    // Stage zero is reserved for toon shading on PMD/PMX meshes.
    for (DWORD stage = model ? 1 : 0; stage < 3; ++stage) {
        DWORD operation = D3DTOP_DISABLE;
        device.GetTextureStageState(stage, D3DTSS_COLOROP, &operation);
        if (operation == D3DTOP_DISABLE)
            break;
        auto* texture = BoundTexture(device, stage);
        if (!texture)
            continue;

        DWORD transform = 0;
        device.GetTextureStageState(stage, D3DTSS_TEXTURETRANSFORMFLAGS, &transform);
        if (transform != D3DTTFF_COUNT2) {
            textures.base = texture;
            continue;
        }
        textures.sphere = texture;
        DWORD coordinates = 0;
        device.GetTextureStageState(stage, D3DTSS_TEXCOORDINDEX, &coordinates);
        // A subtexture on any active stage takes priority, even when a
        // later stage supplies the sphere texture.
        if (coordinates != D3DTSS_TCI_CAMERASPACENORMAL)
            textures.mode = MMH_SPHERE_SUBTEXTURE;
        else if (textures.mode != MMH_SPHERE_SUBTEXTURE)
            textures.mode = operation == D3DTOP_ADD ? MMH_SPHERE_ADD : MMH_SPHERE_MULTIPLY;
    }
    return textures;
}

MmhDrawTextures EffectTextures(IDirect3DDevice9& device, ID3DXEffect& effect)
{
    MmhDrawTextures textures;
    textures.effectFile = true;
    const auto it = g_mmh.techniques.find(effect.GetCurrentTechnique());
    if (it != g_mmh.techniques.end()) {
        const auto& technique = *it->second;
        textures.diffuse = technique.diffuse;
        if (technique.base)
            textures.base = BoundTexture(device, 1);
        if (technique.sphere != SphereSampler::None) {
            textures.sphere = BoundTexture(device, technique.base ? 2 : 1);
            textures.mode = technique.sphere == SphereSampler::Subtexture
                ? MMH_SPHERE_SUBTEXTURE : MMH_SPHERE_MULTIPLY;
        }
    }
    BOOL additive = FALSE;
    effect.GetBool("spadd", &additive);
    if (textures.mode == MMH_SPHERE_MULTIPLY && additive)
        textures.mode = MMH_SPHERE_ADD;
    return textures;
}

MmhDrawTextures CaptureTextures(IDirect3DDevice9& device)
{
    ComPtr<IDirect3DVertexShader9> shader;
    device.GetVertexShader(&shader);
    if (!shader)
        return FixedFunctionTextures(device, g_mmh.draw.isModel());
    return g_mmh.currentEffect ? EffectTextures(device, *g_mmh.currentEffect) : MmhDrawTextures{};
}

void SelectDrawObject(int order)
{
    auto& draw = g_mmh.draw;
    if (!order || draw.order != order) {
        const auto* object = order ? g_mmh.objects.atOrder(order) : nullptr;
        if (!object) {
            draw = {};
            return;
        }
        draw.order = order;
        draw.id = object->id;
        draw.kind = object->kind;
    }
    draw.subset = ExpGetCurrentMaterial();
    draw.pass = ExpGetCurrentTechnic();
}

}  // namespace

// While effects are active the engine reissues the draw.
HRESULT __cdecl MmeHostDrawPrimitive(IDirect3DDevice9* device,
                                       D3DPRIMITIVETYPE type,
                                       unsigned int start_vertex,
                                       unsigned int primitive_count)
{
    if (g_mmh.effectsDisabled || g_host.endSceneFired) {
        return device->DrawPrimitive(type, start_vertex, primitive_count);
    }
    g_mmh.draw = {};
    g_mmh.textures.effectFile = false;
    OnDrawPrimitive(device, type, start_vertex, primitive_count);
    return 0;
}

HRESULT __cdecl MmeHostDrawIndexedPrimitive(IDirect3DDevice9* device,
                                              D3DPRIMITIVETYPE type,
                                              int base_vertex_index,
                                              unsigned int min_vertex_index,
                                              unsigned int vertex_count,
                                              unsigned int start_index,
                                              unsigned int primitive_count)
{
    if (g_mmh.effectsDisabled || g_host.endSceneFired) {
        return device->DrawIndexedPrimitive(type, base_vertex_index, min_vertex_index,
                                            vertex_count, start_index, primitive_count);
    }

    SelectDrawObject(ExpGetCurrentObject());
    DWORD blend = 0;
    device->GetRenderState(D3DRS_DESTBLEND, &blend);
    g_mmh.blendMode = blend == D3DBLEND_ONE;
    g_mmh.textures = CaptureTextures(*device);

    OnDrawIndexedPrimitive(device, type, base_vertex_index, min_vertex_index,
                           vertex_count, start_index, primitive_count);
    return 0;
}

// ---------------------------------------------------------------------------
// Device lifecycle
// ---------------------------------------------------------------------------
void __cdecl MmeHostOnLostDevice(IDirect3DDevice9* device)
{
    if (!g_host.initialization.IsReady())
        return;
    OnLostDevice(device);
}

void __cdecl MmeHostOnResetDevice(IDirect3DDevice9* device)
{
    if (!g_host.initialization.IsReady())
        return;
    OnResetDevice(device);
}

void __cdecl MmeHostDestroyDevice(IDirect3DDevice9* device)
{
    // Cleanup may still read model filenames and materials, even after a failed Initialize.
    Cleanup(device);
    g_mmh.objects.clear();
    g_mmh.draw = {};
    g_mmh.textures = {};
    g_mmh.texCache.clear();
    g_mmh.techniques.clear();
    g_mmh.currentEffect = nullptr;
    g_mmh.mainWindow = nullptr;
    g_mmh.presentWindow = nullptr;
    g_mmh.effectsDisabled = false;
    g_mmh.blendMode = 0;
    g_mmh.zbufferUsed = false;
    g_mmh.clearColor = 0;
    g_host.initialization.Reset();
    g_host.endSceneFired = false;
    g_host.trackedRT = nullptr;
}
