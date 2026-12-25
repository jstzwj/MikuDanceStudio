#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <d3d9.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/screen_vertex.hpp"
#include "overlay_batch.hpp"

namespace mikudancestudio {
namespace {

struct HudText {
    OverlayBatch& batch;
    RECT view;
    float scale;

    void Pair(float left, float top, float right, float bottom, float u0, float v0, float u1,
              float v1, D3DCOLOR foreground, D3DCOLOR shifted) const {
        batch.Append(left, top, right, bottom, u0, v0, u1, v1, foreground);
        batch.Append(left - 2.0f, top - 2.0f, right - 2.0f, bottom - 2.0f, u0, v0, u1, v1, shifted);
    }

    float Left(float offset) const {
        return static_cast<float>(view.left + static_cast<int>(offset * scale));
    }

    void Digits(const char* text, float& offset, float top, float atlasTop, D3DCOLOR foreground,
                D3DCOLOR shifted) const {
        for (; *text; ++text) {
            if (*text == ' ') {
                offset += 12.0f;
                continue;
            }
            if (*text < '0' || *text > '9')
                continue;
            const float u = 16.0f * (*text - '0') / 512.0f;
            const float left = Left(offset);
            Pair(left, top, left + 12.5f * scale, top + 25.0f * scale, u, atlasTop,
                 u + 15.0f / 512.0f, atlasTop + 31.0f / 512.0f, foreground, shifted);
            offset += 12.0f;
        }
    }

    void FrameRate(MMDApp& app) const {
        constexpr D3DCOLOR gray = 0xFFE0E0E0u;
        constexpr D3DCOLOR blue = 0xFF0000FFu;
        const int fps = app.FramesPerSecond();
        const float top = static_cast<float>(view.bottom - static_cast<int>(30.0f * scale));
        if (fps <= 0) {
            const bool english = app.EnglishUI() != 0;
            const float left = Left(30.5f);
            const float width = (english ? 150.0f : 125.0f) * scale;
            Pair(left, top, left + width, top + 25.0f * scale, english ? 0.0f : 0.375f, 0.4375f,
                 english ? 0.37304688f : 0.68554688f, 0.49804688f, gray, blue);
            return;
        }

        float offset = 15.0f;
        if (app.PlaybackActive() || !app.state.frameVolumeControlEnabled) {
            char value[16];
            std::snprintf(value, sizeof(value), "%3d", fps);
            Digits(value, offset, top, 0.375f, gray, blue);
        } else {
            offset = 27.0f;
            for (int glyph = 0; glyph < 2; ++glyph) {
                const float left = Left(offset);
                Pair(left, top, left + 12.5f * scale, top + 25.0f * scale, 0.4375f, 0.375f,
                     0.46679688f, 0.43554688f, gray, blue);
                offset += 12.0f;
            }
        }
        const float left = Left(offset + 4.0f);
        Pair(left, top, left + 37.5f * scale, top + 25.0f * scale, 0.3125f, 0.375f, 0.40429688f,
             0.43554688f, gray, blue);
    }

    void PlaybackClock(float seconds) const {
        constexpr D3DCOLOR black = 0xFF000000u;
        constexpr D3DCOLOR white = 0xFFFFFFFFu;
        float offset = 15.0f;
        const float top = static_cast<float>(view.top + static_cast<int>(5.0f * scale));
        char text[16];
        std::snprintf(text, sizeof(text), "%3d", static_cast<int>(30.0f * seconds));
        Digits(text, offset, top, 0.5f, black, white);
        offset += 4.0f;
        const float left = Left(offset);
        Pair(left, top, left + 200.0f * scale, top + 25.0f * scale, 0.3125f, 0.50390625f,
             0.81054688f, 0.56054688f, black, white);

        // The minutes field is cumulative. Both colons are part of the background.
        offset += 75.0f;
        const int parts[] = {static_cast<int>(seconds / 3600.0f), static_cast<int>(seconds / 60.0f),
                             static_cast<int>(seconds) % 60};
        for (int value : parts) {
            std::snprintf(text, sizeof(text), "%02d", value);
            Digits(text, offset, top, 0.5f, black, white);
            offset += 12.5f;
        }
    }

