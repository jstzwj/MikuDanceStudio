#pragma once

#include <windows.h>
#include <d3d9.h>
#include <d3dx9.h>
#include <wrl/client.h>
#include <string>
#include <vector>
#include <unordered_map>
#include <deque>

#include "MMDExport.h"
#include "mmhack_api.h"
#include "mmeffect/host_object_cache.h"
#include "../scene_transforms.h"

enum class SphereSampler { None, Sphere, Subtexture };
struct MmhTecDesc {
    const char* name;
    bool base = false;
    SphereSampler sphere = SphereSampler::None;
    bool diffuse = false;
};

constexpr int MMH_TEC_COUNT = 12;
extern const MmhTecDesc g_tecTable[MMH_TEC_COUNT];

// Textures are borrowed from the device for the intercepted draw.
struct MmhDrawTextures {
    IDirect3DBaseTexture9* base = nullptr;
    IDirect3DBaseTexture9* sphere = nullptr;
    MMH_SPHERE_MAP_MODE mode = MMH_SPHERE_NONE;
    bool diffuse = false;
    bool effectFile = false;
};

struct MmhDrawObject {
    int order = 0;
    mme::HostObjectId id = 0;
    mme::HostObjectKind kind = mme::HostObjectKind::Accessory;
    int subset = -1;
    int pass = MMH_DRAW_NONE;

    bool isModel() const { return kind == mme::HostObjectKind::Model; }
};

struct MmhState {
    mme::HostObjectCache objects;
    MmhDrawObject draw;
    int    blendMode = 0;
    ID3DXEffect* currentEffect = nullptr;
    MmhDrawTextures textures;

    HWND mainWindow = nullptr;
    HWND presentWindow = nullptr;

    float frameTime = 0.0f;
    int   notEditMode = 0;
    bool  debugMode = false;
    bool  effectsDisabled = false;
    D3DCOLOR clearColor = 0;

    // Opening supersedes the previous project. Each Save As needs its own EMM.
    struct ProjectFiles {
        std::wstring pendingLoad;
        std::deque<std::wstring> pendingSaves;
        std::wstring loaded;
        std::wstring saved;
    } projects;

    // A missing shared toon follows its host slot until the first non-null read.
    struct TextureEntry {
        TextureEntry(IDirect3DBaseTexture9* value, IDirect3DTexture9* const* source)
            : texture(value), slot(source) {}

        IDirect3DBaseTexture9* resolve() {
            if (!texture && slot)
                texture = *slot;
            return texture.Get();
        }

        Microsoft::WRL::ComPtr<IDirect3DBaseTexture9> texture;
        IDirect3DTexture9* const* slot;
    };
    std::unordered_map<std::wstring, TextureEntry> texCache;
    std::unordered_map<D3DXHANDLE, const MmhTecDesc*> techniques;

    mme::WorldTransform world;
};
extern MmhState g_mmh;

// --- Implemented in mmhack_registry.cpp ---------------------------------------------
IDirect3DBaseTexture9* MmhGetCurrentToonTexture();
void MmhRecordTextureFile(std::wstring path, IDirect3DBaseTexture9* texture,
                          IDirect3DTexture9* const* toonSlots);

// --- Implemented in mmhack_material.cpp ---------------------------------------------
const wchar_t* MmhGetMaterialName(unsigned long long object_id,
                                  unsigned long material_index, int name_kind);

// --- Implemented in mmhack_material_table.cpp ---------------------------------------
// Read the model's toon filenames and localized material names.
void MmhMaterialTableLoadFromFile(const wchar_t* modelPath,
                                  std::vector<MmhMaterialEntry>* out);

// --- Implemented in mmhack_lightmatrix.cpp ------------------------------------------
void MmhComputeLightViewProjMatrix(D3DMATRIX* outView, D3DMATRIX* outProj,
                                   D3DMATRIX* outViewProj);
