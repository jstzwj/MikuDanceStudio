#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <timeapi.h> // timeGetTime (excluded by WIN32_LEAN_AND_MEAN)

#include <cstdint>
#include <cwchar>
#include <cstdio>
#include <memory>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#ifdef MIKUDANCESTUDIO_MME_EMBEDDED
#include "mme_host_api.h"
#endif

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nShowCmd) {
    using namespace mikudancestudio;

    (void)hPrevInstance;

#ifdef MIKUDANCESTUDIO_MME_EMBEDDED
    struct EffectRuntime {
        explicit EffectRuntime(HINSTANCE instance) { MmeHostInitializeRuntime(instance); }
        ~EffectRuntime() { MmeHostShutdownRuntime(); }
    } effectRuntime(hInstance);
#endif

    const auto destroyApp = [](MMDApp* app) {
        ShutdownCleanup(app);
        g_Block = nullptr;
        delete app;
    };
    std::unique_ptr<MMDApp, decltype(destroyApp)> app(new MMDApp(), destroyApp);
    g_Block = app.get();
    app->state = MMDAppState{};
    app->InitDefaults();

    auto& startupPath = app->state.envFileName;
    ConvertAnsiToWide(app->Renderer(), lpCmdLine, startupPath, _countof(startupPath));

    const auto startup = InitMainWindowAndD3D(app.get(), hInstance, nShowCmd);
    if (startup != WindowStartup::Ready)
        return startup == WindowStartup::ControlsFailed ? 1 : 0;

    MSG msg;
    std::uint64_t previousTick = timeGetTime();
    app->MilliToSec() = 0.001f;

    PeekMessageA(&msg, nullptr, 0, 0, 0); // PM_NOREMOVE prime, original arg set
#ifdef MIKUDANCESTUDIO_DIAG
    // DIAG(fps): once per second append loop/pump/sleep statistics to the
    // file named by MIKUDANCESTUDIO_PUMP_STATS.  Purely observational -
    // the loop below is untouched when the variable is unset.
    char pumpStatsPath[MAX_PATH]{};
    std::FILE* pumpStats = nullptr;
    if (GetEnvironmentVariableA("MIKUDANCESTUDIO_PUMP_STATS", pumpStatsPath, MAX_PATH) > 0) {
        pumpStats = std::fopen(pumpStatsPath, "a");
    }
    DWORD statsT0 = timeGetTime();
    std::uint64_t statsLoops = 0, statsMsgs = 0, statsPumps = 0;
    double statsSleepMs = 0.0, statsPumpMs = 0.0;
#endif
    while (msg.message != WM_QUIT) { // 18
        if (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
#ifdef MIKUDANCESTUDIO_DIAG
            if (pumpStats != nullptr)
                ++statsMsgs;
#endif
        } else {
            std::uint64_t currentTick = timeGetTime();
            const auto elapsedMs = static_cast<std::int64_t>(currentTick - previousTick);
            const float delta = static_cast<float>(elapsedMs) * 0.001f;
            app->DeltaTime() = delta; // [Block+0xA077C]

            // v14 = 1/fpsLimit - delta (divss + subss, both float);
            // Sleep when cap enabled and positive.
            float sleepSec = 1.0f / app->FpsLimit() - delta;
            if (app->RecordingWindow() == nullptr && sleepSec > 0.0f) {
#ifdef MIKUDANCESTUDIO_DIAG
                DWORD pre = timeGetTime();
#endif
                Sleep(static_cast<DWORD>(sleepSec * 1000.0f));
                currentTick += static_cast<std::int64_t>(sleepSec / 0.001f);
                app->DeltaTime() = sleepSec + app->DeltaTime();
#ifdef MIKUDANCESTUDIO_DIAG
                if (pumpStats != nullptr)
                    statsSleepMs += timeGetTime() - pre;
#endif
            }
            app->TimeNowLow() = static_cast<std::uint32_t>(currentTick);
            app->TimeNowHigh() = static_cast<std::uint32_t>(currentTick >> 32);
            previousTick = currentTick;

#ifdef MIKUDANCESTUDIO_DIAG
            DWORD pumpT0 = pumpStats != nullptr ? timeGetTime() : 0;
#endif
            FrameDriver(app.get());
#ifdef MIKUDANCESTUDIO_DIAG
            if (pumpStats != nullptr) {
                statsPumpMs += timeGetTime() - pumpT0;
                ++statsPumps;
                ++statsLoops;
                DWORD elapsed = timeGetTime() - statsT0;
                if (elapsed >= 1000) {
                    std::fprintf(pumpStats,
                                 "loops=%llu msgs=%llu pump=%llu pumpMs=%.0f "
                                 "sleepMs=%.0f fpsLimit=%.2f\n",
                                 (unsigned long long)statsLoops, (unsigned long long)statsMsgs,
                                 (unsigned long long)statsPumps, statsPumpMs, statsSleepMs,
                                 app->FpsLimit());
                    std::fflush(pumpStats);
                    statsT0 += elapsed;
                    statsLoops = statsMsgs = statsPumps = 0;
                    statsSleepMs = statsPumpMs = 0.0;
                }
            }
#endif
        }
    }
#ifdef MIKUDANCESTUDIO_DIAG
    if (pumpStats != nullptr)
        std::fclose(pumpStats);
#endif

    return static_cast<int>(msg.wParam);
}
