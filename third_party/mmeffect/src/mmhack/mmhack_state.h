#pragma once

#include <windows.h>
#include <d3d9.h>
#include <d3dx9.h>
#include <wrl/client.h>
#include <string>
#include <vector>
#include <unordered_map>
#include <list>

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
    int    blendMode = 0;                    // DAT_18006e7b8 (GetBlendMode; D3DRS_DESTBLEND == D3DBLEND_ONE)
    bool   zbufferUsed = false;              // DAT_18006e7b8 twin (GetRenderState(D3DRS_DESTBLEND)==2 -> 1)
    ID3DXEffect* currentEffect = nullptr;
    MmhDrawTextures textures;

    // --- Windows --------------------------------------------------------------
    HWND mainWindow = nullptr;               // DAT_18006e7e0 (GetMMDMainWindow; root owner)
    HWND deviceWindow = nullptr;             // DAT_18006e7c8 (hDeviceWindow tracking)
    HWND presentWindow = nullptr;            // DAT_18006e7c0 (GetDrawnWindow)

    // --- Miscellaneous ---------------------------------------------------------------
    float frameTime = 0.0f;                  // DAT_18006e79c (GetCurrentFrameTime = ExpGetFrameTime)
    int   notEditMode = 0;                   // DAT_18006e796 (IsEditMode returns !this)
    int   modalFlag = 0;                     // DAT_18006e7bd (sticky modal dialog flag)
    bool  debugMode = false;                 // DAT_18006e7bc (IsDebugMode; MMEffect.debug exists)
    bool  effectsDisabled = false;           // DAT_18006e794 (MME initialization failed/disabled)
    D3DCOLOR clearColor = 0;                 // DAT_18006ccc4 (GetClearColor; captured during Clear)

    // --- PMM file paths (LoadedPMMFile / SavedPMMFile) ------------------------
    std::wstring loadedPMMFile;              // DAT_18006cd28 (+ flag DAT_18006cd38)
    bool loadedPmmFlag = false;
    std::list<std::wstring> savedPmmList;    // DAT_18006e848/850 (SavedPMMFile pops the queue front)
    std::wstring currentOpenFile;            // DAT_18006cda0 (CreateFileW GENERIC_READ context)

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
