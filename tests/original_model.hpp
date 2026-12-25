#pragma once

#include "scene_fixture.hpp"
#include "original_physics_module.hpp"

namespace {
struct OriginalModelScene {
    OriginalPhysicsModule& module;
    std::unique_ptr<D3DRenderer> renderer = std::make_unique<D3DRenderer>();
    std::unique_ptr<mdl::ModelRecord> model = std::make_unique<mdl::ModelRecord>();
    PhysicsScene scene{};
    OriginalModelScene(OriginalPhysicsModule& binary, Fixture& port,
                       const std::filesystem::path& path, int threads = 4, bool postProcess = false)
        : module(binary) {
        module.RenderWorkers(threads);
        renderer->device = port.device;
        renderer->standardEffectAvailable = postProcess;
#if defined(_M_X64)
        const auto locale = reinterpret_cast<_locale_t (*)(int, const char*)>(
            GetProcAddress(GetModuleHandleW(L"msvcr90.dll"), "_create_locale"));
        for (auto& value : renderer->localeTable)
            value = locale(LC_ALL, "Japanese_Japan.932");
        Check(
            module.Function<bool (*)(PhysicsScene*, D3DRenderer*)>(0x27B0)(&scene, renderer.get()),
            "original scene");
        module.Function<void (*)(mdl::ModelRecord*)>(0xA9610)(model.get());
        std::array<wchar_t, 32768> paths{};
        using Load = bool (*)(mdl::ModelRecord*, HWND, const wchar_t*, D3DRenderer*, unsigned char,
                              unsigned char, PhysicsScene*, void*);
        const auto cwd = std::filesystem::current_path();
        const bool loaded = module.Function<Load>(0xB2670)(
            model.get(), port.window, path.c_str(), renderer.get(), 0, 1, &scene, paths.data());
#else
        const auto locale = module.Function<_locale_t (*)(int, const char*)>(0x10602F);
        for (auto& value : renderer->localeTable)
            value = locale(LC_ALL, "JPN");
        using Scene = bool(__thiscall*)(PhysicsScene*, D3DRenderer*);
        Check(module.Function<Scene>(0x32B0)(&scene, renderer.get()), "original x86 scene");
        module.Function<void(__thiscall*)(mdl::ModelRecord*)>(0xA8DC0)(model.get());
        std::array<wchar_t, 32768> paths{};
        using Load = bool(__thiscall*)(mdl::ModelRecord*, HWND, const wchar_t*, D3DRenderer*, int,
                                       int, int, PhysicsScene*, void*);
        const auto cwd = std::filesystem::current_path();
        const bool loaded = module.Function<Load>(0xBF3E0)(
            model.get(), port.window, path.c_str(), renderer.get(), 1, 0, 1, &scene, paths.data());
#endif
        std::filesystem::current_path(cwd);
        Check(loaded, "original model load");
    }
    ~OriginalModelScene() {
#if defined(_M_X64)
        module.Function<void (*)(mdl::ModelRecord*)>(0xA8D50)(model.get());
        module.Function<void (*)(PhysicsScene*)>(0x2580)(&scene);
        const auto freeLocale = reinterpret_cast<void (*)(_locale_t)>(
            GetProcAddress(GetModuleHandleW(L"msvcr90.dll"), "_free_locale"));
        for (auto value : renderer->localeTable)
            if (value)
                freeLocale(value);
#else
        module.Function<void(__thiscall*)(mdl::ModelRecord*)>(0x8F830)(model.get());
        module.Function<void(__thiscall*)(PhysicsScene*)>(0x30F0)(&scene);
        // The original's static CRT owns these locales; its private heap is
        // destroyed after every original object and CRT callback is released.
#endif
    }
};
} // namespace
