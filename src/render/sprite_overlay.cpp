#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#if defined(_M_IX86)
#include "mikudancestudio/mmd_math.hpp"
#endif
#include <Windows.h>
#include <d3d9.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/screen_vertex.hpp"
#include "overlay_batch.hpp"

namespace mikudancestudio {
namespace {

using LineVertex = ColoredScreenVertex;
constexpr auto kLineCapacity = kLineOverlayVertexCapacity / 2;
constexpr auto kLineBytes = 2 * sizeof(LineVertex);

constexpr int kOffscreenBone = 393939;

#ifdef _WIN64
using ProjectionScalar = float;
#else
using ProjectionScalar = double;
#endif

struct ClipPoint {
    float x, y, z, w;

    ClipPoint Transform(const D3DMATRIX& matrix) const {
        const ProjectionScalar px = x, py = y, pz = z, pw = w;
        const auto column = [&](int i) {
            return static_cast<float>(px * matrix.m[0][i] + py * matrix.m[1][i] +
                                      pz * matrix.m[2][i] + pw * matrix.m[3][i]);
        };
        return {column(0), column(1), column(2), column(3)};
    }
};

float ProjectBonePoint(const float (&point)[3], const D3DMATRIX& pose, const D3DMATRIX& world,
                       const D3DMATRIX& viewProjection, const RECT& viewport, int& x, int& y) {
    const ClipPoint rest{point[0], point[1], point[2], 1};
    auto position = rest.Transform(pose).Transform(world);
    position.w = 1;
    const auto clip = position.Transform(viewProjection);
    if (!(clip.w > 0)) {
        x = y = kOffscreenBone;
        return clip.w;
    }
    const auto screen = [&](float value, int start, int end) {
        const ProjectionScalar normalized = static_cast<ProjectionScalar>(value) / clip.w;
        return static_cast<int>((start + end) / 2 + normalized * (end - start) * 0.5f);
    };
    x = screen(clip.x, viewport.left, viewport.right);
    y = screen(-clip.y, viewport.top, viewport.bottom);
    return clip.w;
}

__declspec(noinline) float BoneVCoordinate(int numerator, int origin, float lengthValue,
                                           float scale) {
#if defined(_M_IX86)
    return mikudancestudio::mmd_math::boneVCoordinate(numerator, origin, lengthValue, scale);
#else
    return static_cast<float>(static_cast<double>(numerator) / lengthValue * 8.0 * scale + origin);
#endif
}

__declspec(noinline) void BoneMarkerBounds(int x, int y, float scale, float* left, float* top,
                                           float* right, float* bottom) {
    float l = 0.0f;
    float t = 0.0f;
    float r = 0.0f;
    float b = 0.0f;
#if defined(_M_IX86)
    mikudancestudio::mmd_math::boneMarkerBounds(x, y, scale, &l, &t, &r, &b);
#else
    l = static_cast<float>(x - scale * 9.5);
    r = static_cast<float>(l + scale * 18.0);
    t = static_cast<float>(y - scale * 9.5);
    b = static_cast<float>(t + scale * 18.0);
#endif
    *left = l;
    *top = t;
    *right = r;
    *bottom = b;
}

bool AppendBoneV(LineVertex*& out, int startX, int startY, int endX, int endY, float scale,
                 D3DCOLOR color) {
    const int dx = endX - startX;
    const int dy = endY - startY;
    const float length = static_cast<float>(std::sqrt(double(dx) * dx + double(dy) * dy));
    if (length == 0.0f)
        return false;

    const LineVertex vertices[4] = {
        {BoneVCoordinate(-dy, startX, length, scale), BoneVCoordinate(dx, startY, length, scale),
         0.0f, 1.0f, color},
        {static_cast<float>(endX), static_cast<float>(endY), 0.0f, 1.0f, color},
        {static_cast<float>(endX), static_cast<float>(endY), 0.0f, 1.0f, color},
        {BoneVCoordinate(dy, startX, length, scale), BoneVCoordinate(-dx, startY, length, scale),
         0.0f, 1.0f, color},
    };
    for (const LineVertex& vertex : vertices)
        *out++ = vertex;
    return true;
}

void AppendLine(LineVertex*& out, int startX, int startY, int endX, int endY, D3DCOLOR color) {
    *out++ = {static_cast<float>(startX), static_cast<float>(startY), 0.0f, 1.0f, color};
    *out++ = {static_cast<float>(endX), static_cast<float>(endY), 0.0f, 1.0f, color};
}

struct MarkerRow {
    float top;
    float bottom;
};

enum class MarkerState {
    Active,
    Edited,
    Normal,
    Selected
};

MarkerRow MarkerFor(const mdl::BoneRecord& bone, MarkerState state) {
    constexpr MarkerRow rotate[] = {
        {0.0f, 0.033902999f}, {0.17508f, 0.209683f}, {0.52664f, 0.561243f}, {0.35086f, 0.385463f}};
    constexpr MarkerRow move[] = {{0.034456f, 0.069058999f},
                                  {0.210236f, 0.244839f},
                                  {0.56179601f, 0.59639901f},
                                  {0.38601601f, 0.42061901f}};
    constexpr MarkerRow ik[] = {{0.104768f, 0.13937099f},
                                {0.28054801f, 0.31515101f},
                                {0.63210797f, 0.66671097f},
                                {0.456328f, 0.490931f}};
    constexpr MarkerRow underIk[] = {{0.069611996f, 0.104215f},
                                     {0.24539199f, 0.27999499f},
                                     {0.59695202f, 0.63155502f},
                                     {0.42117199f, 0.45877501f}};
    constexpr MarkerRow fixedIk[] = {{0.77328497f, 0.80788797f},
                                     {0.73812902f, 0.77273202f},
                                     {0.70297301f, 0.73757601f},
                                     {0.77328497f, 0.80788797f}};
    constexpr MarkerRow fixed[] = {{0.139924f, 0.174527f},
                                   {0.31570399f, 0.35030699f},
                                   {0.66726398f, 0.70186698f},
                                   {0.49148399f, 0.52608699f}};
    const auto column = static_cast<unsigned>(state);
    switch (bone.type) {
    case mdl::BoneType::RotateMove:
        return rotate[column];
    case mdl::BoneType::RotateGrant:
    case mdl::BoneType::Effector:
        return rotate[state == MarkerState::Selected ? 0 : column];
    case mdl::BoneType::Move:
        return move[column];
    case mdl::BoneType::Ik:
        return ik[column];
    case mdl::BoneType::Unused3:
        return state == MarkerState::Selected ? ik[column] : MarkerRow{};
    case mdl::BoneType::UnderIk:
        return (bone.flags & mdl::kBoneFlagFixedAxis) ? fixedIk[column] : underIk[column];
    case mdl::BoneType::FixedAxis:
        return fixed[column];
    default:
        return {};
    }
}

struct BoneOverlay {
    mdl::ModelRecord& model;
    ViewportEditMode editMode;
    int physicsMode;
    float scale;

