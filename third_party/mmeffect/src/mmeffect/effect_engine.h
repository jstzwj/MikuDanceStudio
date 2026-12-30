#pragma once

#include <cstdint>
#include <memory>
#include <tuple>
#include <map>
#include <string>
#include <utility>

#include <d3d9.h>
#include <d3dx9.h>

#include "sas_interpreter.h"

namespace mme {

struct LoadedEffect {
    // Instances retain their compiled source; their parameters, scripts and
    // non-shared render targets belong to this instance alone.
    std::shared_ptr<LoadedEffect> source;
    bool assigned = false;  // first assignment uses the freshly compiled instance
    ID3DXEffect*  effect = nullptr;   // created by D3DXCreateEffectFromFileA/W
    std::string   path;               // narrow (CP 0) path as requested
    std::string   errorText;          // last load error (logged by the apply path)
    std::uint64_t fileStamp = 0;
    SasEffect*    sas = nullptr;
    // Validation uses immutable parsed technique flags. Cache it per model
    // material range and SkipValidation policy, outside the per-draw path.
    std::map<std::pair<int, bool>, std::string> techniqueValidation;
    bool doneLogged = false;

    // Release parsed resources before dropping the effect that owns their handles.
    void ReleaseEffect();
    ~LoadedEffect();
};

// Shared by the effect loader and the script and post-effect error dialogs.
const char* MmeDxErrDescription(unsigned long hr);

// Device resources are shared by all effect instances in the scene.
void MmeEngineInit(IDirect3DDevice9* device, bool mipFilterAvailable);
void MmeEngineTerm();
IDirect3DSurface9* MmeEngineFallbackTarget();
void MmeEngineOnLostDevice();
HRESULT MmeEngineOnResetDevice(IDirect3DDevice9* device);

// Last write time as a Windows FILETIME, or zero when the file is unavailable.
std::uint64_t MmeEngineQueryFileStamp(const std::string& pathAnsi);

// Compile once per file version. Validate technique selection for each
// material count independently, including when reusing a cached effect.
std::shared_ptr<LoadedEffect> MmeEngineLoadEffectFile(IDirect3DDevice9* device,
                                                      const std::string& pathAnsi,
                                                      int materialCount = 0,
                                                      EffectViewport viewport = {});
std::shared_ptr<LoadedEffect> MmeEngineCreateEffectInstance(
    IDirect3DDevice9* device, const std::shared_ptr<LoadedEffect>& source,
    EffectViewport viewport = {});

// Invalidate only the failed source, leaving other assignments intact.
void MmeEngineUnloadEffectFile(const std::string& pathAnsi,
    const std::shared_ptr<LoadedEffect>& expected);

// Reload All drops cache entries. Live bindings retain their own resources.
void MmeEngineClearCaches();
void MmeEngineRetireUnusedEffects();

struct TextureFileKey {
    IDirect3DDevice9* device;
    std::string path;
    std::uint64_t fileStamp;
    int type, width, height, depth, mipLevels;

    bool operator<(const TextureFileKey& other) const {
        return std::tie(device, path, fileStamp, type, width, height, depth, mipLevels) <
               std::tie(other.device, other.path, other.fileStamp, other.type, other.width,
                        other.height, other.depth, other.mipLevels);
    }
};

// Only file-backed textures share storage. Each assignment owns its render targets.
using FileTexture = std::shared_ptr<IDirect3DBaseTexture9>;
FileTexture MmeEngineFindCachedTexture(const TextureFileKey& key);
FileTexture MmeEngineCacheTexture(const TextureFileKey& key, IDirect3DBaseTexture9* texture);

} // namespace mme
