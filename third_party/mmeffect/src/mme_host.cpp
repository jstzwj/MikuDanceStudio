// mme_host.cpp - MmeHost* integration layer: rehost the original MMHack.dll device interception logic
// without hooks.
//
// The original intercepts MMD device calls through a d3d9.dll proxy + IAT/vtable wrappers. This file ports
// each interception point's logic ([0x180002de0] BeginScene state machine, [0x180003cb0] EndScene,
// [0x180003a20] Clear、[0x180002780] DrawPrimitive、[0x1800027f0]
// DrawIndexedPrimitive, [FUN_180001db0] device destruction, plus hook-side standard-effect registration,
// PMM tracking and texture records) unchanged into exports the host can call directly. State capture still uses
// device-state inspection + Exp* host queries, matching the original.
#include "mme_host_api.h"

#include <cstdio>
#include <cstring>
#include <list>
#include <map>
#include <string>
#include <unordered_map>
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

// Internal direct access from src/exports/effect_api.cpp (not exported, C linkage): original model/accessory
// wide-character paths (model+0x24BC / acc+0x29C, the paths used by D3DXLoadMeshFromXW).
// Original MMHack preserves these wide paths throughout: hook [0x1800043b0] registers them unchanged in
// ObjData+0x30 (wstring, copied directly by sub_18000f150); [sub_18000f340] reads them and passes them to
// [FUN_18000e020] (wfopen_s parses materials/toon files without an ANSI round trip). The embedded version also accesses them
// directly: round-tripping ExpGetPmdFilename's wide->SJIS output back through CP_ACP loses non-SJIS characters
// and corrupts material/toon parsing. MMEffect.dll cannot resolve non-exported symbols through the EXE's import
// library, so the host bridge injects function pointers with MmeHostSetPathProviders (equivalent to the original
// in-process direct connection between MMHack and the EXE).
static const wchar_t* (__cdecl* g_mmdModelPathW)(int) = nullptr;
static const wchar_t* (__cdecl* g_mmdAcsPathW)(int) = nullptr;

namespace {

// Original MyDirect3DDevice9 wrapper's own fields (+0x1c/+0x20/+0x28/+0x2c and three object-cache
// maps); this project shares the original's single-device assumption.
struct MmeHostDeviceState {
    mme::DeviceInitialization initialization;     // Wrapper +0x1c lifecycle
    IDirect3DSurface9* trackedRT = nullptr;       // Wrapper +0x20 (borrowed pointer)
    int currentObject = 0;                        // Wrapper +0x28
    int endSceneFired = 0;                        // Wrapper +0x2c
    std::list<MmhCachedObject*> objectList;       // Wrapper +0x58 node table
    std::unordered_map<unsigned long long, MmhCachedObject*> objectById;   // +0x30
    std::map<int, MmhCachedObject*> objectByOrder;                          // +0x60
};

MmeHostDeviceState g_host;

// [FUN_180002de0 creation path, lines 4936-4943] Per-object data for newly detected objects. Materials are
// parsed directly from the model file by FUN_18000e020 (embedded PMX names / PMD "<model>.txt" lines and
// toon references). Accessories retain empty tables: GetMaterialName [0x180001130] serves only
// objects with isPmd == 1.
void MmhPopulateObjectData(unsigned long long id, bool isPmd, int hostIndex,
                           const wchar_t* modelPath)
{
    (void)hostIndex;
    MmhObjData& d = g_mmh.objData[id];
    d.id = id;
    d.isPmd = isPmd;
    // Wide-character model path (original: ObjData+0x30 wstring, read by FUN_18000f340 and passed to
    // FUN_18000e020): obtain the host's original wide path directly, without a narrow-character round trip.
    d.modelName = (modelPath != nullptr) ? modelPath : L"";
    d.mats.clear();
    if (isPmd) {
        // [FUN_18000e020] The original calls this before OnCreateModel, passing &ObjData.materials
        // as the output.
        MmhMaterialTableLoadFromFile(d.modelName.c_str(), &d.mats);
    }
}

}  // namespace