    bool HasOffset(const mdl::BoneRecord& bone) const {
        return model.physicsMode == 2 && !(bone.flags & mdl::kBoneFlagTailIsBone);
    }

    bool Filtered(const mdl::BoneRecord& bone) const {
        return bone.hasRigidBody &&
               (physicsMode == 1 || (physicsMode == 2 && !bone.physicsDisabled));
    }

    bool HasSelection() const {
        return editMode != ViewportEditMode::None && model.selectedBone >= 0 &&
               model.selectedBone < static_cast<int>(model.boneCount);
    }

    MarkerState State(int index) const {
        if (model.boneSelection && model.boneSelection[index])
            return MarkerState::Active;
        if (model.bonePhysicsState && model.bonePhysicsState[index])
            return MarkerState::Edited;
        return MarkerState::Normal;
    }

    void Project(MMDApp& app, IDirect3DDevice9& device) const {
        D3DXMATRIX world{}, view{}, projection{}, viewProjection{};
        device.GetTransform(D3DTS_WORLD, &world);
        device.GetTransform(D3DTS_VIEW, &view);
        device.GetTransform(D3DTS_PROJECTION, &projection);
        D3DXMatrixMultiply(&viewProjection, &view, &projection);

        app.ViewportToolCenterX() = app.ViewportToolCenterY() = kOffscreenBone;
        app.state.selectedClipW = 0.0f;
        const RECT viewport = app.ViewportRect();
        for (int index = 0; index < static_cast<int>(model.boneCount); ++index) {
            auto& bone = model.boneTable[index];
            const auto pose = d3dx::LoadMatrix(bone.matInit);
            const float w = ProjectBonePoint(bone.position, pose, world, viewProjection, viewport,
                                             bone.screenX, bone.screenY);
            if (index == model.selectedBone) {
                app.ViewportToolCenterX() = bone.screenX;
                app.ViewportToolCenterY() = bone.screenY;
                app.state.selectedClipW = w;
            }
            if (HasOffset(bone))
                ProjectBonePoint(bone.tailOffset, pose, world, viewProjection, viewport,
                                 bone.tailScreenX, bone.tailScreenY);
        }
    }

