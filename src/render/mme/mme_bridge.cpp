#include "mikudancestudio/panel_controls.hpp"
#include "mikudancestudio/mme_bridge.hpp"

#include <Windows.h>
#include <cstring>
#include <wrl/client.h>

#include "mikudancestudio/accessory_layout.hpp"
#include "mikudancestudio/d3d_wrapper.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mme_host_api.h"
#include "mesh_subset.hpp"

extern "C" const wchar_t* MmdModelPathW(int index);
extern "C" const wchar_t* MmdAcsPathW(int index);

namespace mikudancestudio {
namespace mme {
namespace {

struct DeviceSession {
    bool active = false;
    HWND window = nullptr;
    HWND frameEdit = nullptr;
    bool recording = false;
};

DeviceSession session;

HWND FrameEdit(HWND window) {
    // Older hosts used 317 for the frame number.
    for (int id : {317, static_cast<int>(panel::kCurrentFrameEdit)}) {
        auto control = GetDlgItem(window, id);
        char name[32];
        if (control && GetClassNameA(control, name, sizeof name) && !_stricmp(name, "EDIT"))
            return control;
    }
    return nullptr;
}

BOOL CALLBACK FindRecWindowProc(HWND candidate, LPARAM found) {
    char className[32];
    if (GetClassNameA(candidate, className, 32) != 0 && strcmp(className, "RecWindow") == 0) {
        *reinterpret_cast<bool*>(found) = true;
        return FALSE;
    }
    return TRUE;
}

int ProbeNotEditMode(HWND mainWindow) {
    if (!session.frameEdit)
        session.frameEdit = FrameEdit(mainWindow);
    // Recording first counts as playback on the second frame with a RecWindow.
    bool recPresent = false;
    EnumThreadWindows(GetCurrentThreadId(), FindRecWindowProc,
                      reinterpret_cast<LPARAM>(&recPresent));
    if (!recPresent)
        session.recording = false;
    if (IsWindowEnabled(session.frameEdit) == FALSE)
        return 1;
    if (recPresent) {
        if (session.recording)
            return 1;
        session.recording = true;
    }
    return 0;
}

} // namespace

void OnDeviceCreated(MMDApp* app, HWND hwnd) {
    session = {};
    D3DRenderer* renderer = app->Renderer();
    if (renderer == nullptr || renderer->device == nullptr)
        return;
    HWND window = hwnd;
    if (window == nullptr)
        window = static_cast<HWND>(app->Hwnd());
    MmeHostSetPathProviders(&MmdModelPathW, &MmdAcsPathW);
    MmeHostSetMainWindow(window);
    MmeHostSetDrawnWindow(window);
    MmeHostSetStandardEffect(renderer->effect);
    session.window = window;
    session.active = true;
}

void OnDeviceDestroyed(MMDApp* app) {
    if (!session.active)
        return;
    D3DRenderer* renderer = app->Renderer();
    MmeHostDestroyDevice(renderer != nullptr ? renderer->device : nullptr);
    session = {};
}

void OnLostDevice(MMDApp* app) {
    if (!session.active)
        return;
    D3DRenderer* renderer = app->Renderer();
    if (renderer != nullptr)
        MmeHostOnLostDevice(renderer->device);
}

void OnResetDevice(MMDApp* app) {
    if (!session.active)
        return;
    D3DRenderer* renderer = app->Renderer();
    if (renderer != nullptr)
        MmeHostOnResetDevice(renderer->device);
}

HRESULT ClearScene(MMDApp* app, IDirect3DDevice9* device, unsigned long flags, D3DCOLOR color,
                   float z, unsigned long stencil) {
    if (!session.active)
        return device->Clear(0, nullptr, flags, color, z, stencil);
    return MmeHostClear(device, 0, nullptr, flags, color, z, stencil);
}

HRESULT BeginScene(MMDApp* app, IDirect3DDevice9* device) {
    if (!session.active)
        return device->BeginScene();
    HWND window = static_cast<HWND>(app->Hwnd());
    if (window != nullptr && window != session.window) {
        session.frameEdit = nullptr;
        MmeHostSetMainWindow(window);
        session.window = window;
    }
    const int notEditMode = ProbeNotEditMode(session.window);
    return MmeHostBeginScene(device, notEditMode);
}

HRESULT EndScene(MMDApp* app, IDirect3DDevice9* device) {
    if (!session.active)
        return device->EndScene();
    return MmeHostEndScene(device);
}

HRESULT Present(MMDApp* app, IDirect3DDevice9* device, const RECT* source, const RECT* destination,
                HWND destinationWindow, const RGNDATA* dirtyRegion) {
    if (session.active) {
        MmeHostSetDrawnWindow(destinationWindow != nullptr ? destinationWindow
                                                           : static_cast<HWND>(app->Hwnd()));
    }
    return device->Present(source, destination, destinationWindow, dirtyRegion);
}

void PreRenderTargetCopy(MMDApp* app, IDirect3DDevice9* device, IDirect3DSurface9* source) {
    if (!session.active)
        return;
    MmeHostPreRenderTargetCopy(device, source);
}

HRESULT DrawPrimitive(IDirect3DDevice9* device, D3DPRIMITIVETYPE type, unsigned int start_vertex,
                      unsigned int primitive_count) {
    if (!session.active)
        return device->DrawPrimitive(type, start_vertex, primitive_count);
    return MmeHostDrawPrimitive(device, type, start_vertex, primitive_count);
}

HRESULT DrawIndexedPrimitive(IDirect3DDevice9* device, D3DPRIMITIVETYPE type, int base_vertex_index,
                             unsigned int min_vertex_index, unsigned int vertex_count,
                             unsigned int start_index, unsigned int primitive_count) {
    if (!session.active)
        return device->DrawIndexedPrimitive(type, base_vertex_index, min_vertex_index, vertex_count,
                                            start_index, primitive_count);
    return MmeHostDrawIndexedPrimitive(device, type, base_vertex_index, min_vertex_index,
                                       vertex_count, start_index, primitive_count);
}

bool EffectsActive() {
    return session.active && MmeHostEffectsActive() != 0;
}

HRESULT DrawAccessorySubset(MMDApp* app, mdl::AccessoryRecord* accessory, unsigned long material) {
    IDirect3DDevice9* device = app->Renderer()->device;
    auto* mesh = accessory->mesh;
    if (mesh == nullptr)
        return E_FAIL;
    if (!EffectsActive())
        return mesh->DrawSubset(material);

    Microsoft::WRL::ComPtr<IDirect3DVertexBuffer9> vertices;
    Microsoft::WRL::ComPtr<IDirect3DIndexBuffer9> indices;
    HRESULT hr = mesh->GetVertexBuffer(&vertices);
    if (FAILED(hr) || !vertices)
        return FAILED(hr) ? hr : E_FAIL;
    hr = mesh->GetIndexBuffer(&indices);
    if (FAILED(hr) || !indices)
        return FAILED(hr) ? hr : E_FAIL;
    return DrawMeshSubsetWithFallback(*mesh, *device, *vertices.Get(), *indices.Get(), material, [&] {
        MeshSubsetPlan plan;
        HRESULT planned = PlanMeshSubset(*mesh, material, plan);
        if (FAILED(planned))
            return planned;
        device->SetFVF(mesh->GetFVF());
        device->SetStreamSource(0, vertices.Get(), 0, mesh->GetNumBytesPerVertex());
        device->SetIndices(indices.Get());
        return DrawMeshSubsetPlan(plan, mesh->GetNumFaces(), (mesh->GetOptions() & 1) != 0,
                                  [device](const D3DXATTRIBUTERANGE& range) {
                                      return DrawIndexedPrimitive(
                                          device, D3DPT_TRIANGLELIST, 0, range.VertexStart,
                                          range.VertexCount, range.FaceStart * 3, range.FaceCount);
                                  });
    });
}

void NotifyPmmLoaded(MMDApp* app) {
    if (!session.active)
        return;
    MmeHostNotifyPmmLoaded(app->EnvFileName());
}

void NotifyPmmSaved(MMDApp* app) {
    if (!session.active)
        return;
    MmeHostNotifyPmmSaved(app->EnvFileName());
}

void RecordTexture(const wchar_t* path, IDirect3DBaseTexture9* texture,
                   IDirect3DTexture9* const* toonSlots) {
    if (session.active)
        MmeHostRecordTextureFile(path, texture, toonSlots);
}

} // namespace mme
} // namespace mikudancestudio