// ---------------------------------------------------------------------------
// Window / standard effect / file notifications (original hook-side recording paths)
// ---------------------------------------------------------------------------
void __cdecl MmeHostSetPathProviders(const wchar_t* (__cdecl* model_path)(int),
                                     const wchar_t* (__cdecl* acs_path)(int))
{
    g_mmdModelPathW = model_path;
    g_mmdAcsPathW = acs_path;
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
    IDirect3DSurface9* surf = nullptr;
    device->GetRenderTarget(0, &surf);
    if (surf != nullptr)
        surf->Release();                         // Borrowed only for comparison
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

// [0x180002de0] Device BeginScene slot 41 - frame-start state machine.
HRESULT __cdecl MmeHostBeginScene(IDirect3DDevice9* device, int not_edit_mode)
{
    g_host.endSceneFired = 0;                    // +0x2c = 0
    g_mmh.notEditMode = not_edit_mode;           // DAT_18006e796 (semantics supplied by host,
                                                 // replacing MmhProbeEditMode's
                                                 // 0x13D/0x1A1 control probing)
    g_mmh.frameTime = ExpGetFrameTime();         // DAT_18006e79c

    // Lazy MMEffect initialization: the first BeginScene calls Initialize.
    if (!g_host.initialization.EnsureReady(
        [device] { return Initialize(device); },
        [] {
            const char* msg = (g_mmh.currentEffect != nullptr)
                ? "Initialize Error"
                : "Initialize Error: failed to load default effect file. "
                  "Please check video card capability.";
            MessageBoxA(g_mmh.mainWindow, msg, "MikuMikuEffect", MB_ICONERROR);
            g_mmh.effectsDisabled = 1;           // DAT_18006e794
        }))
        return S_OK; // Original failure returns 0 without real BeginScene.

    HRESULT hr = device->BeginScene();           // Real slot 41 (+0x148)
    if (hr != 0)
        return hr;

    // Keep an owned geometry reference in each cache record so an unloaded
    // resource's address cannot be reused while that record still exists.
    int pmdNum = ExpGetPmdNum();
    int acsNum = ExpGetAcsNum();
    std::map<unsigned long long, IUnknown*> liveGeometry;
    for (int i = 0; i < pmdNum; i++) {
        auto* model = static_cast<mikudancestudio::mdl::ModelRecord*>(ExpGetPmdID(i));
        liveGeometry[(unsigned long long)(uintptr_t)model] =
            model ? static_cast<IUnknown*>(model->vertexBuffer) : nullptr;
    }
    for (int i = 0; i < acsNum; i++) {
        auto* accessory = static_cast<mikudancestudio::mdl::AccessoryRecord*>(ExpGetAcsID(i));
        liveGeometry[(unsigned long long)(uintptr_t)accessory] =
            accessory ? static_cast<IUnknown*>(accessory->mesh) : nullptr;
    }

    // Original MMHack RVA 0x31B3..0x31E1 also checks geometry lifetime: a PMM
    // reload may replace a model/accessory at the same address between frames.
    // MMHack probes its wrapper's reference count; we compare the current
    // geometry directly because unwrapped D3D resources may also be retained
    // by the device's previous stream binding or a captured state block.
    mme::RemoveStaleHostObjects(g_host.objectList, g_host.objectById,
        liveGeometry, [](MmhCachedObject* obj, IUnknown* geometry) {
            return obj->geometryRef == geometry;
        }, [device](MmhCachedObject* obj) {
            OnDeleteModel(device, obj->id);
            if (obj->geometryRef != nullptr)
                obj->geometryRef->Release();
            g_mmh.objData.erase(obj->id);
            delete obj;
        });

    // --- Stage 3: cache new objects (OnCreateModel) ----------------------------------------------
    for (int i = 0; i < pmdNum; i++) {
        unsigned long long id = (unsigned long long)(uintptr_t)ExpGetPmdID(i);
        if (g_host.objectById.find(id) != g_host.objectById.end())
            continue;
        MmhCachedObject* obj = new MmhCachedObject();
        obj->id = id;
        obj->isPmd = 1;
        // Original RVA 0x35C0/0x35D7 captures the first registered geometry
        // wrapper in the host record and retains it until deletion.
        obj->geometryRef = liveGeometry.at(id);
        if (obj->geometryRef)
            obj->geometryRef->AddRef();
        // The embedded engine uses the Windows ANSI code page for paths,
        // not the exported API's fixed-size Shift-JIS buffer. Convert directly
        // from the loaded wide path so non-SJIS names cannot become empty.
        const wchar_t* widePath = g_mmdModelPathW ? g_mmdModelPathW(i) : nullptr;
        if (widePath) {
            obj->fileName = mme::MmeWideToAnsi(widePath);
        } else {
            const char* fname = ExpGetPmdFilename(i);
            if (fname) obj->fileName = fname;
        }
        MmhPopulateObjectData(id, true, i,
                              (g_mmdModelPathW != nullptr) ? g_mmdModelPathW(i) : nullptr);
        obj->data = MmhGetObjectData(id);
        g_host.objectList.push_back(obj);
        g_host.objectById[id] = obj;
        OnCreateModel(device, id, obj->fileName.c_str(), obj->isPmd,
                      (unsigned int)ExpGetPmdMatNum(i), nullptr, nullptr);
        if (widePath) {
            if (auto* model = mme::MmeFindOrCreateModelEntry(id))
                model->setDisplayFilename(widePath);
        }
    }
    for (int i = 0; i < acsNum; i++) {
        unsigned long long id = (unsigned long long)(uintptr_t)ExpGetAcsID(i);
        if (g_host.objectById.find(id) != g_host.objectById.end())
            continue;
        MmhCachedObject* obj = new MmhCachedObject();
        obj->id = id;
        obj->isPmd = 0;
        // Accessory counterpart: original RVA 0x377D/0x3795.
        obj->geometryRef = liveGeometry.at(id);
        if (obj->geometryRef)
            obj->geometryRef->AddRef();
        // The embedded engine uses the Windows ANSI code page for paths,
        // not the exported API's fixed-size Shift-JIS buffer. Convert directly
        // from the loaded wide path so non-SJIS names cannot become empty.
        const wchar_t* widePath = g_mmdAcsPathW ? g_mmdAcsPathW(i) : nullptr;
        if (widePath) {
            obj->fileName = mme::MmeWideToAnsi(widePath);
        } else {
            const char* fname = ExpGetAcsFilename(i);
            if (fname) obj->fileName = fname;
        }
        MmhPopulateObjectData(id, false, i,
                              (g_mmdAcsPathW != nullptr) ? g_mmdAcsPathW(i) : nullptr);
        obj->data = MmhGetObjectData(id);
        g_host.objectList.push_back(obj);
        g_host.objectById[id] = obj;
        OnCreateModel(device, id, obj->fileName.c_str(), obj->isPmd,
                      (unsigned int)ExpGetAcsMatNum(i), nullptr, nullptr);
        if (widePath) {
            if (auto* model = mme::MmeFindOrCreateModelEntry(id))
                model->setDisplayFilename(widePath);
        }
    }

    // --- Stage 4: rebuild the draw-order map ----------------------------------------------------
    g_host.objectByOrder.clear();
    for (int i = 0; i < pmdNum; i++) {
        unsigned long long id = (unsigned long long)(uintptr_t)ExpGetPmdID(i);
        std::unordered_map<unsigned long long, MmhCachedObject*>::iterator f =
            g_host.objectById.find(id);
        if (f != g_host.objectById.end())
            g_host.objectByOrder[ExpGetPmdOrder(i)] = f->second;
    }
    for (int i = 0; i < acsNum; i++) {
        unsigned long long id = (unsigned long long)(uintptr_t)ExpGetAcsID(i);
        std::unordered_map<unsigned long long, MmhCachedObject*>::iterator f =
            g_host.objectById.find(id);
        if (f != g_host.objectById.end())
            g_host.objectByOrder[ExpGetAcsOrder(i)] = f->second;
    }

    // World matrix and inverse (used for lighting matrix calculations)
    device->GetTransform(D3DTS_WORLDMATRIX(0), &g_mmh.worldMatrix);
    D3DXMatrixInverse(reinterpret_cast<D3DXMATRIX*>(&g_mmh.worldInverse), nullptr,
                      reinterpret_cast<const D3DXMATRIX*>(&g_mmh.worldMatrix));

    // Track the current render target (borrowed; not released on destruction, matching the original).
    g_host.trackedRT = nullptr;                  // +0x20 = 0
    device->GetRenderTarget(0, &g_host.trackedRT);
    if (g_host.trackedRT != nullptr)
        g_host.trackedRT->Release();

    g_mmh.currentSubsetIndex = -1;               // DAT_18006ccc0 = -1
    g_host.currentObject = 0;                    // +0x28 = 0

    OnBeginScene(device);                        // DAT_18006e800
    return 0;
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
    if (g_host.endSceneFired == 0 && source == g_host.trackedRT) {
        OnEndScene(device);
        g_host.endSceneFired = 1;
    }
}

// [0x180003cb0] Device EndScene slot 42.
HRESULT __cdecl MmeHostEndScene(IDirect3DDevice9* device)
{
    if (g_host.endSceneFired == 0) {
        OnEndScene(device);
        g_host.endSceneFired = 1;
    }
    return device->EndScene();
}

// ---------------------------------------------------------------------------
// Draw interception points
// ---------------------------------------------------------------------------

namespace {

using Microsoft::WRL::ComPtr;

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
        return FixedFunctionTextures(device, g_mmh.currentObjectKind == 1);
    return g_mmh.currentEffect ? EffectTextures(device, *g_mmh.currentEffect) : MmhDrawTextures{};
}

void ClearDrawObject()
{
    g_host.currentObject = 0;
    g_mmh.currentModelID = 0;
    g_mmh.currentObjectKind = 0;
    g_mmh.currentDrawType = MMH_DRAW_NONE;
    g_mmh.currentSubsetIndex = -1;
}

void SelectDrawObject(int order)
{
    if (!order) {
        ClearDrawObject();
        return;
    }
    if (g_host.currentObject != order) {
        g_host.currentObject = order;
        const auto it = g_host.objectByOrder.find(order);
        const auto* object = it == g_host.objectByOrder.end() ? nullptr : it->second;
        g_mmh.currentModelID = object ? object->id : 0;
        g_mmh.currentObjectKind = object ? object->isPmd : 0;
    }
    g_mmh.currentSubsetIndex = ExpGetCurrentMaterial();
    g_mmh.currentDrawType = ExpGetCurrentTechnic();
}

}  // namespace

