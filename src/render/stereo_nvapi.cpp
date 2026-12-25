#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <d3d9.h>

#include <cstdint>
#include <utility>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"

namespace mikudancestudio {
namespace {

using QueryInterface = void*(__cdecl*)(std::uint32_t);

constexpr std::uint32_t kNvapiInitializeId = 0x0150E828u;
constexpr std::uint32_t kNvapiStereoCreateHandleId = 0xAC7E37F4u;
constexpr std::uint32_t kNvapiStereoDestroyHandleId = 0x3A153134u;
constexpr std::uint32_t kNvapiStereoReverseBlitControlId = 0x3CD58F89u;
constexpr std::uint32_t kNvapiStereoIsActivatedId = 0x1FB0BC30u;
constexpr std::uint32_t kNvapiStereoActivateId = 0xF6A1AD68u;
constexpr std::uint32_t kNvapiStereoSetConvergenceId = 0x3DD6B54Bu;
constexpr std::uint32_t kNvapiStereoCreateConfigurationProfileRegistryKeyId = 0xBE7692ECu;
constexpr std::uint32_t kNvapiStereoEnableId = 0x239C4545u;
constexpr int kDx9RegistryProfile = 1;

struct NvapiLibrary {
    HMODULE module = nullptr;
    QueryInterface query = nullptr;

    ~NvapiLibrary() {
        if (module)
            FreeLibrary(module);
    }

    bool Initialize() {
        if (!module) {
            module = LoadLibraryA(sizeof(void*) == 8 ? "nvapi64.dll" : "nvapi.dll");
            if (!module)
                return false;
            query =
                reinterpret_cast<QueryInterface>(GetProcAddress(module, "nvapi_QueryInterface"));
        }
        using InitializeFn = int(__cdecl*)();
        auto initialize =
            query ? reinterpret_cast<InitializeFn>(query(kNvapiInitializeId)) : nullptr;
        if (initialize && initialize() == 0)
            return true;
        query = nullptr;
        FreeLibrary(std::exchange(module, nullptr));
        return false;
    }
};

NvapiLibrary nvapi;

template <typename Fn> Fn Resolve(std::uint32_t id) {
    return nvapi.query ? reinterpret_cast<Fn>(nvapi.query(id)) : nullptr;
}

bool ActivateStereo(D3DRenderer* wrapper) {
    void* handle = wrapper->stereoHandle;
    if (handle == nullptr)
        return false;
    using IsActivated = int(__cdecl*)(void*, std::uint8_t*);
    using Activate = int(__cdecl*)(void*);
    auto isActivated = Resolve<IsActivated>(kNvapiStereoIsActivatedId);
    auto activate = Resolve<Activate>(kNvapiStereoActivateId);
    std::uint8_t active = 0;
    if (isActivated != nullptr)
        isActivated(handle, &active);
    return active != 0 || (activate != nullptr && activate(handle) == 0);
}

void SetStereoConvergence(D3DRenderer* wrapper, float value) {
    void* handle = wrapper->stereoHandle;
    using SetConvergence = int(__cdecl*)(void*, float);
    auto set = Resolve<SetConvergence>(kNvapiStereoSetConvergenceId);
    if (handle != nullptr && set != nullptr)
        set(handle, value);
}

} // namespace

bool CreateStereoHandle(D3DRenderer& renderer) {
    using CreateHandle = int(__cdecl*)(IUnknown*, void**);
    auto create = Resolve<CreateHandle>(kNvapiStereoCreateHandleId);
    void* handle = nullptr;
    if (!create || create(renderer.device, &handle) != 0)
        return false;
    renderer.stereoHandle = handle;
    return handle != nullptr;
}

void DestroyStereoHandle(D3DRenderer& renderer) {
    if (!renderer.stereoHandle)
        return;
    using DestroyHandle = int(__cdecl*)(void*);
    if (auto destroy = Resolve<DestroyHandle>(kNvapiStereoDestroyHandleId))
        destroy(renderer.stereoHandle);
    renderer.stereoHandle = nullptr;
}

void SetStereoReverseBlit(D3DRenderer& renderer, bool enabled) {
    using ReverseBlit = int(__cdecl*)(void*, unsigned);
    auto control = Resolve<ReverseBlit>(kNvapiStereoReverseBlitControlId);
    if (control && renderer.stereoHandle)
        control(renderer.stereoHandle, enabled);
}

bool InitializeStereoDriver() {
    if (!nvapi.Initialize())
        return false;

    using CreateProfile = int(__cdecl*)(int);
    const auto createProfile =
        Resolve<CreateProfile>(kNvapiStereoCreateConfigurationProfileRegistryKeyId);
    if (!createProfile || createProfile(kDx9RegistryProfile) != 0)
        return false;

    using EnableStereo = int(__cdecl*)();
    const auto enableStereo = Resolve<EnableStereo>(kNvapiStereoEnableId);
    return enableStereo && enableStereo() == 0;
}

void UpdateFrameStereo(MMDApp* app) {
    D3DRenderer* wrapper = app->Renderer();
    if (wrapper == nullptr || wrapper->stereoEnabled == 0)
        return;
    if (app->state.stereoActivated == 0 && app->state.recordFullscreenActive != 0) {
        app->state.stereoActivated = ActivateStereo(wrapper) ? 1 : 0;
    }
    if (app->state.stereoActivated != 0)
        SetStereoConvergence(wrapper, -app->CameraDistance());
}

} // namespace mikudancestudio