    void AppendMarker(OverlayBatch& batch, const mdl::BoneRecord& bone, MarkerState state) const {
        const auto row = MarkerFor(bone, state);
        if (row.bottom == 0)
            return;
        float left, top, right, bottom;
        BoneMarkerBounds(bone.screenX, bone.screenY, scale, &left, &top, &right, &bottom);
        batch.Append(left, top, right, bottom, 0.46414399f, row.top, 0.49874699f, row.bottom);
    }

    void DrawMarkers(OverlayBatch& batch) const {
        if (editMode == ViewportEditMode::None)
            return;
        for (int index = 0; index < static_cast<int>(model.boneCount); ++index) {
            const auto& bone = model.boneTable[index];
            if (!(bone.flags & mdl::kBoneFlagVisible))
                continue;
            const auto state = State(index);
            if (editMode > ViewportEditMode::None) {
                if (index == model.selectedBone || state != MarkerState::Active ||
                    (bone.type != mdl::BoneType::Move && bone.type != mdl::BoneType::Ik))
                    continue;
            } else if (Filtered(bone)) {
                continue;
            }
            AppendMarker(batch, bone, state);
        }
        if (HasSelection()) {
            const auto& bone = model.boneTable[model.selectedBone];
            if ((bone.flags & mdl::kBoneFlagVisible) && !(physicsMode == 2 && Filtered(bone)))
                AppendMarker(batch, bone, MarkerState::Selected);
        }
    }

    bool LineVisible(const mdl::BoneRecord& bone) const {
        return (bone.flags & mdl::kBoneFlagVisible) && bone.type < mdl::BoneType::FixedAxis &&
               !Filtered(bone) && bone.screenX != kOffscreenBone && bone.screenY != kOffscreenBone;
    }

    D3DCOLOR LineColor(int index, bool ik) const {
        switch (State(index)) {
        case MarkerState::Active:
            return index == model.selectedBone ? 0xFFFF0000u : 0xFFC80000u;
        case MarkerState::Edited:
            return 0xFF64FF64u;
        default:
            return ik ? 0xFFFF9B00u : 0xFF6464E6u;
        }
    }

    void DrawBone(LineVertex*& out, UINT& count, const mdl::BoneRecord& bone, D3DCOLOR color,
                  bool useOffset) const {
        if (count + 2 > kLineCapacity)
            return;
        int x = bone.tailScreenX;
        int y = bone.tailScreenY;
        if (!useOffset) {
            const int linked = bone.tailBone;
            if (linked <= 0 || linked >= static_cast<int>(model.boneCount))
                return;
            x = model.boneTable[linked].screenX;
            y = model.boneTable[linked].screenY;
        }
        if (x != kOffscreenBone && y != kOffscreenBone &&
            AppendBoneV(out, bone.screenX, bone.screenY, x, y, scale, color))
            count += 2;
    }

