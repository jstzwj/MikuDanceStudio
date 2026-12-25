#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"

#include <cstdio>
#include <cstring>
#include <locale.h>
#include <memory>

using namespace mikudancestudio;

int wmain(int argc, wchar_t** argv) {
    HMODULE fixture = argc == 2 ? LoadLibraryW(argv[1]) : nullptr;
    if (!fixture)
        return 1;
    auto configure =
        reinterpret_cast<void(__cdecl*)(char)>(GetProcAddress(fixture, "ConfigureProbe"));
    auto calls = reinterpret_cast<const char*(__cdecl*)()>(GetProcAddress(fixture, "ProbeCalls"));
    if (!configure || !calls)
        return 1;

    const struct {
        char failure;
        const char* expectedCalls;
        unsigned char enabled;
    } cases[] = {{'I', "I", false}, {'P', "IP", false}, {'E', "IPE", false}, {0, "IPE", true}};
    int failures = 0;
    for (const auto& test : cases) {
        configure(test.failure);
        auto renderer = std::make_unique<D3DRenderer>();
        renderer->stereoEnabled = !test.enabled;
        RendererInit(renderer.get());
        if (std::strcmp(calls(), test.expectedCalls) || renderer->stereoEnabled != test.enabled) {
            std::fprintf(stderr, "expected calls %s, enabled %d; got %s, enabled %u\n",
                         test.expectedCalls, test.enabled, calls(),
                         unsigned(renderer->stereoEnabled));
            ++failures;
        }
        for (auto locale : renderer->localeTable)
            if (locale)
                _free_locale(locale);
    }
    for (char failure : {'C', char(0)}) {
        configure(failure);
        auto app = std::make_unique<MMDApp>();
        app->state = {};
        auto* renderer = app->Renderer() = new D3DRenderer{};
        RendererInit(renderer);
        if (CreateStereoHandle(*renderer) != (failure == 0))
            ++failures;
        SetStereoReverseBlit(*renderer, true);
        SetStereoReverseBlit(*renderer, false);
        ShutdownCleanup(app.get());
        ShutdownCleanup(app.get());
        if (std::strcmp(calls(), failure ? "IPEC" : "IPECBbD"))
            ++failures;
    }
    FreeLibrary(fixture);
    return failures ? 1 : 0;
}
