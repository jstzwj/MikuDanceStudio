#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <d3d9.h>
#include <vfw.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdint>

#include "background_quad.hpp"
#include "../media/media_time.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/scene_ownership.hpp"

namespace mikudancestudio {
namespace {

struct OverlayPlacement {
    int x, y;
    float scale;
    int width, height;
};

void RefreshOverlay(MMDApp& app, IDirect3DVertexBuffer9* vertices, const OverlayPlacement& image) {
    const auto* renderer = app.Renderer();
    if (!vertices || !renderer)
        return;
    const auto& area = app.ViewportRect();
    const BackgroundScalar ratio = renderer->viewScale;
    BackgroundScalar sx = 1, sy = 1;
    BackgroundScalar originX = area.left, originY = area.top;
    if (app.RecordingWindow()) {
        const auto width = area.right - area.left;
        const auto height = area.bottom - area.top;
        if (!width || !height)
            return;
        originX = originY = 0;
        if (renderer->multisampleAvailable) {
            sx = sy = static_cast<float>(app.RenderWidth()) / width;
        } else {
            sx = static_cast<float>(renderer->screenWidth) / width;
            sy = static_cast<float>(renderer->screenHeight) / height;
        }
    }
    const auto left = sx * image.x * ratio / kBackgroundScale + originX - 1;
    const auto top = sy * image.y * ratio / kBackgroundScale + originY - 1;
    const BackgroundScalar zoom = image.scale;
    const auto right = image.width * zoom * ratio * sx / kBackgroundScale + left + 1;
    const auto bottom = image.height * zoom * ratio * sy / kBackgroundScale + top + 1;
    void* data = nullptr;
    if (SUCCEEDED(vertices->Lock(0, kBackgroundQuadBytes, &data, 0))) {
        WriteBackgroundQuad(static_cast<TexturedScreenVertex*>(data), left, top, right, bottom);
        vertices->Unlock();
    }
}

LONG BackgroundSample(MMDApp& app, PAVISTREAM stream) {
    const bool thirty = app.AviUsesThirtyFpsTiming() != 0;
    LONG sample;
    if (!app.PlaybackActive()) {
        const auto frame = static_cast<std::uint32_t>(app.CurrentFrame());
        sample = thirty ? app.CurrentFrame() : AVIStreamTimeToSample(stream, frame * 1000 / 30);
    } else if (app.FrameStepPlayback() && thirty && app.AviRecordFps() == 30.0f) {
        sample = app.state.aviBackgroundSample++;
    } else {
        const auto ms = static_cast<LONG>(MediaTicks(app.PlaybackCursorSeconds(), 1000));
        const auto index = static_cast<DWORD>(AVIStreamTimeToSample(stream, ms));
        sample = static_cast<LONG>(index + app.state.aviPlaybackSampleOffset);
    }
    return std::clamp<LONG>(sample, app.AviStreamStartFrame(), app.AviStreamEndFrame() - 1);
}

bool UploadFrame(MMDApp& app, BITMAPINFOHEADER* frame) {
    auto* surface = app.AviBackgroundSurface();
    HDC dc;
    if (FAILED(surface->GetDC(&dc)))
        return false;
    const BOOL drawn = DrawDibDraw(static_cast<HDRAWDIB>(app.AviDrawDib()), dc, 0, 0, -1, -1,
                                   frame, frame + 1, 0, 0, -1, -1, 0);
    surface->ReleaseDC(dc);
    if (!drawn)
        return false;
    Microsoft::WRL::ComPtr<IDirect3DSurface9> target;
    if (FAILED(app.AviBackgroundTexture()->GetSurfaceLevel(0, &target)))
        return false;
    auto* device = app.Renderer()->device;
    if (FAILED(device->StretchRect(surface, nullptr, target.Get(), nullptr, D3DTEXF_LINEAR)))
        device->StretchRect(surface, nullptr, target.Get(), nullptr, D3DTEXF_NONE);
    return true;
}

} // namespace

void AviBgOverlayRefresh(MMDApp* app) {
    auto& scene = *app;
    if (!scene.Renderer() || !scene.Renderer()->device)
        return;
    auto* device = scene.Renderer()->device;
    const auto fail = [&](const char* english, const char* japanese, bool texture = false) {
        ClearVideoBackground(scene);
        const char* title = scene.EnglishUI() ? "open AVI file"
                                             : "AVI\x83\x66\x81\x5B\x83\x5E\x93\xC7\x8D\x9E";
        MessageBoxA(scene.MainWindow(), scene.EnglishUI() ? english : japanese,
                    texture ? "InitFont" : title, MB_OK);
    };
    auto& texture = scene.AviBackgroundTexture();
    if (!texture && device->CreateTexture(1024, 1024, 1, D3DUSAGE_RENDERTARGET, D3DFMT_X8R8G8B8,
                                          D3DPOOL_DEFAULT, &texture, nullptr) != D3D_OK)
        return fail("cannot make AVIdispTxtr",
                    "AVI\x95\x5C\x8E\xA6\x97\x70\x83\x65\x83\x4E\x83\x58\x83\x60\x82\xAA"
                    "\x8D\xEC\x90\xAC\x82\xC5\x82\xAB\x82\xDC\x82\xB9\x82\xF1", true);
    auto& surface = scene.AviBackgroundSurface();
    if (!surface && device->CreateOffscreenPlainSurface(scene.AviFrameWidth(), scene.AviFrameHeight(),
                  D3DFMT_X8R8G8B8, D3DPOOL_DEFAULT, &surface, nullptr) != D3D_OK)
        return fail("Cannot make Surface for AVI file",
                    "AVI\x97\x70\x83\x54\x81\x5B\x83\x74\x83\x46\x83\x43\x83\x58\x82\xF0"
                    "\x8D\xEC\x90\xAC\x82\xC5\x82\xAB\x82\xDC\x82\xB9\x82\xF1");

    auto* stream = static_cast<PAVISTREAM>(scene.AviStream());
    auto* reader = static_cast<PGETFRAME>(scene.AviFrameReader());
    BITMAPINFOHEADER* frame = nullptr;
    if (stream && reader && scene.AviStreamStartFrame() < scene.AviStreamEndFrame())
        frame = static_cast<BITMAPINFOHEADER*>(AVIStreamGetFrame(reader, BackgroundSample(scene, stream)));
    if (!frame)
        return fail("Cannot open AVI file",
                    "AVI\x83\x74\x83\x40\x83\x43\x83\x8B\x82\xF0\x93\xC7\x82\xDD\x8D\x9E"
                    "\x82\xDF\x82\xDC\x82\xB9\x82\xF1");
    if (UploadFrame(scene, frame))
        RefreshOverlay(scene, scene.AviOverlayVertices(),
                       {scene.AviOffsetX(), scene.AviOffsetY(), scene.AviScale(),
                        scene.AviFrameWidth(), scene.AviFrameHeight()});
}

void PicBgOverlayRefresh(MMDApp* app) {
    RefreshOverlay(*app, app->PictureOverlayVertices(),
                   {app->PictureOffsetX(), app->PictureOffsetY(), app->PictureScale(),
                    app->PictureWidth(), app->PictureHeight()});
}

} // namespace mikudancestudio