// [0x180002780] Device DrawPrimitive slot 81. When effects are active, do not forward: reset host state and
// call MMEffect!OnDrawPrimitive instead (it reissues the draw).
HRESULT __cdecl MmeHostDrawPrimitive(IDirect3DDevice9* device,
                                       D3DPRIMITIVETYPE type,
                                       unsigned int start_vertex,
                                       unsigned int primitive_count)
{
    if (g_mmh.effectsDisabled || g_host.endSceneFired != 0) {
        return device->DrawPrimitive(type, start_vertex, primitive_count);   // Forward unchanged
    }
    ClearDrawObject();
    g_mmh.textures.effectFile = false;
    OnDrawPrimitive(device, type, start_vertex, primitive_count);
    return 0;
}

// [0x1800027f0] Device DrawIndexedPrimitive slot 82.
HRESULT __cdecl MmeHostDrawIndexedPrimitive(IDirect3DDevice9* device,
                                              D3DPRIMITIVETYPE type,
                                              int base_vertex_index,
                                              unsigned int min_vertex_index,
                                              unsigned int vertex_count,
                                              unsigned int start_index,
                                              unsigned int primitive_count)
{
    if (g_mmh.effectsDisabled || g_host.endSceneFired != 0) {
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

// [FUN_180001db0 + FUN_180001c90] Device destruction bookkeeping: MMEffect!Cleanup, release geometry references
// captured by each cached object, clear object caches and the +0x1c flag. The tracked render target
// (+0x20) is borrowed (already released inside BeginScene) and is deliberately not released again here.
void __cdecl MmeHostDestroyDevice(IDirect3DDevice9* device)
{
    // Original Release (0x180001D50 -> 0x180001DB0) calls Cleanup even when
    // Initialize failed: it may already have allocated the context/engine.
    Cleanup(device);
    for (MmhCachedObject* obj : g_host.objectList) {
        if (obj->geometryRef != nullptr)
            obj->geometryRef->Release();
        delete obj;
    }
    g_host.objectList.clear();
    g_host.objectById.clear();
    g_host.objectByOrder.clear();
    ClearDrawObject();
    g_mmh.textures = {};
    g_mmh.texCache.clear();
    g_mmh.objData.clear();
    g_mmh.techniques.clear();
    g_mmh.currentEffect = nullptr;
    g_mmh.effectsDisabled = false;
    g_mmh.blendMode = 0;
    g_mmh.zbufferUsed = false;
    g_mmh.clearColor = 0;
    g_host.initialization.Reset();
    g_host.endSceneFired = 0;
    g_host.trackedRT = nullptr;
}