    void CaptureIndicator(int stage) const {
        if (stage > 0 && stage < 4) {
            const float left = static_cast<float>(view.right) - 160.0f;
            const float top = static_cast<float>(view.top) + 30.0f;
            const float u0 = 16.0f * (4 - stage) / 512.0f;
            Pair(left, top, left + 40.0f, top + 60.0f, u0, 96.0f / 512.0f, u0 + 15.0f / 512.0f,
                 127.0f / 512.0f, 0xBB000000u, 0xBBFFFFFFu);
        } else if (stage == 4) {
            const float left = static_cast<float>(view.right) - 200.0f;
            const float top = static_cast<float>(view.top) + 120.0f;
            batch.Append(left, top, left + 120.0f, top + 20.0f, 176.0f / 512.0f, 130.0f / 512.0f,
                         319.0f / 512.0f, 159.0f / 512.0f, 0xFFFF0000u);
        }
    }
};

} // namespace

void PrepareFrameTextOverlay(MMDApp* app) {
    app->TextOverlayPrimitiveCount() = 0;
    OverlayBatch batch(app->OverlayVertices(), kTextOverlayVertexCapacity);
    if (!batch)
        return;

    const auto* renderer = app->Renderer();
    const HudText hud{batch, app->ViewportRect(), renderer ? renderer->viewScale : 1.0f};
    if (app->FpsOverlayEnabled()) {
        hud.FrameRate(*app);
        if (app->PlaybackActive() && !app->FrameStepPlayback())
            hud.PlaybackClock(app->PlaybackCursorSeconds());
    }
    hud.CaptureIndicator(app->KinectCaptureStage());
    app->TextOverlayPrimitiveCount() = batch.TriangleCount();
    batch.Dump("text");
}

void PrepareFrameLineOverlay(MMDApp* app) {
    app->LineOverlayPrimitiveCount() = 0;
    if (!app->LeftMouseButtonHeld() || !(app->state.viewportInputActive & 1) ||
        app->BoneBoxSelectionActive() == 0)
        return;

    D3DRenderer* sub = app->Renderer();
    if (sub == nullptr)
        return;
    // The renderer owns the selection and guide-line vertex buffer.
    auto* vb = sub->lineVertexBuffer;
    if (vb == nullptr)
        return;

    ColoredScreenVertex* out = nullptr;
    if (FAILED(vb->Lock(0, 8 * sizeof(ColoredScreenVertex), reinterpret_cast<void**>(&out), 0)) ||
        out == nullptr)
        return;

    const float left = static_cast<float>(std::min(app->BoneBoxStartX(), app->MouseX()));
    const float right = static_cast<float>(std::max(app->BoneBoxStartX(), app->MouseX()));
    const float top = static_cast<float>(std::min(app->BoneBoxStartY(), app->MouseY()));
    const float bottom = static_cast<float>(std::max(app->BoneBoxStartY(), app->MouseY()));
    constexpr D3DCOLOR borderColor = D3DCOLOR_XRGB(0, 0, 255);
    const ColoredScreenVertex vertices[8] = {
        {left, top, 0.0f, 1.0f, borderColor},     {left, bottom, 0.0f, 1.0f, borderColor},
        {left, bottom, 0.0f, 1.0f, borderColor},  {right, bottom, 0.0f, 1.0f, borderColor},
        {right, bottom, 0.0f, 1.0f, borderColor}, {right, top, 0.0f, 1.0f, borderColor},
        {right, top, 0.0f, 1.0f, borderColor},    {left, top, 0.0f, 1.0f, borderColor},
    };
    std::copy(std::begin(vertices), std::end(vertices), out);
    app->LineOverlayPrimitiveCount() = 4;
    DumpVertexBatch("line_selection", out, 4, 2 * sizeof(ColoredScreenVertex));
    vb->Unlock();
}

} // namespace mikudancestudio