    void DrawSkeleton(LineVertex*& out, UINT& count) const {
        const int boneCount = static_cast<int>(model.boneCount);
        const auto* chains = model.ikChains;
        const int chainCount = chains ? static_cast<int>(model.ikChainCount) : 0;
        for (int i = 0; i < boneCount && count + 2 <= kLineCapacity; ++i) {
            const auto& bone = model.boneTable[i];
            if (!LineVisible(bone))
                continue;
            // Each occurrence in an enabled chain contributes a separate pair of lines.
            int matches = 0;
            for (int j = 0; j < chainCount; ++j) {
                const auto& chain = chains[j];
                if (chain.enabled && chain.links)
                    matches +=
                        static_cast<int>(std::count(chain.links, chain.links + chain.linkCount, i));
            }
            const auto color = LineColor(i, matches != 0);
            for (int n = 0; n < std::max(matches, 1) && count + 2 <= kLineCapacity; ++n)
                DrawBone(out, count, bone, color, HasOffset(bone));
        }

        for (int j = 0; j < chainCount && count < kLineCapacity; ++j) {
            const auto& chain = chains[j];
            const int first = chain.boneIndex;
            const int second = chain.targetBone;
            if (!chain.enabled || first < 0 || first >= boneCount || second < 0 ||
                second >= boneCount)
                continue;
            const auto& a = model.boneTable[first];
            const auto& b = model.boneTable[second];
            if (!(a.flags & mdl::kBoneFlagVisible) || !(b.flags & mdl::kBoneFlagVisible) ||
                a.screenX == kOffscreenBone || a.screenY == kOffscreenBone ||
                b.screenX == kOffscreenBone || b.screenY == kOffscreenBone)
                continue;
            AppendLine(out, a.screenX, a.screenY, b.screenX, b.screenY, 0xFF000000u);
            ++count;
        }
    }

