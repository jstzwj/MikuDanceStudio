#include "mmhack_state.h"
#include "mmhack_api.h"

#include "mikudancestudio/accessory_layout.hpp"

MmhState g_mmh;

extern "C" {

BOOL __cdecl GetAcsAttachedPmd(unsigned long long accessory_id,
                               unsigned long long* model_id, int* bone_index)
{
    const auto* accessory = accessory_id
        ? mikudancestudio::mdl::Accessory(reinterpret_cast<const void*>(accessory_id))
        : nullptr;
    const auto* parent = accessory && accessory->parentModel != -1
        ? ExpGetPmdID(accessory->parentModel) : nullptr;
    if (model_id)
        *model_id = reinterpret_cast<uintptr_t>(parent);
    if (bone_index)
        *bone_index = accessory ? accessory->parentBone : 0;
    return parent != nullptr;
}

int __cdecl GetBlendMode(void)
{
    return g_mmh.blendMode;
}

D3DCOLOR __cdecl GetClearColor(void)
{
    return g_mmh.clearColor;
}

int __cdecl GetCurrentDrawType(void)
{
    return g_mmh.draw.pass;
}

void* __cdecl GetCurrentEffect(void)
{
    return g_mmh.currentEffect;
}

float __cdecl GetCurrentFrameTime(void)
{
    return g_mmh.frameTime;
}

unsigned long long __cdecl GetCurrentModelID(void)
{
    return g_mmh.draw.id;
}

int __cdecl GetCurrentSubsetIndex(void)
{
    return g_mmh.draw.subset;
}

HWND __cdecl GetDrawnWindow(void)
{
    return g_mmh.presentWindow;
}

void __cdecl GetLightViewProjMatrix(D3DMATRIX* light_view,
                                    D3DMATRIX* light_projection,
                                    D3DMATRIX* light_view_projection)
{
    MmhComputeLightViewProjMatrix(light_view, light_projection, light_view_projection);
}

HWND __cdecl GetMMDMainWindow(void)
{
    return g_mmh.mainWindow;
}

const wchar_t* __cdecl GetMaterialName(unsigned long long object_id,
                                       unsigned long material_index, int name_kind)
{
    return MmhGetMaterialName(object_id, material_index, name_kind);
}

MMH_SPHERE_MAP_MODE __cdecl GetSphereMapMode(void)
{
    return g_mmh.textures.mode;
}

IDirect3DBaseTexture9* __cdecl GetSphereMapTexture(void)
{
    return g_mmh.textures.sphere;
}

IDirect3DBaseTexture9* __cdecl GetTexture(void)
{
    return g_mmh.textures.base;
}

IDirect3DBaseTexture9* __cdecl GetToonTexture(void)
{
    return g_mmh.draw.isModel() ? MmhGetCurrentToonTexture() : nullptr;
}

BOOL __cdecl IsDebugMode(void)
{
    return g_mmh.debugMode ? TRUE : FALSE;
}

BOOL __cdecl IsEditMode(void)
{
    return g_mmh.notEditMode == 0 ? TRUE : FALSE;
}

BOOL __cdecl IsEffectFileUsed(void)
{
    return g_mmh.textures.effectFile ? TRUE : FALSE;
}

BOOL __cdecl IsToonUsed(void)
{
    return (g_mmh.draw.pass == MMH_DRAW_NORMAL_NOSELFSHADOW ||
            g_mmh.draw.pass == MMH_DRAW_NORMAL_SELFSHADOW) && !g_mmh.textures.diffuse;
}

const wchar_t* __cdecl LoadedPMMFile(void)
{
    auto& files = g_mmh.projects;
    if (files.pendingLoad.empty())
        return nullptr;
    files.loaded.clear();
    files.loaded.swap(files.pendingLoad);
    return files.loaded.c_str();
}

const wchar_t* __cdecl SavedPMMFile(void)
{
    auto& files = g_mmh.projects;
    if (files.pendingSaves.empty())
        return nullptr;
    files.saved = std::move(files.pendingSaves.front());
    files.pendingSaves.pop_front();
    return files.saved.c_str();
}

} // extern "C"
