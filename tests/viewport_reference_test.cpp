#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/screen_vertex.hpp"
#include "scene_memory_device.hpp"

#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>

namespace {
void Check(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
} // namespace

#include "original_physics_module.hpp"

namespace {
using namespace mikudancestudio;

struct ProjectionDevice : SnapshotDeviceFixture {
    D3DXMATRIX world, view, projection;
    ProjectionDevice() : SnapshotDeviceFixture(nullptr) {
        D3DXMatrixIdentity(&world);
        D3DXMatrixIdentity(&view);
        D3DXMatrixIdentity(&projection);
    }
    HRESULT STDMETHODCALLTYPE GetTransform(D3DTRANSFORMSTATETYPE state, D3DMATRIX* out) override {
        *out = state == D3DTS_WORLD ? world : state == D3DTS_VIEW ? view : projection;
        return S_OK;
    }
};

struct MarkerResult {
    int x, y;
    float clipW;
    unsigned sprites, lines;
};

using Project = MarkerResult*(__thiscall*)(mdl::ModelRecord*, MarkerResult*, D3DRenderer*,
                                           D3DMATRIX, D3DMATRIX, int, int, RECT, void*, int);
using Axes = float*(__thiscall*)(MMDAppState*, float*);

void Run(OriginalPhysicsModule& original) {
    auto project = original.Function<Project>(sizeof(void*) == 8 ? 0xC4980 : 0x99BD0);
    auto axes = original.Function<Axes>(sizeof(void*) == 8 ? 0x37A10 : 0xE670);
    auto app = std::make_unique<MMDApp>();
    auto model = std::make_unique<mdl::ModelRecord>();
    auto renderer = std::make_unique<D3DRenderer>();
    ProjectionDevice device;
    D3DVERTEXBUFFER_DESC desc{};
    desc.Size = kSpriteOverlayVertexCapacity * sizeof(TexturedScreenVertex);
    using Buffer = SceneMemoryBuffer<IDirect3DVertexBuffer9, D3DVERTEXBUFFER_DESC>;
    Buffer lines(desc), nativeLines(desc), sprites(desc);
    std::vector<TexturedScreenVertex> nativeSprites(kSpriteOverlayVertexCapacity);
    std::array<mdl::BoneRecord, 8> bones{};
    std::array<unsigned char, 8> selection{}, edited{};
    app->SetSelectedModelSlot(0);
    app->ModelSlot(0) = model.get();
    app->Renderer() = renderer.get();
    app->SpriteOverlayVertices() = &sprites;
    app->EditMode() = ViewportEditMode::Move;
    app->ViewportRect() = {137, 39, 1138, 718};
    renderer->device = &device;
    renderer->viewScale = 1;
    model->boneTable = bones.data();
    model->boneSelection = selection.data();
    model->bonePhysicsState = edited.data();
    model->boneCount = static_cast<unsigned>(bones.size());
    model->physicsMode = 2;
    for (int i = 0; i < int(bones.size()); ++i) {
        auto& b = bones[i];
        b.type = mdl::BoneType::Move;
        b.flags = mdl::kBoneFlagVisible;
        b.parent = -1;
        b.position[0] = 0.25f * i - .8f;
        b.position[1] = 0.3f * i - 1;
        b.position[2] = 1.1f * i;
        b.tailOffset[0] = .7f;
        b.tailOffset[1] = -.9f;
        b.tailOffset[2] = 0.33f * i;
        D3DXMATRIX pose;
        D3DXMatrixRotationY(&pose, .1f * i);
        pose._41 = .2f * i;
        pose._42 = -.25f;
        d3dx::StoreMatrix(b.matInit, pose);
    }
    int pixels = 0, depths = 0, bases = 0;
    for (int i = 0; i < 512; ++i) {
        model->selectedBone = i % int(bones.size());
        if (i < 128) {
            // Sweep exact pixel edges where a single rounded product changes a hit.
            bones[0].position[0] = (i - 48) * 2.0f / 1001;
            bones[0].position[1] = (i - 64) * 2.0f / 679 + .25f;
        } else if (i == 128) {
            D3DXMatrixRotationY(&device.world, .17f);
            device.world._41 = -.04f;
            D3DXMATRIX pitch, yaw;
            D3DXMatrixRotationX(&pitch, -.36f);
            D3DXMatrixRotationY(&yaw, .213f);
            D3DXMatrixMultiply(&device.view, &pitch, &yaw);
            D3DXMatrixPerspectiveFovLH(&device.projection, .72f, 1.65f, .1f, 100.f);
        } else if (i == 320) {
            device.projection._14 = .08f;
            device.projection._24 = -.12f;
        }
        if (i >= 128)
            device.view._43 = (i - 205) * .072f;
        MarkerResult marker{};
        D3DXMATRIX viewProjection;
        D3DXMatrixMultiply(&viewProjection, &device.view, &device.projection);
        renderer->lineVertexBuffer = &nativeLines;
        project(model.get(), &marker, renderer.get(), viewProjection, device.world,
                int(app->EditMode()), 0, app->ViewportRect(), nativeSprites.data(), 0);
        const auto expected = bones;
        for (auto& b : bones)
            b.screenX = b.screenY = b.tailScreenX = b.tailScreenY = 0;
        renderer->lineVertexBuffer = &lines;
        app->LineOverlayPrimitiveCount() = 0;
        PrepareFrameSpriteOverlay(app.get());
        const auto compare = [&](int actual, int reference) {
            if (actual != reference && ++pixels <= 4)
                std::fprintf(stderr, "view %d: pixel %d, native %d\n", i, actual, reference);
        };
        compare(app->ViewportToolCenterX(), marker.x);
        compare(app->ViewportToolCenterY(), marker.y);
        if (app->state.selectedClipW != marker.clipW && ++depths <= 4)
            std::fprintf(stderr, "view %d: depth %.9g, native %.9g\n", i, app->state.selectedClipW,
                         marker.clipW);
        for (std::size_t j = 0; j < bones.size(); ++j) {
            compare(bones[j].screenX, expected[j].screenX);
            compare(bones[j].screenY, expected[j].screenY);
            compare(bones[j].tailScreenX, expected[j].tailScreenX);
            compare(bones[j].tailScreenY, expected[j].tailScreenY);
        }
    }

    int markerErrors = 0;
    selection = {1, 0, 0, 1, 1, 0, 0, 0};
    edited = {0, 0, 1, 0, 0, 1, 0, 1};
    constexpr mdl::BoneType types[] = {mdl::BoneType::Move,      mdl::BoneType::RotateMove,
                                       mdl::BoneType::Ik,        mdl::BoneType::UnderIk,
                                       mdl::BoneType::FixedAxis, mdl::BoneType::RotateGrant,
                                       mdl::BoneType::Effector,  mdl::BoneType::UnderIk};
    for (int i = 0; i < int(bones.size()); ++i)
        bones[i].type = types[i];
    bones[7].flags |= mdl::kBoneFlagFixedAxis;
    bones[2].hasRigidBody = bones[4].hasRigidBody = 1;
    bones[2].physicsDisabled = 1;
    D3DXMATRIX vp;
    D3DXMatrixMultiply(&vp, &device.view, &device.projection);
    for (int test = 0; test < 288; ++test) {
        const unsigned incoming = test < 144 ? 0 : 4;
        if (test == 144) {
            app->ViewportInputActive() = 1;
            app->LeftMouseButtonState() = 3;
            app->BoneBoxSelectionActive() = 1;
            app->BoneBoxStartX() = 70;
            app->BoneBoxStartY() = 55;
            app->MouseX() = 21;
            app->MouseY() = 9;
            for (auto* buffer : {&lines, &nativeLines}) {
                renderer->lineVertexBuffer = buffer;
                PrepareFrameLineOverlay(app.get());
                Check(app->LineOverlayPrimitiveCount() == incoming, "prepare selection border");
            }
        }
        model->selectedBone = test % 8;
        app->EditMode() = static_cast<ViewportEditMode>(test / 24 % 6);
        app->PlaybackPhysicsMode() = test / 8 % 3;
        MarkerResult marker{};
        renderer->lineVertexBuffer = &nativeLines;
        project(model.get(), &marker, renderer.get(), vp, device.world, int(app->EditMode()),
                app->PlaybackPhysicsMode(), app->ViewportRect(), nativeSprites.data(), incoming);
        renderer->lineVertexBuffer = &lines;
        app->LineOverlayPrimitiveCount() = incoming;
        PrepareFrameSpriteOverlay(app.get());
        const auto panels = 6 + (app->EditMode() == ViewportEditMode::Move ||
                                         app->EditMode() == ViewportEditMode::Rotate
                                     ? 2
                                     : 0);
        const auto count = app->SpriteOverlayPrimitiveCount() - panels;
        if (marker.sprites != count || app->LineOverlayPrimitiveCount() != incoming + marker.lines) {
            if (++markerErrors <= 4)
                std::fprintf(stderr, "case %d: %u sprites %u lines, native %u %u\n", test, count,
                             app->LineOverlayPrimitiveCount(), marker.sprites, incoming + marker.lines);
            continue;
        }
        void* data;
        Check(SUCCEEDED(sprites.Lock(0, 0, &data, 0)), "read markers");
        const auto* vertices = static_cast<TexturedScreenVertex*>(data);
        for (unsigned i = 0; i < 3 * count; ++i) {
            const auto& a = vertices[i];
            const auto& b = nativeSprites[i];
            if (a.x != b.x || a.y != b.y || a.u != b.u || a.v != b.v || a.color != b.color) {
                if (++markerErrors <= 4)
                    std::fprintf(stderr, "case %d vertex %u: (%g,%g %g,%g) native (%g,%g %g,%g)\n",
                                 test, i, a.x, a.y, a.u, a.v, b.x, b.y, b.u, b.v);
                break;
            }
        }
        sprites.Unlock();
        void* expectedLines;
        Check(SUCCEEDED(lines.Lock(0, 0, &data, 0)) &&
                  SUCCEEDED(nativeLines.Lock(0, 0, &expectedLines, 0)),
              "read lines");
        for (unsigned i = 0; i < 2 * marker.lines; ++i) {
            const auto& a = static_cast<ColoredScreenVertex*>(data)[i];
            const auto& b = static_cast<ColoredScreenVertex*>(expectedLines)[i];
            if (a.x != b.x || a.y != b.y || a.color != b.color) {
                if (++markerErrors <= 4)
                    std::fprintf(stderr,
                                 "case %d line %u: (%.9g,%.9g %08lx) native (%.9g,%.9g %08lx)\n",
                                 test, i, a.x, a.y, a.color, b.x, b.y, b.color);
                break;
            }
        }
        nativeLines.Unlock();
        lines.Unlock();
    }
    std::printf("Marker mismatches: %d\n", markerErrors);

    auto compareBasis = [&] {
        float native[16], port[16];
        axes(&app->state, native);
        BoneLocalAxes(model.get(), port);
        for (int i = 0; i < 16; ++i) {
            if (port[i] != native[i] && ++bases <= 4)
                std::fprintf(stderr, "axis %d: %.9g, native %.9g\n", i, port[i], native[i]);
        }
    };
    model->selectedBone = -1;
    compareBasis();
    model->selectedBone = 0;
    compareBasis();
    auto& active = bones[0];
    active.tailBone = 3;
    for (auto name : {"\x89\x45\x98\x72", "\x8D\xB6\x82\xD0\x82\xB6", "L\x8E\x77", "arm"}) {
        strcpy_s(active.name, name);
        compareBasis();
    }
    for (int i = 1; i <= 24; ++i) {
        const float local[] = {.213f * i, .17f, -.73f, .4f, -.2f * i, .92f};
        std::copy_n(local, 6, active.localAxes);
        compareBasis();
    }
    std::printf("Native mismatches: %d pixels, %d depths, %d axis elements\n", pixels, depths,
                bases);
    Check(!pixels && !depths && !bases && !markerErrors, "bone viewport reference");
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    try {
        Check(argc == 3, "expected --original executable");
        OriginalPhysicsModule module(argv[2]);
#if defined(_M_IX86)
        unsigned control;
        _controlfp_s(&control, _PC_24, _MCW_PC);
#endif
        Run(module);
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
