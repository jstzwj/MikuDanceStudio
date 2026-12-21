#include "mme_abi.h"

#include <d3dx9.h>
#include <wrl/client.h>
#include <io.h>
#include <memory>
#include <cstdio>
#include <cstring>

#include "MMDExport.h"
#include "mmhack_api.h"

#include "effect_engine.h"
#include "emm_manager.h"
#include "material_bind.h"
#include "mme_dlg.h"
#include "ini_file.h"
#include "mme_context.h"
#include "mme_globals.h"
#include "mme_log.h"
#include "mme_ui.h"
#include "mme_util.h"
#include "model_data.h"
#include "pass_planner.h"
#include "render_snapshot.h"
#include "sas_exec.h"

namespace {

using namespace mme;

std::unique_ptr<MmeContext> deviceContext;

void SyncRenderPass(MmeContext& ctx)
{
    if (ctx.lastRepeatCount != 0)
        MmeAdvanceRenderPass(ctx, ExpGetRenderRepeatCount());
}

void DrawBackground(MmeContext& ctx, IDirect3DDevice9* device, RenderSnapshot& snap)
{
    if (ctx.effectEnabled) {
        if (!ctx.modelDrawStarted) {
            if (!snap.indexed || !ctx.currentBindingObject) {
                snap.binding_context = ctx.stateBlocks.capture();
                ctx.pendingSnapshots.push_back(snap);
            }
            return;
        }
        MmeRunPostEffect(&ctx);
    }
    if (!ctx.currentBindingObject)
        snap.draw(device);
}

void MmeHandleDrawIndexedPrimitive(IDirect3DDevice9* device, unsigned int type, int baseVertexIndex,
                                   unsigned int minVertexIndex, unsigned int vertexCount,
                                   unsigned int startIndex, unsigned int primitiveCount)
{
    auto* ctx = g_context;
    if (!ctx)
        return;
    SyncRenderPass(*ctx);

    RenderSnapshot snap{};
    snap.indexed = true;
    snap.primitive_type = static_cast<D3DPRIMITIVETYPE>(type);
    snap.base_vertex_index = baseVertexIndex;
    snap.min_vertex_index = minVertexIndex;
    snap.vertex_count = vertexCount;
    snap.start_index = startIndex;
    snap.primitive_count = primitiveCount;
    if (ctx->effectEnabled)
        snap.draw_type = GetCurrentDrawType();
    if (!snap.draw_type) {
        DrawBackground(*ctx, device, snap);
        return;
    }
    const int drawType = snap.draw_type;
    if (drawType == 5 && ctx->currentBindingObject)
        return;

    const auto id = GetCurrentModelID();
    auto* model = ctx->lastDrawnModel;
    if (!model || model->objectId() != id)
        model = ctx->lookupDrawModel(id);
    if (!model)
        return;

    MmeUpdateModelRenderSnapshot(*model, snap);
    const bool geometry = model->scriptClass() != kSasClassScene && model->renderClass() == kSasOrderStandard;
    if (!geometry && (ctx->lastDrawnModel == model || (drawType != 1 && drawType != 2)))
        return;

    ctx->lastDrawnModel = model;
    if (drawType != 5)
        ctx->modelDrawStarted = true;
    if (model->renderClass() == kSasOrderPreprocess || model->renderClass() == kSasOrderPostprocess)
        return;
    if (ctx->modelDrawStarted)
        MmeBeginSceneEffects(ctx);
    MmeDrawModel(model, snap);
}

void MmeHandleDrawPrimitive(IDirect3DDevice9* device, unsigned int type,
                            unsigned int startVertex, unsigned int primitiveCount)
{
    auto* ctx = g_context;
    if (!ctx)
        return;
    SyncRenderPass(*ctx);
    RenderSnapshot snap{};
    snap.primitive_type = static_cast<D3DPRIMITIVETYPE>(type);
    snap.start_index = startVertex;
    snap.primitive_count = primitiveCount;
    DrawBackground(*ctx, device, snap);
}

void LoadSettings()
{
    g_debugMode = IsDebugMode() != 0;
    g_emmAutoSave = true;

    char module[MAX_PATH]{};
    char drive[_MAX_DRIVE]{};
    char directory[_MAX_DIR]{};
    GetModuleFileNameA(nullptr, module, MAX_PATH);
    _splitpath_s(module, drive, sizeof(drive), directory, sizeof(directory),
                 nullptr, 0, nullptr, 0);
    g_exeDir = std::string(drive) + directory;
    g_iniPath = g_exeDir + "MMEffect.ini";

    IniFile ini;
    if (_access_s(g_iniPath.c_str(), 4) == 0 && ini.Load(g_iniPath.c_str())) {
        g_emmAutoSave = MmeIniValueIsTrue(ini.GetString("System", "EMMAutoSave"));
        if (MmeIniValueIsTrue(ini.GetString("System", "SkipValidation")))
            g_skipValidation = true;
    }
}

std::string DeviceInfo(IDirect3DDevice9* device)
{
    std::string info = "Device: ";
    D3DCAPS9 caps{};
    if (device)
        device->GetDeviceCaps(&caps);
    switch (caps.DeviceType) {
    case D3DDEVTYPE_REF: info += "REF"; break;
    case D3DDEVTYPE_SW: info += "SW"; break;
    case D3DDEVTYPE_HAL: {
        info += "HAL: ";
        Microsoft::WRL::ComPtr<IDirect3D9> d3d;
        D3DADAPTER_IDENTIFIER9 adapter{};
        if (SUCCEEDED(device->GetDirect3D(&d3d)) && d3d &&
            SUCCEEDED(d3d->GetAdapterIdentifier(caps.AdapterOrdinal, 0, &adapter))) {
            const auto& version = adapter.DriverVersion;
            info += adapter.Description;
            info += MmeFormat(" (driver: %d.%d.%d.%d)", HIWORD(version.HighPart),
                              LOWORD(version.HighPart), HIWORD(version.LowPart), LOWORD(version.LowPart));
        }
        break;
    }
    default: break;
    }

    const char* vs = device ? D3DXGetVertexShaderProfile(device) : nullptr;
    const char* ps = device ? D3DXGetPixelShaderProfile(device) : nullptr;
    return info + "\nShaderVersion: " + (vs ? vs : "") + ", " + (ps ? ps : "") + "\n\n\n";
}

void ReleaseContext()
{
    MmeUiCloseDialogs();
    g_context = nullptr;
    deviceContext.reset();
    g_standardEffect = {};
}

} // namespace

