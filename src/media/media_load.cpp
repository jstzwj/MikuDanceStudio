#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikudancestudio/menu_commands.h"
#include <Windows.h>
#include <d3d9.h>
#include <vfw.h>

#include <cstdint>
#include <memory>
#include <utility>
#include <wrl/client.h>
#include <cwchar>

#include <fcntl.h>
#include <io.h>
#include <share.h>
#include <sys/stat.h>

#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/scene_ownership.hpp"
#include "../render/background_quad.hpp"

namespace mikudancestudio {
namespace {

// 0x52BA94: "Load AVI data"
static const char kMsgAviCaptionJp[] = "AVI\x83\x66\x81\x5B\x83\x5E\x93\xC7\x8D\x9E";
static const char kMsgAviOpenFailJp[] =
    "AVI\x83\x74\x83\x40\x83\x43\x83\x8B\x82\xAA\x93\xC7\x82\xDD\x8D\x9E"
    "\x82\xDF\x82\xDC\x82\xB9\x82\xF1";
static const char kMsgAviOpenFail2Jp[] =
    "AVI\x83\x74\x83\x40\x83\x43\x83\x8B\x82\xF0\x93\xC7\x82\xDD\x8D\x9E"
    "\x82\xDF\x82\xDC\x82\xB9\x82\xF1";
static const char kMsgAviInfoFailJp[] =
    "AVIFILEINFO\x82\xF0\x93\xC7\x82\xDD\x8D\x9E\x82\xDF\x82\xDC\x82\xB9"
    "\x82\xF1";
static const char kMsgAviGetStreamFailJp[] = "AVIFileGetStream\x8E\xB8\x94\x73";
static const char kMsgAviStreamInfoFailJp[] = "AVIStreamInfo\x8E\xB8\x94\x73";
static const char kMsgBmpFailJp[] =
    "BMP\x83\x74\x83\x40\x83\x43\x83\x8B\x82\xF0\x93\xC7\x82\xDD\x8D\x9E"
    "\x82\xDF\x82\xDC\x82\xB9\x82\xF1\x82\xC5\x82\xB5\x82\xBD";
static const char kMsgBmpCaptionJp[] = "BMP\x83\x74\x83\x40\x83\x43\x83\x8B"
                                       "\x93\xC7\x8D\x9E";

bool CanOpenPicture(const wchar_t* path) {
    int file;
    if (_wsopen_s(&file, path, _O_RDONLY | _O_BINARY, _SH_DENYNO, _S_IREAD) != 0)
        return false;
    _close(file);
    return true;
}

void FitBackground(MMDApp& app, int width, int height, float& scale, std::int32_t& y) {
    const auto& area = app.ViewportRect();
    const auto halfHeight = (area.bottom - area.top) / 2;
    const BackgroundScalar ratio = app.Renderer()->viewScale;
    const BackgroundScalar span = (area.right - area.left) / ratio;
    scale = static_cast<float>(span * kBackgroundScale / width);
    const auto drawnHeight = static_cast<BackgroundScalar>(height) * scale * ratio / kBackgroundScale;
    y = static_cast<std::int32_t>(halfHeight - drawnHeight * 0.5f);
}

bool ReadPictureTexture(MMDApp& app, D3DXIMAGE_INFO& info) {
    if (auto* previous = std::exchange(app.PictureBackgroundTexture(), nullptr))
        previous->Release();
    auto* device = app.Renderer()->device;
    constexpr UINT defaultFilter = 0xFFFFFFFFu;
    for (const UINT size : {1024u, 512u}) {
        Microsoft::WRL::ComPtr<IDirect3DTexture9> texture;
        const auto hr = d3dx::Api::fromFileExW(
            device, app.PictureBackgroundPath(), size, size, size == 1024 ? 0 : 1, 0,
            D3DFMT_UNKNOWN, D3DPOOL_MANAGED, defaultFilter, defaultFilter, 0, &info, nullptr,
            &texture);
        if (hr == D3D_OK && texture) {
            app.PictureBackgroundTexture() = texture.Detach();
            return true;
        }
    }
    return false;
}

} // namespace

void LoadAviFile(MMDApp* app) {
    using Microsoft::WRL::ComPtr;
    auto& scene = *app;
    CloseSceneVideo(scene);
    auto& paths = scene.PathWorkspace();
    ResolveUserFilePath(paths, scene.AviBackgroundPath());
    const auto fail = [&](const char* english, const char* japanese) {
        ClearVideoBackground(scene);
        MessageBoxA(scene.MainWindow(), scene.EnglishUI() ? english : japanese,
                    scene.EnglishUI() ? "open AVI file" : kMsgAviCaptionJp, MB_OK);
    };

    ComPtr<IAVIFile> file;
    if (AVIFileOpenW(&file, paths.resolvedPath, OF_READ | OF_SHARE_DENY_NONE, nullptr) != AVIERR_OK)
        return fail("Cannot open AVI file!!", kMsgAviOpenFailJp);
    wcscpy_s(scene.AviBackgroundPath(), 256, paths.resolvedPath);
    AVIFILEINFOA info{};
    if (AVIFileInfoA(file.Get(), &info, sizeof info) != AVIERR_OK)
        return fail("Cannot read AVIFILEINFO!!", kMsgAviInfoFailJp);

    ComPtr<IAVIStream> video;
    WORD priority = 0;
    for (DWORD index = 0; index < info.dwStreams; ++index) {
        ComPtr<IAVIStream> stream;
        if (AVIFileGetStream(file.Get(), &stream, 0, index) != AVIERR_OK)
            return fail("Failed AVIFileGetStream", kMsgAviGetStreamFailJp);
        AVISTREAMINFOA streamInfo{};
        if (AVIStreamInfoA(stream.Get(), &streamInfo, sizeof streamInfo) != AVIERR_OK)
            return fail("Failed AVIStreamInfo", kMsgAviStreamInfoFailJp);
        if (streamInfo.fccType == streamtypeVIDEO && (!video || streamInfo.wPriority < priority)) {
            video = std::move(stream);
            priority = streamInfo.wPriority;
        }
    }
    if (!video)
        return fail("Cannot open AVI file", kMsgAviOpenFail2Jp);

    std::unique_ptr<IGetFrame, decltype(&AVIStreamGetFrameClose)> reader(
        AVIStreamGetFrameOpen(video.Get(), nullptr), AVIStreamGetFrameClose);
    if (!reader)
        return fail("Cannot open AVI file", kMsgAviOpenFail2Jp);
    const auto start = AVIStreamStart(video.Get());
    const auto length = AVIStreamLength(video.Get());
    const auto frameMs = AVIStreamSampleToTime(video.Get(), 1);
    const auto* header = static_cast<BITMAPINFOHEADER*>(AVIStreamGetFrame(reader.get(), 0));
    if (!header || header->biWidth <= 0 || header->biHeight <= 0 ||
        start < 0 || length <= 0 || start > LONG_MAX - length)
        return fail("Cannot open AVI file", kMsgAviOpenFail2Jp);

    scene.AviFile() = file.Detach();
    scene.AviStream() = video.Detach();
    scene.AviFrameReader() = reader.release();
    scene.AviStreamStartFrame() = start;
    scene.AviStreamEndFrame() = start + length;
    scene.AviUsesThirtyFpsTiming() = frameMs == 33;
    scene.AviFrameWidth() = header->biWidth;
    scene.AviFrameHeight() = header->biHeight;
    scene.AviOffsetX() = 0;
    FitBackground(scene, header->biWidth, header->biHeight, scene.AviScale(), scene.AviOffsetY());
    CheckMenuItem(GetMenu(scene.MainWindow()), MDS_CMD_TOGGLE_BACKGROUND_VIDEO, MF_CHECKED);
    if (auto* surface = std::exchange(scene.AviBackgroundSurface(), nullptr))
        surface->Release();
    scene.AviBackgroundEnabled() = 1;
    AviBgOverlayRefresh(app);
}

void LoadBackgroundPicture(MMDApp* app) {
    auto& scene = *app;
    auto& paths = scene.PathWorkspace();
    auto* path = scene.PictureBackgroundPath();
    ResolveUserFilePath(paths, path);
    const auto fail = [&] {
        MessageBoxA(scene.MainWindow(), scene.EnglishUI() ? "Cannot open BMP file" : kMsgBmpFailJp,
                    scene.EnglishUI() ? "open BMP file" : kMsgBmpCaptionJp, MB_OK);
        path[0] = L'\0';
    };
    // A missing file leaves the previous texture intact. Decoding replaces it.
    if (!CanOpenPicture(paths.resolvedPath))
        return fail();
    wcscpy_s(path, 256, paths.resolvedPath);
    D3DXIMAGE_INFO info{};
    if (!ReadPictureTexture(scene, info))
        return fail();

    scene.PictureWidth() = info.Width;
    scene.PictureHeight() = info.Height;
    scene.PictureOffsetX() = 0;
    FitBackground(scene, info.Width, info.Height, scene.PictureScale(), scene.PictureOffsetY());
    scene.PictureBackgroundEnabled() = 1;
    CheckMenuItem(GetMenu(scene.MainWindow()), MDS_CMD_TOGGLE_BACKGROUND_IMAGE, MF_CHECKED);
    PicBgOverlayRefresh(app);
}

} // namespace mikudancestudio
