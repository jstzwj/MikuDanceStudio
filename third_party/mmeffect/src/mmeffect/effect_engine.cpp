// effect_engine.cpp - see effect_engine.h
#include "effect_engine.h"

#include <direct.h>
#include <map>
#include <vector>
#include <set>
#include <algorithm>
#include <stdio.h>
#include <stdlib.h>

#include "mme_globals.h"
#include "mme_log.h"
#include "mme_util.h"
#include "sas_interpreter.h"   // [PHASE3 wiring] SasParse/SasUnload/SasGetLog

namespace mme {

namespace {

using EffectCache = std::map<std::string, std::shared_ptr<LoadedEffect>>;
using TextureCache = std::map<TextureFileKey, std::weak_ptr<IDirect3DBaseTexture9>>;

EffectCache& EffectCacheRef()
{
    static EffectCache cache;   // constructed on first use, like the original's
    return cache;               // function-local static engine containers
}

TextureCache& TextureCacheRef()
{
    static TextureCache cache;
    return cache;
}

std::vector<std::weak_ptr<LoadedEffect>>& EffectInstances()
{
    static std::vector<std::weak_ptr<LoadedEffect>> instances;
    return instances;
}

std::vector<std::shared_ptr<LoadedEffect>> LiveEffects()
{
    std::vector<std::shared_ptr<LoadedEffect>> result;
    std::set<LoadedEffect*> seen;
    auto add = [&](const std::shared_ptr<LoadedEffect>& effect) {
        if (effect && seen.insert(effect.get()).second)
            result.push_back(effect);
    };
    for (const auto& entry : EffectCacheRef())
        add(entry.second);

    // Bindings may still refer to a previous version after a file reload.
    auto& instances = EffectInstances();
    instances.erase(std::remove_if(instances.begin(), instances.end(), [&](const auto& weak) {
        auto instance = weak.lock();
        if (!instance)
            return true;
        add(instance->source);
        add(instance);
        return false;
    }), instances.end());
    std::stable_partition(result.begin(), result.end(),
                          [](const auto& effect) { return !effect->source; });
    return result;
}

class ScopedChdir {
public:
    explicit ScopedChdir(const std::string& path) : previous_(_getcwd(nullptr, 0), &free)
    {
        const auto separator = path.find_last_of("/\\");
        if (previous_ && separator != std::string::npos)
            _chdir(path.substr(0, separator + 1).c_str());
    }

    ~ScopedChdir()
    {
        if (previous_)
            _chdir(previous_.get());
    }

