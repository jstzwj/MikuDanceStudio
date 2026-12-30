// Run from a private copy of the application directory prepared by the audit script.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#include <commdlg.h>
#include <timeapi.h>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <sstream>
#include <string_view>
#include <stdexcept>
#include <vector>

#include "../src/main/frame_loop.hpp"
#include "../src/render/capture.hpp"
#include "../src/window/file_dialog.hpp"
#include "../src/render/device_lifecycle.hpp"
#include "mikudancestudio/dshow_recorder.hpp"
#include "mikudancestudio/globals.hpp"
#include "mikudancestudio/menu_commands.h"
#include "mikudancestudio/ported_funcs.hpp"
#include "material_bind.h"
#include "mme_context.h"
#include "mme_globals.h"
#include "mme_host_api.h"
#include "mme_log.h"
#ifdef MDS_RECORDING_STACKS
#include "recording_stacks.hpp"
#endif
#ifdef MDS_RECORDING_TARGETS
#include "recording_target_device.hpp"
#endif

namespace {
using namespace mikudancestudio;

void Check(bool ok, const char* what) {
    if (!ok)
        throw std::runtime_error(what);
}

// Report bytes in live blocks separately from Windows' private commit. The
// allocator can retain committed pages long after returning a block to a bin.
struct BusyBlocks {
    size_t bytes = 0;
    size_t count = 0;
    BusyBlocks() {
        HANDLE heap = GetProcessHeap();
        PROCESS_HEAP_ENTRY entry{};
        Check(HeapLock(heap) != FALSE, "lock process heap");
        while (HeapWalk(heap, &entry)) {
            if (entry.wFlags & PROCESS_HEAP_ENTRY_BUSY) {
                bytes += entry.cbData;
                ++count;
            }
        }
        const auto status = GetLastError();
        HeapUnlock(heap);
        Check(status == ERROR_NO_MORE_ITEMS, "walk process heap");
    }
};

void Sample(const char* phase, int iteration, MMDApp& app) {
    Check(app.Recorder() != nullptr, "missing recorder");
    const auto& rec = *app.Recorder();
    Check(!app.RecordingWindow(), "recording window still open");
    Check(!app.CaptureRenderTarget(), "recording render target still held");
    Check(!app.CaptureSystemSurface(), "readback surface still held");
    Check(!app.CaptureReadbackPixels(), "readback memory still held");
    Check(!rec.graph && !rec.framePush && !rec.mediaEvent && !rec.mediaControl &&
              !rec.fileWriter && !rec.videoSource && !rec.aviMux, "graph still held");
    size_t instances = 0, targets = 0;
    if (const auto* context = ::mme::g_context) {
        for (const auto& [key, binding] : context->effects.bindings()) {
            if (!binding->sas)
                continue;
            ++instances;
            for (const auto& res : binding->sas->resources)
                if (res.surface)
                    ++targets;
        }
    }
    const auto process = GetCurrentProcess();
    PROCESS_MEMORY_COUNTERS_EX memory{};
    DWORD handles = 0;
    Check(GetProcessMemoryInfo(process, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory),
                               sizeof memory) && GetProcessHandleCount(process, &handles),
          "process counters");
    BusyBlocks busy;
    std::printf("%s,%d,%zu,%zu,%zu,%lu,%lu,%lu,%d,%zu,%zu,%zu",
                phase, iteration, memory.PrivateUsage, busy.bytes, busy.count, handles,
                GetGuiResources(process, GR_GDIOBJECTS), GetGuiResources(process, GR_USEROBJECTS),
                app.Renderer() && app.Renderer()->captureSurface, instances, targets,
                ::mme::g_context ? std::strlen(::mme::MmeGetLogDialogText()) : 0u);
    std::puts("");
    std::fflush(stdout);
}

void Draw(MMDApp& app) {
    MSG message{};
    while (DispatchPendingMessage(message))
        Check(message.message != WM_QUIT, "unexpected quit");
    app.DeltaTime() = 1.0f / 30;
    app.TimeNowLow() = timeGetTime();
    FrameDriver(&app);
}

