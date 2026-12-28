#pragma once

#include "scene_fixture.hpp"

#include <dshow.h>
#include <vfw.h>
#include <wrl/client.h>

namespace {

// Activate the application's manifest with one private copy of the selected push source.
struct RecordingContext {
    RecordingContext() = default;
    RecordingContext(const RecordingContext&) = delete;
    RecordingContext& operator=(const RecordingContext&) = delete;

    std::filesystem::path directory;
    HANDLE manifest = INVALID_HANDLE_VALUE;
    ULONG_PTR cookie = 0;
    bool initialized = false;

    void Activate(const wchar_t* appExe, const wchar_t* filter) {
        wchar_t temp[MAX_PATH], unique[MAX_PATH];
        Check(GetTempPathW(MAX_PATH, temp) && GetTempFileNameW(temp, L"mds", 0, unique),
              "temporary manifest directory");
        Check(DeleteFileW(unique) && CreateDirectoryW(unique, nullptr), "prepare manifest directory");
        directory = unique;
        const auto exe = directory / L"MikuDanceStudio.exe";
        std::filesystem::copy_file(appExe, exe);
        std::filesystem::create_directory(directory / L"Data");
        std::filesystem::copy_file(filter, directory / L"Data/MMDxShow.dll");
        ACTCTXW context{};
        context.cbSize = sizeof context;
        context.dwFlags = ACTCTX_FLAG_RESOURCE_NAME_VALID;
        context.lpSource = exe.c_str();
        context.lpResourceName = MAKEINTRESOURCEW(1);
        manifest = CreateActCtxW(&context);
        Check(manifest != INVALID_HANDLE_VALUE && ActivateActCtx(manifest, &cookie),
              "app COM manifest");
        Check(SUCCEEDED(CoInitialize(nullptr)), "COM initialization");
        AVIFileInit();
        initialized = true;
    }

    ~RecordingContext() {
        if (initialized) {
            AVIFileExit();
            CoUninitialize();
        }
        if (cookie)
            DeactivateActCtx(0, cookie);
        if (manifest != INVALID_HANDLE_VALUE)
            ReleaseActCtx(manifest);
        if (!directory.empty()) {
            std::error_code ignored;
            std::filesystem::remove_all(directory, ignored);
        }
    }
};

void RegisterRecordingWindow() {
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = RecWndProc;
    wc.lpszClassName = L"RecWindow";
    Check(RegisterClassW(&wc) != 0, "register recording window");
}

template <class Pixel>
void CheckRecordedVideo(const std::filesystem::path& path, LONG width, LONG height, LONG length,
                        Pixel expectedPixel) {
    Microsoft::WRL::ComPtr<IAVIStream> stream;
    Check(AVIStreamOpenFromFileW(&stream, path.c_str(), streamtypeVIDEO, 0, OF_READ, nullptr) == S_OK,
          "open recorded video");
    BITMAPINFOHEADER header{};
    LONG bytes = sizeof header;
    Check(AVIStreamLength(stream.Get()) == length &&
              AVIStreamReadFormat(stream.Get(), 0, &header, &bytes) == S_OK &&
              header.biCompression == BI_RGB && header.biBitCount == 32 &&
              header.biWidth == width && header.biHeight == height,
          "recorded video dimensions, format and frame count");
    std::vector<DWORD> pixels(width * height);
    const LONG frameBytes = static_cast<LONG>(pixels.size() * sizeof(DWORD));
    for (LONG frame = 0; frame < length; ++frame) {
        Check(AVIStreamRead(stream.Get(), frame, 1, pixels.data(), frameBytes, &bytes, nullptr) == S_OK &&
                  bytes == frameBytes, "read uncompressed frame");
        for (LONG y = 0; y < height; ++y) {
            for (LONG x = 0; x < width; ++x) {
                const DWORD actual = pixels[(height - 1 - y) * width + x];
                const DWORD expected = expectedPixel(frame, x, y);
                if ((actual ^ expected) & 0xffffff) {
                    std::fprintf(stderr, "frame %ld pixel (%ld,%ld): %08lx vs %08lx\n",
                                 frame, x, y, actual, expected);
                    Check(false, "recorded RGB differs from expected pixels");
                }
            }
        }
    }
}

} // namespace