    void DrawLines(MMDApp& app, IDirect3DVertexBuffer9* buffer) const {
        const UINT incoming = app.LineOverlayPrimitiveCount();
        if (!buffer || incoming >= kLineCapacity)
            return;
        void* data = nullptr;
        if (FAILED(buffer->Lock(kLineBytes * incoming, kLineBytes * (kLineCapacity - incoming),
                                &data, 0)))
            return;
        if (!data) {
            buffer->Unlock();
            return;
        }
        auto* out = static_cast<LineVertex*>(data);
        UINT count = incoming;
        if (editMode < ViewportEditMode::None)
            DrawSkeleton(out, count);
        if (HasSelection()) {
            const auto& bone = model.boneTable[model.selectedBone];
            if (LineVisible(bone))
                DrawBone(out, count, bone, 0xFFFF3232u, false);
        }
        DumpVertexBatch("line", data, count - incoming, kLineBytes);
        buffer->Unlock();
        // MMD adds the absolute line counter returned by bone drawing to the existing count.
        app.LineOverlayPrimitiveCount() = std::min<UINT>(incoming + count, kLineCapacity);
    }
};

void DrawViewportControls(MMDApp& app, OverlayBatch& batch, float scale) {
    const RECT view = app.ViewportRect();
    const float right = static_cast<float>(view.right);
    const float bottom = static_cast<float>(view.bottom);
    if (app.CameraMode() && app.CameraParentModel() < 0) {
        const float cx = static_cast<float>((view.left + view.right) / 2);
        const float cy = static_cast<float>((view.top + view.bottom) / 2);
        batch.Append(cx - scale * 9.5f, cy - scale * 9.5f, cx + scale * 8.5f, cy + scale * 8.5f,
                     0.46414399f, 0.35086f, 0.49874699f, 0.385463f);
    }
    float targetV0 = 0.470705f;
    float targetV1 = 0.52734601f;
    const auto target = app.state.coordinateSystem;
    if (target == ViewportCoordinates::World) {
        targetV0 = 0.52929902f;
        targetV1 = 0.58594f;
    } else if (target == ViewportCoordinates::Accessory) {
        targetV0 = 0.58789301f;
        targetV1 = 0.64453399f;
    }
    batch.Append(right - scale * 130.0f, bottom - scale * 115.0f, right - scale * 10.0f,
                 bottom - scale * 85.0f, 0.001953f, targetV0, 0.23242199f, targetV1);
    if (app.CameraMode() != 0) {
        batch.Append(right - scale * 130.0f, bottom - scale * 80.0f, right - scale * 10.0f,
                     bottom - scale * 50.0f, 0.001953f, 0.41210899f, 0.23242199f, 0.46875f);
        batch.Append(right - scale * 130.0f, bottom - scale * 40.0f, right - scale * 10.0f,
                     bottom - scale * 10.0f, 0.001953f, 0.177734f, 0.23242199f, 0.234375f);
    } else {
        const auto rows = app.state.boneAxisRows;
        if (rows <= BoneAxisRows::Disabled) {
            const bool dimTranslation = !TranslationEnabled(rows);
            const bool dimRotation = !RotationEnabled(rows);
            batch.Append(right - scale * 130.0f, bottom - scale * 80.0f, right - scale * 10.0f,
                         bottom - scale * 50.0f, 0.001953f, dimRotation ? 0.35351601f : 0.29492199f,
                         0.23242199f, dimRotation ? 0.41015601f : 0.35156301f);
            batch.Append(right - scale * 130.0f, bottom - scale * 40.0f, right - scale * 10.0f,
                         bottom - scale * 10.0f, 0.001953f,
                         dimTranslation ? 0.119141f : 0.060547002f, 0.23242199f,
                         dimTranslation ? 0.175781f : 0.117188f);
        }
    }

    const auto operation = app.ViewportToolOperation();
    for (const auto& button : kViewportAxisButtons) {
        if (!button.Matches(operation))
            continue;
        const int column = button.column;
        const int row = button.rotation ? 0 : 1;
        const float x0 = right - scale * (130.0f - 40.0f * column);
        const float y0 = bottom - scale * (80.0f - 40.0f * row);
        const float u0 = 0.001953f + 0.078125f * column;
        const float v0 = row == 0 ? 0.23632801f : 0.001953f;
        batch.Append(x0, y0, x0 + scale * 40.0f, y0 + scale * 30.0f, u0, v0,
                     column == 2 ? 0.23242199f : u0 + 0.078125f,
                     row == 0 ? 0.29296899f : 0.058594f);
        break;
    }

    if (app.CameraMode() == 0) {
        const float x = static_cast<float>(app.ViewportToolCenterX());
        const float y = static_cast<float>(app.ViewportToolCenterY());
        if (app.EditMode() == ViewportEditMode::Rotate) {
            float u0 = 0.5f;
            float v0 = 0.5f;
            if (operation == ViewportToolAction::BoneRotateHorizontal) {
                v0 = 0.75f;
            } else if (operation == ViewportToolAction::BoneRotateVertical) {
                u0 = 0.75f;
            } else if (operation == ViewportToolAction::BoneRotateRing) {
                u0 = 0.75f;
                v0 = 0.75f;
            }
            batch.Append(x - 45.0f, y - 45.0f, x + 45.0f, y + 45.0f, u0, v0, u0 + 0.25f,
                         v0 + 0.25f);
        } else if (app.EditMode() == ViewportEditMode::Move) {
            float u0 = 0.5f;
            float v0 = 0.0f;
            if (operation == ViewportToolAction::BoneMoveHorizontalHandle) {
                v0 = 0.25f;
            } else if (operation == ViewportToolAction::BoneMoveVerticalHandle) {
                u0 = 0.75f;
            } else if (operation == ViewportToolAction::BoneMovePlaneHandle) {
                u0 = 0.75f;
                v0 = 0.25f;
            }
            batch.Append(x - 13.0f, y - 67.0f, x + 62.0f, y + 8.0f, u0, v0, u0 + 0.25f, v0 + 0.25f);
        }
    }
}

} // namespace

void PrepareFrameSpriteOverlay(MMDApp* app) {
    if (app->RecordingWindow())
        return;
    app->SpriteOverlayPrimitiveCount() = 0;
    OverlayBatch batch(app->SpriteOverlayVertices(), kSpriteOverlayVertexCapacity);
    if (!batch)
        return;

    auto* renderer = app->Renderer();
    const float scale = renderer ? renderer->viewScale : 1.0f;
    if (!app->PlaybackActive()) {
        if (!app->CameraMode() && renderer && renderer->device) {
            auto* model = app->SelectedModel();
            if (model && model->boneTable) {
                BoneOverlay bones{*model, app->EditMode(), app->PlaybackPhysicsMode(), scale};
                bones.Project(*app, *renderer->device);
                bones.DrawLines(*app, renderer->lineVertexBuffer);
                bones.DrawMarkers(batch);
            }
        }
        DrawViewportControls(*app, batch, scale);
    }
    app->SpriteOverlayPrimitiveCount() = batch.TriangleCount();
    batch.Dump("sprite");
}

} // namespace mikudancestudio