extern "C" {

int __cdecl Initialize(IDirect3DDevice9* device)
{
    // A missing standard effect leaves the host pending until the next BeginScene.
    if (deviceContext)
        ReleaseContext();
    LoadSettings();
    auto language = reinterpret_cast<EnglishModeFn>(
        GetProcAddress(GetModuleHandleA(nullptr), "ExpGetEnglishMode"));
    if (!MmeUiAttach(GetMMDMainWindow(), language))
        return 1;

    g_effectTime = {};
    g_mouse.buttons.fill({0, 0, 0, 0});
    DWORD mipFilter = D3DTEXF_NONE;
    if (device)
        device->GetSamplerState(1, D3DSAMP_MIPFILTER, &mipFilter);
    MmeEngineInit(device, mipFilter != D3DTEXF_NONE);
    deviceContext = std::make_unique<MmeContext>(device);
    g_context = deviceContext.get();

    MmeLogWrite("MikuMikuEffect  ver.0.37\n\n", 0);
    MmeLogWrite(DeviceInfo(device).c_str(), 0);

    auto* effect = static_cast<ID3DXEffect*>(GetCurrentEffect());
    if (!effect)
        return 1;
    g_standardEffect.bind(*effect);
    MmeCaptureViewport(device);
    return 0;
}

void __cdecl Cleanup(IDirect3DDevice9* /*device*/)
{
    MmeLogWrite("Terminating MME...\n", 0);
    ReleaseContext();
    MmeEngineTerm();
    MmeUiDetach();
    MmeLogWrite((std::string(96, '-') + "\n").c_str(), 0);
}

// Consume save notifications before the object list or render plan changes.
static void FlushSavedProjects()
{
    while (const wchar_t* path = SavedPMMFile())
        MmeAutoSaveEmmForPmm(path);
    MmeLogFlush(1);
}

void __cdecl OnCreateModel(IDirect3DDevice9* /*device*/, unsigned long long objectId,
                           const char* filename, int kind, unsigned long materialCount,
                           void* /*reserved0*/, IUnknown* reserved1)
{
    FlushSavedProjects();
    MmeRegisterModelData(objectId, filename, kind, materialCount, reserved1);
}

void __cdecl OnDeleteModel(IDirect3DDevice9* /*device*/, unsigned long long objectId)
{
    FlushSavedProjects();
    MmeUnregisterModelData(objectId);
}

void __cdecl OnBeginScene(IDirect3DDevice9* device)
{
    FlushSavedProjects();

    MmeUpdateFrameTime();
    MmeCaptureViewport(device);
    MmeUiSetDrawnWindow(GetDrawnWindow());

    if (device)
        g_sceneTransforms.captureCamera(*device);
    MmeRebuildRenderPassPlan();
    g_sceneTransforms.lightCaptured = false;
}

void __cdecl OnEndScene(IDirect3DDevice9* /*device*/)
{
    if (auto* ctx = g_context) {
        if (ctx->effectEnabled)
            MmeRunPostEffect(ctx);
        ctx->FinishSnapshotFrame(IsEditMode() != 0);
        MmeUiTickAutoReload();
        MmeDlgRefreshAssignments();
    }
    MmeLogFlush(0);
}

HRESULT __cdecl OnClear(IDirect3DDevice9* device, unsigned long rectCount,
                        const D3DRECT* rects, unsigned long flags, D3DCOLOR color,
                        float z, unsigned long stencil, int isMainTarget)
{
    // The post-effect runner clears the main scene when effects are enabled.
    if (device && !(g_context && g_context->effectEnabled && isMainTarget))
        device->Clear(rectCount, rects, flags, color, z, stencil);
    return 0;
}

HRESULT __cdecl OnDrawPrimitive(IDirect3DDevice9* device, D3DPRIMITIVETYPE primitiveType,
                                unsigned int startVertex, unsigned int primitiveCount)
{
    MmeHandleDrawPrimitive(device, static_cast<unsigned int>(primitiveType),
                           startVertex, primitiveCount);
    return 0;
}

HRESULT __cdecl OnDrawIndexedPrimitive(IDirect3DDevice9* device, D3DPRIMITIVETYPE primitiveType,
                                       int baseVertexIndex, unsigned int minVertexIndex,
                                       unsigned int vertexCount, unsigned int startIndex,
                                       unsigned int primitiveCount)
{
    g_sceneTransforms.captureLightOnFirstDraw();
    MmeHandleDrawIndexedPrimitive(device, static_cast<unsigned int>(primitiveType),
                                  baseVertexIndex, minVertexIndex, vertexCount,
                                  startIndex, primitiveCount);
    return 0;
}

void __cdecl OnLostDevice(IDirect3DDevice9* /*device*/)
{
    MmeLogWrite("Resetting MME...", 0);

    if (g_context)
        g_context->ReleaseDeviceResources();
    MmeEngineOnLostDevice();
}

void __cdecl OnResetDevice(IDirect3DDevice9* device)
{
    if (SUCCEEDED(MmeEngineOnResetDevice(device))) {
        MmeLogWrite("done.", 0);
        return;
    }
    MmeLogWrite("failed.", 0);
    const char* message = MmeIsEnglishUiMode()
        ? "Failed to reset MikuMikuEffect"
        : "\xB3\xF5\xCA\xBB\xCB\xAF" "MikuMikuEffect" "\xCA\xA7\xB0\xDC";

    if (MmeLogShouldShowMessageBox(message)) {
        MessageBoxA(g_mainWindow, message, "MikuMikuEffect", MB_ICONERROR);
    }
}

} // extern "C"