void WindowCycle(MMDApp& app) {
    auto window = CreateWindowExA(0, "RecWindow", "Recording...", WS_POPUP | WS_CAPTION |
        WS_SYSMENU | WS_MINIMIZEBOX, 100, 100, app.RenderWidth(), app.RenderHeight(),
        nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    Check(window != nullptr, "create recording window");
    ShowWindow(window, SW_SHOW);
    UpdateWindow(window);
    Check(DestroyWindow(window) != FALSE, "destroy recording window");
}

void CodecCycle(MMDApp& app) {
    auto combo = CreateWindowW(L"COMBOBOX", L"", WS_CHILD | CBS_DROPDOWNLIST, 0, 0, 200, 100,
                               app.MainWindow(), nullptr, GetModuleHandleW(nullptr), nullptr);
    Check(combo != nullptr, "create codec selector");
    const auto row = FillCodecCombo(app.Recorder(), combo, 1);
    DestroyWindow(combo);
    TeardownDShowGraph(app.Recorder());
    Check(row >= 0, "list codecs");
}

void GraphCycle(MMDApp& app) {
    BITMAPINFOHEADER format{};
    format.biSize = sizeof format;
    format.biWidth = app.RenderWidth();
    format.biHeight = app.RenderHeight();
    format.biPlanes = 1;
    format.biBitCount = 32;
    format.biSizeImage = format.biWidth * format.biHeight * 4;
    std::vector<DWORD> pixels(format.biSizeImage / 4);
    auto* rec = app.Recorder();
    Check(BuildRecordingGraph(rec, app.MainWindow(), 1, app.AviOutputPath(), format, 30, nullptr, 0),
          "build recording graph");
    // Leave frame stepping off. A pending WM_PAINT can run the frame driver,
    // which would otherwise read back a second image during this graph-only pass.
    bool submitted = true;
    for (int i = 0; i < 7 && submitted; ++i) {
        submitted = rec->framePush->StartStreaming(reinterpret_cast<DWORD_PTR>(pixels.data())) == S_OK;
        BYTE ready = 0;
        const auto deadline = GetTickCount64() + 10000;
        while (submitted && rec->framePush->GetStreamingState(&ready) == S_OK &&
               !ready && GetTickCount64() < deadline)
            Sleep(1);
        submitted = submitted && ready;
    }
    TeardownDShowGraph(rec);
    Check(submitted, "graph submission");
}

void CaptureCycle(MMDApp& app) {
    auto& renderer = *app.Renderer();
    Check(capture::BindTarget(renderer), "bind capture surface");
    Check(capture::RestoreTarget(renderer), "restore back buffer");
    for (int i = 0; i < 7; ++i)
        Check(RecordingReadbackPass(&app), "read back capture");
    ReleaseRecordingBuffers(app);
}

void CancelSaveDialog(MMDApp& app) {
    files::Path path{};
    const auto id = SetTimer(nullptr, 0, 250, [](HWND, UINT, UINT_PTR, DWORD) {
        HWND dialog = GetActiveWindow();
        if (dialog && GetWindow(dialog, GW_OWNER) == g_Block->MainWindow() &&
            GetDlgItem(dialog, IDCANCEL))
            PostMessageW(dialog, WM_COMMAND, IDCANCEL, 0);
    });
    Check(id != 0, "start dialog timer");
    const bool accepted = files::ChooseOutput(app, files::Output::Video, path);
    KillTimer(nullptr, id);
    Check(!accepted && !CommDlgExtendedError(), "expected file dialog cancellation");
}

void RecordCycle(MMDApp& app) {
    StartAviRecordWindow(&app);
    Check(app.RecordingWindow() && app.Recorder()->framePush, "start AVI recording");
    for (int i = 0; i < 32 && app.RecordingWindow(); ++i)
        Draw(app);
    Check(!app.RecordingWindow() && !app.FrameStepPlayback() && !app.PlaybackActive(),
          "return to editor");
    const auto samples = (7 * static_cast<unsigned>(app.AviRecordFps()) + 29) / 30;
    Check(std::filesystem::file_size(app.AviOutputPath()) >=
              4ull * samples * app.RenderWidth() * app.RenderHeight(), "incomplete AVI");
    Draw(app);
}

void PrepareEditor(MMDApp& app) {
    app.MilliToSec() = 0.001f;
    ::mme::g_autoReload = false;
    auto window = app.MainWindow();
    auto menu = GetMenu(window);
    if (!(GetMenuState(menu, MDS_CMD_PHYSICS_DISABLED, MF_BYCOMMAND) & MF_CHECKED))
        SendMessageW(window, WM_COMMAND, MDS_CMD_PHYSICS_DISABLED, 0);
    if (GetMenuState(menu, MDS_CMD_TOGGLE_ANTIALIASING, MF_BYCOMMAND) & MF_CHECKED)
        SendMessageW(window, WM_COMMAND, MDS_CMD_TOGGLE_ANTIALIASING, 0);
    app.AviRecordStartFrame() = 0;
    app.AviRecordEndFrame() = 6;
    app.AviRecordFps() = 30;
    app.AviIncludeWave() = 0;
    app.AviStereoOutput() = 0;
    app.AviStereoWidthMultiplier() = 1;
    for (int i = 0; i < 4; ++i)
        Draw(app);
#ifndef MDS_RECORDING_TARGETS
    Check(::mme::g_context != nullptr, "initialize MMEffect");
#endif
}

void Run(MMDApp& app, int rounds, const wchar_t* phase, const std::filesystem::path& directory,
         const std::vector<int>& rates = {}) {
    const auto movie = directory / L"audit.avi";
    Check(!std::filesystem::exists(movie), "use an empty recording directory");
    Check(movie.native().size() < 256, "recording directory too long");
    wcscpy_s(app.AviOutputPath(), 256, movie.c_str());
    std::puts("phase,iteration,private,heap_bytes,heap_blocks,handles,gdi,user,cached_surface,instances,targets,log_bytes");
    const auto measure = [&](const char* name, auto operation) {
        if (phase && std::filesystem::path(name) != phase)
            return;
#ifdef MDS_RECORDING_STACKS
        recording_stacks::Start();
#endif
        for (int i = 0; i <= rounds; ++i) {
            operation(app);
            Sample(name, i, app);
#ifdef MDS_RECORDING_STACKS
            if (!i || i == rounds / 2 || i == rounds)
                recording_stacks::Snapshot(!i ? "warm" : i == rounds ? "last" : "middle");
#endif
        }
    };
    measure("editor", [](MMDApp& a) { for (int i = 0; i < 7; ++i) Draw(a); });
    measure("window", WindowCycle);
    measure("codecs", CodecCycle);
    measure("graph", GraphCycle);
    measure("readback", CaptureCycle);
    int clip = 0;
    measure("record", [&](MMDApp& a) {
        if (!rates.empty())
            a.AviRecordFps() = static_cast<float>(rates.at(clip));
        RecordCycle(a);
        if (!rates.empty() && clip < rounds) {
            const auto completed = directory / ("audit-" + std::to_string(clip) + ".avi");
            Check(!std::filesystem::exists(completed), "use an empty recording directory");
            std::filesystem::rename(movie, completed);
        }
        ++clip;
    });
    measure("save", CancelSaveDialog);
    // Let shell workers and COM timers run before the final sample.
    const auto start = GetTickCount64();
    for (int seconds : {1, 5, 15}) {
        while (GetTickCount64() - start < seconds * 1000ull) {
            if (app.Renderer()) {
                Draw(app);
            } else if (app.MainWindow()) {
                MSG message{};
                while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                    TranslateMessage(&message);
                    DispatchMessageW(&message);
                }
            }
            Sleep(40);
        }
        Sample("settled", seconds, app);
    }
#ifdef MDS_RECORDING_STACKS
    recording_stacks::Snapshot("settled", true);
#endif
}
}