    ScopedChdir(const ScopedChdir&) = delete;
    ScopedChdir& operator=(const ScopedChdir&) = delete;

private:
    std::unique_ptr<char, decltype(&free)> previous_;
};

// [0x18000c08e / 0x18000c0fa] Named SDK constants for the original immediate flags
// (d3dx9shader.h; the port's d3dx9.h defines only D3DXFX_*, not D3DXSHADER_*,
// so name the SDK values locally here):
//   0x1000 = D3DXSHADER_ENABLE_BACKWARDS_COMPATIBILITY (1<<12), not
//            D3DXFX_NOT_CLONEABLE (=1<<11=0x800, consistent with DXSDK/Wine/ReactOS headers);
//   0xC0   = D3DXSHADER_FORCE_VS_SOFTWARE_NOOPT(0x40) |
//            D3DXSHADER_FORCE_PS_SOFTWARE_NOOPT(0x80), not
//            SKIPVALIDATION|SKIPOPTIMIZATION (those are 0x2|0x4=0x6).
const unsigned long kD3dxShaderEnableBackwardsCompatibility = 1u << 12; // 0x1000
const unsigned long kD3dxShaderForceVsSoftwareNoOpt = 1u << 6;          // 0x40
const unsigned long kD3dxShaderForcePsSoftwareNoOpt = 1u << 7;          // 0x80

} // namespace

// DXErr descriptions for the HRESULTs returned by the effect and draw paths.
const char* MmeDxErrDescription(unsigned long hr)
{
    switch (hr) {
    case S_OK: return "The function completed successfully";
    case S_FALSE: return "Call successful, but returned FALSE";
    case E_ACCESSDENIED: return "Access is denied";
    case E_OUTOFMEMORY: return "Ran out of memory";
    case E_INVALIDARG: return "An invalid parameter was passed to the returning function";
    case E_NOTIMPL: return "The function called is not supported at this time";
    case E_NOINTERFACE: return "The requested COM interface is not available";
    case E_POINTER: return "Invalid pointer";
    case E_ABORT: return "Operation aborted";
    case E_FAIL: return "An undetermined error occurred";
    case E_UNEXPECTED: return "Catastrophic failure";
    case D3DERR_INVALIDCALL: return "Invalid call";
    case D3DERR_NOTAVAILABLE: return "Not available";
    case D3DERR_OUTOFVIDEOMEMORY: return "Out of video memory";
    case D3DERR_WASSTILLDRAWING: return "Was still drawing";
    case D3DERR_DEVICELOST: return "Device lost";
    case D3DERR_DEVICENOTRESET: return "Device not reset";
    case D3DERR_DEVICEHUNG: return "Hardware adapter reset by OS";
    case D3DERR_DRIVERINTERNALERROR: return "Driver internal error";
    case D3DERR_INVALIDDEVICE: return "Invalid device";
    case D3DERR_NOTFOUND: return "Not found";
    case D3DERR_MOREDATA: return "More data";
    case 0x88760B59: return "Invalid data";
    default: return "n/a";
    }
}

void MmeEngineInit(IDirect3DDevice9* device, bool mipFilterAvailable)
{
    // [0x18000a8e0] FUN_18000a8e0.
    MmeEngineTerm();                           // FUN_18001eeb0 [L10126]

    if (g_effectPool != nullptr) {             // DAT_1800d9a30
        g_effectPool->Release();
        g_effectPool = nullptr;
    }
    if (g_offscreenSurface != nullptr) {       // DAT_1800d9a38
        g_offscreenSurface->Release();
        g_offscreenSurface = nullptr;
    }

    // [L10135] D3DXCreateEffectPool(&DAT_1800d9a30).
    if (device != nullptr && D3DXCreateEffectPool(&g_effectPool) == D3D_OK) {
        // [L10137] CreateRenderTarget(0x10, 0x10, 0x16, 0, 0, 0, &surface, 0).
        // The arg shape matches the SDK signature; format 0x16 constant
        // UNCERTAIN (globals_structures.md section 11; 22 = X8R8G8B8 vs
        // 21 = A8R8G8B8).
        if (device->CreateRenderTarget(0x10, 0x10, static_cast<D3DFORMAT>(0x16),
                                       D3DMULTISAMPLE_NONE, 0, FALSE,
                                       &g_offscreenSurface, nullptr) == D3D_OK) {
            g_engineMipFilterOk = mipFilterAvailable ? 1 : 0;   // [L10139]
        }
    }
}

void LoadedEffect::ReleaseEffect()
{
    if (sas) {
        SasUnload(sas);
        sas = nullptr;
    }
    if (effect) {
        effect->Release();
        effect = nullptr;
    }
}

LoadedEffect::~LoadedEffect()
{
    if (effect)
        MmeLogWrite(("Unload effect file: " + path + "\n\n").c_str(), 0);
    ReleaseEffect();
}

void MmeEngineTerm()
{
    MmeEngineClearCaches();
    EffectInstances().clear();
}

void MmeEngineOnLostDevice()
{
    // [0x18005e640] the device-dependent resource release half: only the
    // ID3DXEffect objects expose OnLostDevice. Cached D3D textures survive a
    // device loss as objects (D3DPOOL_DEFAULT contents become invalid and are
    // re-created by the texture engine, Phase 3), so they are left in place.
    for (const auto& live : LiveEffects()) {
        LoadedEffect& entry = *live;
        if (entry.sas != nullptr) {
            SasReleaseDeviceResources(entry.sas);
        }
        if (entry.effect != nullptr) {
            entry.effect->OnLostDevice();
        }
    }
}

HRESULT MmeEngineOnResetDevice(IDirect3DDevice9* device)
{
    HRESULT result = S_OK;
    for (const auto& live : LiveEffects()) {
        if (live->effect) {
            HRESULT step = live->effect->OnResetDevice();
            if (step != S_OK)
                result = step;
        }
        if (live->sas && device) {
            HRESULT step = SasRecreateResources(live->sas, device);
            if (step != S_OK)
                result = step;
        }
    }
    return result;
}

std::uint64_t MmeEngineQueryFileStamp(const std::string& path)
{
    HANDLE file = CreateFileA(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return 0;
    FILETIME time{};
    const BOOL valid = GetFileTime(file, nullptr, nullptr, &time);
    CloseHandle(file);
    if (!valid)
        return 0;
    return (std::uint64_t(time.dwHighDateTime) << 32) | time.dwLowDateTime;
}

namespace {
bool ParseEffect(LoadedEffect& entry, IDirect3DDevice9* device)
{
    ScopedChdir directory(entry.path);
    entry.sas = SasParse(entry.effect, entry.path, device, &entry.errorText);
    if (!entry.sas || SasHadErrors(entry.sas)) {
        if (entry.sas)
            entry.errorText += SasGetLog(entry.sas);
        if (entry.errorText.empty())
            entry.errorText = "Error: failed to parse the effect.\n";
        entry.ReleaseEffect();
        return false;
    }
    const char* log = SasGetLog(entry.sas);
    if (log && *log)
        MmeLogWrite(log, 0);
    return true;
}

void CompileEffect(LoadedEffect& entry, IDirect3DDevice9* device)
{
    D3DXMACRO defines[] = {{"_INDEX", "PSIZE15"}, {}, {}};
    if (g_engineMipFilterOk)
        defines[1] = {"MME_MIPMAP", ""};

    // D3DX9_43 accepts wide paths. The x86 compiler uses the ANSI entry point.
    DWORD flags = sizeof(void*) == 8 ? kD3dxShaderEnableBackwardsCompatibility : 0;
    if (g_debugMode)
        flags |= kD3dxShaderForceVsSoftwareNoOpt | kD3dxShaderForcePsSoftwareNoOpt;

    char absolute[_MAX_PATH];
    const char* path = _fullpath(absolute, entry.path.c_str(), sizeof absolute);
    if (!path)
        path = entry.path.c_str();
    ScopedChdir directory(path);
    ID3DXBuffer* errors = nullptr;
#if defined(_M_X64)
    HRESULT hr = D3DXCreateEffectFromFileW(device, MmeAnsiToWide(path).c_str(),
                                           defines, nullptr, flags, g_effectPool,
                                           &entry.effect, &errors);
#else
    HRESULT hr = D3DXCreateEffectFromFileA(device, path, defines, nullptr, flags,
                                           g_effectPool, &entry.effect, &errors);
#endif
    if (FAILED(hr)) {
        if (errors && errors->GetBufferSize() && errors->GetBufferPointer())
            entry.errorText = static_cast<const char*>(errors->GetBufferPointer());
        if (entry.errorText.empty()) {
            const char* description = MmeDxErrDescription(hr);
            char message[128];
            sprintf_s(message, "DirectX Error: %s [%08X]\n", description ? description : "",
                      static_cast<unsigned>(hr));
            entry.errorText = message;
        }
        entry.ReleaseEffect();
    }
    if (errors)
        errors->Release();
}

std::shared_ptr<LoadedEffect> LoadCachedEffectFile(IDirect3DDevice9* device,
                                                  const std::string& path)
{
    auto& cache = EffectCacheRef();
    const auto stamp = MmeEngineQueryFileStamp(path);
    auto found = cache.find(path);
    if (found != cache.end() && found->second->fileStamp == stamp)
        return found->second;

    auto entry = std::make_shared<LoadedEffect>();
    entry->path = path;
    entry->fileStamp = stamp;
    if (entry->fileStamp) {
        MmeLogWrite(("Loading effect file: " + path).c_str(), 0);
        CompileEffect(*entry, device);
        if (entry->effect)
            ParseEffect(*entry, device);
    }
    cache[path] = entry;
    return entry;
}
} // namespace

std::shared_ptr<LoadedEffect> MmeEngineLoadEffectFile(IDirect3DDevice9* device,
                                                     const std::string& pathAnsi,
                                                     int materialCount)
{
    auto loaded = LoadCachedEffectFile(device, pathAnsi);
    if (!loaded || !loaded->effect) {
        return loaded;
    }
    const auto key = std::make_pair(materialCount, g_skipValidation);
    auto validation = loaded->techniqueValidation.find(key);
    if (validation == loaded->techniqueValidation.end()) {
        validation = loaded->techniqueValidation.emplace(
            key, SasValidateTechniqueSelections(loaded->sas, materialCount)).first;
    }
    if (validation->second.empty()) {
        return loaded;
    }

    // Native load tail: x64 0x18000C432 / x86 0x1000CF5E rejects a nonzero
    // selection-table result. Keep the compiled cache entry intact: subset
    // restrictions can make this assignment invalid while another model's
    // smaller material range remains valid. The existing caller owns error
    // reporting and assignment/reload failure handling.
    auto failure = std::make_shared<LoadedEffect>();
    failure->path = pathAnsi;
    failure->fileStamp = loaded->fileStamp;
    failure->errorText = validation->second;
    return failure;
}

std::shared_ptr<LoadedEffect> MmeEngineCreateEffectInstance(
    IDirect3DDevice9* device, const std::shared_ptr<LoadedEffect>& source)
{
    if (!source || !source->effect) return nullptr;
    if (!source->assigned) {
        source->assigned = true;
        EffectInstances().push_back(source);
        return source;
    }
    auto instance = std::make_shared<LoadedEffect>();
    instance->source = source;
    instance->path = source->path;
    instance->fileStamp = source->fileStamp;
    if (FAILED(source->effect->CloneEffect(device, &instance->effect)) ||
        !instance->effect || !ParseEffect(*instance, device))
        return nullptr;
    EffectInstances().push_back(instance);
    return instance;
}

void MmeEngineUnloadEffectFile(const std::string& pathAnsi,
                               const std::shared_ptr<LoadedEffect>& expected)
{
    auto& cache = EffectCacheRef();
    auto found = cache.find(pathAnsi);
    if (found != cache.end() && (!expected || found->second == expected)) {
        cache.erase(found);
    }
}

void MmeEngineRetireUnusedEffects()
{
    // The first binding uses the compiled effect itself. Keeping that cache entry
    // alive after its last user would keep the old scene's render targets too.
    auto& cache = EffectCacheRef();
    for (auto it = cache.begin(); it != cache.end();) {
        const auto& effect = it->second;
        if (effect && effect->assigned && effect.use_count() == 1)
            it = cache.erase(it);
        else
            ++it;
    }
    auto& textures = TextureCacheRef();
    for (auto it = textures.begin(); it != textures.end();) {
        if (it->second.expired())
            it = textures.erase(it);
        else
            ++it;
    }
}

void MmeEngineClearCaches()
{
    EffectCacheRef().clear();
    TextureCacheRef().clear();
}

FileTexture MmeEngineFindCachedTexture(const TextureFileKey& key)
{
    auto& cache = TextureCacheRef();
    const auto it = cache.find(key);
    return it == cache.end() ? nullptr : it->second.lock();
}

FileTexture MmeEngineCacheTexture(const TextureFileKey& key, IDirect3DBaseTexture9* texture)
{
    FileTexture owned(texture, [](IDirect3DBaseTexture9* value) { value->Release(); });
    TextureCacheRef().insert_or_assign(key, owned);
    return owned;
}

} // namespace mme