int wmain(int argc, wchar_t** argv) {
#if defined(MDS_RECORDING_TARGETS)
    const bool pixels = argc > 6 && !wcscmp(argv[argc - 1], L"--pixels");
    if (pixels)
        --argc;
    const bool writers = pixels && argc > 6 && !wcscmp(argv[argc - 1], L"--writers");
    if (writers)
        --argc;
    if ((argc != 6 && argc != 7) || wcscmp(argv[3], L"record"))
        return 2;
    std::vector<int> rates;
    std::wistringstream sequence(argv[4]);
    for (std::wstring value; std::getline(sequence, value, L',');) {
        if (value != L"24" && value != L"30" && value != L"60")
            return 2;
        rates.push_back(_wtoi(value.c_str()));
    }
    if (rates.empty() || std::wstring_view(argv[4]).back() == L',')
        return 2;
#elif defined(MDS_RECORDING_STACKS)
    if (argc != 6 || (wcscmp(argv[4], L"handles") && wcscmp(argv[4], L"heap")))
        return 2;
    try {
        recording_stacks::Install(argv[4], argv[5]);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
#else
    if (argc != 3 && argc != 4)
        return 2;
#endif
    const int rounds = _wtoi(argv[2]);
    if (rounds < 2 || rounds > 1000)
        return 2;
#ifdef MDS_RECORDING_TARGETS
    if (rates.size() != 1 && rates.size() != static_cast<size_t>(rounds + 1))
        return 2;
#endif
    // The isolated graph and file dialog don't need a renderer. Neither
    // operation should pay the startup cost of the editor or the plug-ins.
    if (argv[3] && (!wcscmp(argv[3], L"graph") || !wcscmp(argv[3], L"save"))) {
        auto app = std::make_unique<MMDApp>();
        int width = 0, height = 0;
        if (swscanf_s(argv[1], L"%dx%d", &width, &height) != 2 ||
            width <= 0 || width > 8192 || height <= 0 || height > 8192)
            return 2;
        DShowRecorder recorder{};
        app->Recorder() = &recorder;
        app->RenderWidth() = width;
        app->RenderHeight() = height;
        if (FAILED(CoInitialize(nullptr)))
            return 1;
        int result = 0;
        try {
            auto directory = std::filesystem::current_path();
            if (!wcscmp(argv[3], L"save")) {
                g_Block = app.get();
                Check(directory.native().size() < 256, "dialog directory too long");
                wcscpy_s(app->ExeDir(), 256, directory.c_str());
                app->EnglishUI() = 1;
                app->MainWindow() = CreateWindowW(L"STATIC", L"AVI dialog audit", WS_POPUP,
                                                  0, 0, 1, 1, nullptr, nullptr, nullptr, nullptr);
                Check(app->MainWindow() != nullptr, "create file dialog owner");
            }
            Run(*app, rounds, argv[3], directory);
        } catch (const std::exception& error) {
            std::fprintf(stderr, "%s\n", error.what());
            result = 1;
        }
        if (app->MainWindow())
            DestroyWindow(app->MainWindow());
        g_Block = nullptr;
        TeardownDShowGraph(&recorder);
        CoUninitialize();
        return result;
    }
    if (!std::filesystem::is_regular_file(argv[1]))
        return 2;
    HINSTANCE instance = GetModuleHandleW(nullptr);
    MmeHostInitializeRuntime(instance);
    auto app = std::make_unique<MMDApp>();
    g_Block = app.get();
    app->state = MMDAppState{};
    app->InitDefaults();
    wcscpy_s(app->state.envFileName, argv[1]);
    int status = 0;
#ifdef MDS_RECORDING_TARGETS
    std::unique_ptr<RecordingTargetDevice> trace;
    std::unique_ptr<NativeMmeOracle> native;
#endif
    try {
#ifdef MDS_RECORDING_TARGETS
        if (argc == 7)
            native = std::make_unique<NativeMmeOracle>(argv[6]);
        trace = std::make_unique<RecordingTargetDevice>(app->RecordingWindow(), argv[5], pixels, writers);
        SetMmeOracle(native.get(), trace.get());
#endif
        Check(InitMainWindowAndD3D(app.get(), instance, SW_SHOWNORMAL) == WindowStartup::Ready,
              "start application");
        PrepareEditor(*app);
#ifdef MDS_RECORDING_TARGETS
        app->AviRecordFps() = static_cast<float>(rates.front());
        if (rates.size() == 1)
            rates.clear();
        Run(*app, rounds, argv[3], app->ExeDir(), rates);
#else
        Run(*app, rounds, argv[3], app->ExeDir());
#endif
#ifdef MDS_RECORDING_TARGETS
        trace->checkpoint("before_reset");
        Check(PostDeviceReset(app.get()), "reset recording device");
        Draw(*app);
        trace->checkpoint("restored");
#endif
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        status = 1;
    }
    ShutdownCleanup(app.get());
    g_Block = nullptr;
    app.reset();
    MmeHostShutdownRuntime();
#ifdef MDS_RECORDING_TARGETS
    SetMmeOracle(nullptr);
    if (!status) {
        try {
            trace->checkpoint("shutdown");
            native.reset();
            trace->finish();
        } catch (const std::exception& error) {
            std::fprintf(stderr, "%s\n", error.what());
            return 1;
        }
    }
#endif
    return status;
}
