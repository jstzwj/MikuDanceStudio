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
#include "vb_dump.hpp"

namespace mikudancestudio {
namespace {

using SpriteVertex = TexturedScreenVertex;
using LineVertex = ColoredScreenVertex;
constexpr auto kLineCapacity = kLineOverlayVertexCapacity / 2;
constexpr auto kLineBytes = 2 * sizeof(LineVertex);

constexpr int kOffscreenBone = 393939;

struct BoneOverlayResult {
    int selectedX;
    int selectedY;
    float selectedClipW;
    std::uint32_t linePrimitiveCount;
};

// Each transform stores its result in floats. In the 32-bit build the
// products and the final perspective divide stay on the x87 stack.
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
    // 0x49AFBD onward keeps the half extent on the x87 stack, stores the
    // leading edge as float, reloads it, then adds the full extent.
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

void AppendQuad(SpriteVertex*& out, float left, float top, float right, float bottom, float u0,
                float v0, float u1, float v1) {
    constexpr D3DCOLOR white = 0xFFFFFFFFu;
    const SpriteVertex quad[6] = {
        {right, top, 0.0f, 1.0f, white, u1, v0},    {right, bottom, 0.0f, 1.0f, white, u1, v1},
        {left, top, 0.0f, 1.0f, white, u0, v0},     {left, top, 0.0f, 1.0f, white, u0, v0},
        {right, bottom, 0.0f, 1.0f, white, u1, v1}, {left, bottom, 0.0f, 1.0f, white, u0, v1},
    };
    for (const SpriteVertex& vertex : quad)
        *out++ = vertex;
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

} // namespace

void PrepareFrameSpriteOverlay(MMDApp* app) {
    if (app->RecordingWindow() != nullptr)
        return;

    auto* vb = app->SpriteOverlayVertices();
    if (vb == nullptr)
        return;

    SpriteVertex* out = nullptr;
    if (FAILED(vb->Lock(0, kSpriteOverlayVertexCapacity * sizeof(SpriteVertex),
                        reinterpret_cast<void**>(&out), 0)))
        return;
    SpriteVertex* const spriteBegin = out;
    app->SpriteOverlayPrimitiveCount() = 0;

    const auto append = [&](float left, float top, float right, float bottom, float u0, float v0,
                            float u1, float v1) {
        if (out - spriteBegin + 6 > kSpriteOverlayVertexCapacity)
            return;
        AppendQuad(out, left, top, right, bottom, u0, v0, u1, v1);
        app->SpriteOverlayPrimitiveCount() += 2;
    };

    D3DRenderer* sub = app->Renderer();
    const float scale = sub != nullptr ? sub->viewScale : 1.0f;
    const RECT view = app->ViewportRect();
    const float right = static_cast<float>(view.right);
    const float bottom = static_cast<float>(view.bottom);

    // 0x499BD0: bone projection plus the bone-line and bone-icon producers.
    // The original runs this after WORLD/VIEW/PROJECTION are installed and
    // appends to the line batch built by 0x4757C3 on the previous frame.
    if (app->CameraMode() == 0 && app->PlaybackActive() == 0 && sub != nullptr) {
        auto* model = app->SelectedModel();
        auto* device = sub->device;
        if (model != nullptr && device != nullptr) {
            BoneOverlayResult boneResult{kOffscreenBone, kOffscreenBone, 0.0f,
                                         app->LineOverlayPrimitiveCount()};
            auto* bones = model->boneTable;
            const int boneCount = model->boneCount;
            const int selected = model->selectedBone;
            auto* active = model->boneSelection;
            auto* secondary = model->bonePhysicsState;
            const mdl::IkChain* relationships = model->ikChains;
            const int relationshipCount = static_cast<int>(model->ikChainCount);
            const auto editMode = app->EditMode();
            const int physMode = app->PlaybackPhysicsMode();
            const auto filtered = [physMode](const mdl::BoneRecord* bone) {
                return bone->hasRigidBody &&
                       (physMode == 1 || (physMode == 2 && !bone->physicsDisabled));
            };
            D3DXMATRIX world{}, viewMatrix{}, projection{}, viewProjection{};
            device->GetTransform(D3DTS_WORLD, &world);
            device->GetTransform(D3DTS_VIEW, &viewMatrix);
            device->GetTransform(D3DTS_PROJECTION, &projection);
            D3DXMatrixMultiply(&viewProjection, &viewMatrix, &projection);

            for (int index = 0; bones && index < boneCount; ++index) {
                auto& bone = bones[index];
                const auto pose = d3dx::LoadMatrix(bone.matInit);
                const float w = ProjectBonePoint(bone.position, pose, world, viewProjection, view,
                                                 bone.screenX, bone.screenY);
                if (index == selected) {
                    boneResult.selectedX = bone.screenX;
                    boneResult.selectedY = bone.screenY;
                    boneResult.selectedClipW = w;
                }
                if (model->physicsMode == 2 && !(bone.flags & mdl::kBoneFlagTailIsBone))
                    ProjectBonePoint(bone.tailOffset, pose, world, viewProjection, view,
                                     bone.tailScreenX, bone.tailScreenY);
            }

            // 0x49A1DC..0x49AE48: cursor modes 0/1 draw each bone as a
            // two-primitive V. Active relationship records may deliberately
            // emit the same V more than once with the relationship color.
            if (bones != nullptr) {
                // The renderer's line buffer is shared by bone indicators and
                // the final guide-line overlay pass.
                auto* lineVb = sub->lineVertexBuffer;
                const std::uint32_t incomingLineCount = boneResult.linePrimitiveCount;
                LineVertex* lines = nullptr;
                if (lineVb != nullptr && incomingLineCount < kLineCapacity &&
                    SUCCEEDED(lineVb->Lock(kLineBytes * incomingLineCount,
                                           kLineBytes * (kLineCapacity - incomingLineCount),
                                           reinterpret_cast<void**>(&lines), 0))) {
                    const auto endpoint = [&](mikudancestudio::mdl::BoneRecord* bone, int* x,
                                              int* y) -> bool {
                        const std::uint16_t flags = bone->flags;
                        if (model->physicsMode == 2 && (flags & mdl::kBoneFlagTailIsBone) == 0) {
                            *x = bone->tailScreenX;
                            *y = bone->tailScreenY;
                            return true;
                        }
                        const int linked = bone->tailBone;
                        if (linked <= 0 || linked >= boneCount)
                            return false;
                        *x = bones[linked].screenX;
                        *y = bones[linked].screenY;
                        return true;
                    };
                    const auto emitBone = [&](mikudancestudio::mdl::BoneRecord* bone,
                                              D3DCOLOR color) -> bool {
                        if (boneResult.linePrimitiveCount + 2 > kLineCapacity)
                            return false;
                        int endX = kOffscreenBone;
                        int endY = kOffscreenBone;
                        if (bone->screenX == kOffscreenBone || bone->screenY == kOffscreenBone ||
                            !endpoint(bone, &endX, &endY) || endX == kOffscreenBone ||
                            endY == kOffscreenBone)
                            return false;
                        return AppendBoneV(lines, bone->screenX, bone->screenY, endX, endY, scale,
                                           color);
                    };

                    if (editMode < ViewportEditMode::None) {
                        for (int index = 0; index < boneCount; ++index) {
                            auto* bone = &bones[index];
                            const std::uint16_t flags = bone->flags;
                            const mdl::BoneType type = bone->type;
                            if ((flags & mdl::kBoneFlagVisible) == 0 ||
                                type >= mdl::BoneType::FixedAxis || filtered(bone) ||
                                (bone->tailBone <= 0 && !(model->physicsMode == 2 &&
                                                          (flags & mdl::kBoneFlagTailIsBone) == 0)))
                                continue;

                            bool inActiveRelationship = false;
                            for (int relation = 0;
                                 relationships != nullptr && relation < relationshipCount;
                                 ++relation) {
                                const mdl::IkChain& record = relationships[relation];
                                if (record.enabled == 0)
                                    continue;
                                const std::uint8_t memberCount = record.linkCount;
                                const std::uint16_t* members = record.links;
                                for (int member = 0; members != nullptr && member < memberCount;
                                     ++member) {
                                    if (members[member] != index)
                                        continue;
                                    inActiveRelationship = true;
                                    const D3DCOLOR color =
                                        active != nullptr && active[index]
                                            ? (index == selected ? 0xFFFF0000u : 0xFFC80000u)
                                            : (secondary != nullptr && secondary[index]
                                                   ? 0xFF64FF64u
                                                   : 0xFFFF9B00u);
                                    if (emitBone(bone, color))
                                        boneResult.linePrimitiveCount += 2;
                                }
                            }
                            if (!inActiveRelationship) {
                                const D3DCOLOR color =
                                    active != nullptr && active[index]
                                        ? (index == selected ? 0xFFFF0000u : 0xFFC80000u)
                                        : (secondary != nullptr && secondary[index] ? 0xFF64FF64u
                                                                                    : 0xFF6464E6u);
                                if (emitBone(bone, color))
                                    boneResult.linePrimitiveCount += 2;
                            }
                        }

                        // 0x49A9F9..0x49AB2B: one black centre line per
                        // active relationship record, between +0 and +4.
                        for (int relation = 0;
                             relationships != nullptr && relation < relationshipCount; ++relation) {
                            const mdl::IkChain& record = relationships[relation];
                            if (record.enabled == 0)
                                continue;
                            const int first = record.boneIndex;
                            const int second = record.targetBone;
                            if (first < 0 || first >= boneCount || second < 0 ||
                                second >= boneCount)
                                continue;
                            auto* a = &bones[first];
                            auto* b = &bones[second];
                            if ((a->flags & mdl::kBoneFlagVisible) == 0 ||
                                (b->flags & mdl::kBoneFlagVisible) == 0 ||
                                a->screenX == kOffscreenBone || a->screenY == kOffscreenBone ||
                                b->screenX == kOffscreenBone || b->screenY == kOffscreenBone)
                                continue;
                            if (boneResult.linePrimitiveCount >= kLineCapacity)
                                break;
                            AppendLine(lines, a->screenX, a->screenY, b->screenX, b->screenY,
                                       0xFF000000u);
                            ++boneResult.linePrimitiveCount;
                        }
                    }

                    // 0x49AB4A..0x49AE33: the selected bone gets a second V
                    // in every cursor mode except 2.
                    if (editMode != ViewportEditMode::None && selected >= 0 &&
                        selected < boneCount) {
                        auto* bone = &bones[selected];
                        const std::uint16_t flags = bone->flags;
                        const int linked = bone->tailBone;
                        if ((flags & mdl::kBoneFlagVisible) != 0 &&
                            bone->type < mdl::BoneType::FixedAxis && !filtered(bone) &&
                            linked > 0 && linked < boneCount && bone->screenX != kOffscreenBone &&
                            bone->screenY != kOffscreenBone &&
                            bones[linked].screenX != kOffscreenBone &&
                            bones[linked].screenY != kOffscreenBone &&
                            boneResult.linePrimitiveCount + 2 <= kLineCapacity &&
                            AppendBoneV(lines, bone->screenX, bone->screenY, bones[linked].screenX,
                                        bones[linked].screenY, scale, 0xFFFF3232u)) {
                            boneResult.linePrimitiveCount += 2;
                        }
                    }
                    LineVertex* const lineBegin = lines - 2 * boneResult.linePrimitiveCount;
                    DumpVertexBatch("line", lineBegin, boneResult.linePrimitiveCount, 40);
                    lineVb->Unlock();
                    // 0x46BF4D adds the returned absolute line counter to
                    // the global count; retain that original quirk exactly.
                    app->LineOverlayPrimitiveCount() =
                        static_cast<std::uint32_t>(std::min<std::size_t>(
                            incomingLineCount + boneResult.linePrimitiveCount, kLineCapacity));
                }
            }

            // 0x49AE4C..0x49C1E5: exact common bone-marker atlas cells.
            if (bones != nullptr) {
                for (int index = 0; index < boneCount; ++index) {
                    auto* bone = &bones[index];
                    const std::uint16_t flags = bone->flags;
                    const mdl::BoneType type = bone->type;
                    if ((flags & mdl::kBoneFlagVisible) == 0)
                        continue;

                    float v0 = 0.0f;
                    float v1 = 0.0f;
                    const bool isActive = active != nullptr && active[index] != 0;
                    const bool isSecondary = secondary != nullptr && secondary[index] != 0;
                    bool emit = false;
                    if (editMode > ViewportEditMode::None) {
                        if (index != selected && isActive &&
                            (type == mdl::BoneType::Move || type == mdl::BoneType::Ik)) {
                            v0 = type == mdl::BoneType::Move ? 0.034456f : 0.104768f;
                            v1 = type == mdl::BoneType::Move ? 0.069058999f : 0.13937099f;
                            emit = true;
                        }
                    } else if (editMode < ViewportEditMode::None && !filtered(bone)) {
                        const int state = isActive ? 0 : (isSecondary ? 1 : 2);
                        switch (type) {
                        case mdl::BoneType::RotateMove:
                        case mdl::BoneType::RotateGrant:
                        case mdl::BoneType::Effector: {
                            const float starts[] = {0.0f, 0.17508f, 0.52664f};
                            const float ends[] = {0.033902999f, 0.209683f, 0.561243f};
                            v0 = starts[state];
                            v1 = ends[state];
                            emit = true;
                            break;
                        }
                        case mdl::BoneType::Move: {
                            const float starts[] = {0.034456f, 0.210236f, 0.56179601f};
                            const float ends[] = {0.069058999f, 0.244839f, 0.59639901f};
                            v0 = starts[state];
                            v1 = ends[state];
                            emit = true;
                            break;
                        }
                        case mdl::BoneType::Ik: {
                            const float starts[] = {0.104768f, 0.28054801f, 0.63210797f};
                            const float ends[] = {0.13937099f, 0.31515101f, 0.66671097f};
                            v0 = starts[state];
                            v1 = ends[state];
                            emit = true;
                            break;
                        }
                        case mdl::BoneType::UnderIk: {
                            const bool ik = (flags & mdl::kBoneFlagFixedAxis) != 0;
                            const float startsIk[] = {0.77328497f, 0.73812902f, 0.70297301f};
                            const float endsIk[] = {0.80788797f, 0.77273202f, 0.73757601f};
                            const float starts[] = {0.069611996f, 0.24539199f, 0.59695202f};
                            const float ends[] = {0.104215f, 0.27999499f, 0.63155502f};
                            v0 = ik ? startsIk[state] : starts[state];
                            v1 = ik ? endsIk[state] : ends[state];
                            emit = true;
                            break;
                        }
                        case mdl::BoneType::FixedAxis: {
                            const float starts[] = {0.139924f, 0.31570399f, 0.66726398f};
                            const float ends[] = {0.174527f, 0.35030699f, 0.70186698f};
                            v0 = starts[state];
                            v1 = ends[state];
                            emit = true;
                            break;
                        }
                        default:
                            break;
                        }
                    }
                    if (emit) {
                        float left = 0.0f;
                        float top = 0.0f;
                        float right = 0.0f;
                        float bottom = 0.0f;
                        BoneMarkerBounds(bone->screenX, bone->screenY, scale, &left, &top, &right,
                                         &bottom);
                        append(left, top, right, bottom, 0.46414399f, v0, 0.49874699f, v1);
                    }
                }

                // 0x49C1ED..0x49C80C: every mode except 2 appends one final
                // selected marker from the dedicated atlas family.
                if (editMode != ViewportEditMode::None && selected >= 0 && selected < boneCount) {
                    auto* bone = &bones[selected];
                    const std::uint16_t flags = bone->flags;
                    const bool filteredInMode2 =
                        physMode == 2 && bone->hasRigidBody && bone->physicsDisabled == 0;
                    float v0 = 0.0f;
                    float v1 = 0.0f;
                    bool emit = false;
                    if ((flags & mdl::kBoneFlagVisible) != 0 && !filteredInMode2) {
                        switch (bone->type) {
                        case mdl::BoneType::RotateMove:
                            v0 = 0.35086f;
                            v1 = 0.385463f;
                            emit = true;
                            break;
                        case mdl::BoneType::Move:
                            v0 = 0.38601601f;
                            v1 = 0.42061901f;
                            emit = true;
                            break;
                        case mdl::BoneType::Ik:
                        case mdl::BoneType::Unused3:
                            v0 = 0.456328f;
                            v1 = 0.490931f;
                            emit = true;
                            break;
                        case mdl::BoneType::UnderIk:
                            if ((flags & mdl::kBoneFlagFixedAxis) != 0) {
                                v0 = 0.77328497f;
                                v1 = 0.80788797f;
                            } else {
                                v0 = 0.42117199f;
                                v1 = 0.45877501f;
                            }
                            emit = true;
                            break;
                        case mdl::BoneType::RotateGrant:
                        case mdl::BoneType::Effector:
                            v0 = 0.0f;
                            v1 = 0.033902999f;
                            emit = true;
                            break;
                        case mdl::BoneType::FixedAxis:
                            v0 = 0.49148399f;
                            v1 = 0.52608699f;
                            emit = true;
                            break;
                        default:
                            break;
                        }
                    }
                    if (emit) {
                        float left = 0.0f;
                        float top = 0.0f;
                        float right = 0.0f;
                        float bottom = 0.0f;
                        BoneMarkerBounds(boneResult.selectedX, boneResult.selectedY, scale, &left,
                                         &top, &right, &bottom);
                        append(left, top, right, bottom, 0.46414399f, v0, 0.49874699f, v1);
                    }
                }
            }

            app->ViewportToolCenterX() = boneResult.selectedX;
            app->ViewportToolCenterY() = boneResult.selectedY;
            app->state.selectedClipW = boneResult.selectedClipW;
        }
    }

    // 0x46C297..0x46C6C5: with no selected model, the camera look-at point
    // projects to the exact viewport centre. The original uses asymmetric
    // -9.5/+8.5 extents so texels land on the same pixels.
    if (app->CameraMode() != 0 && app->PlaybackActive() == 0 && app->CameraParentModel() < 0) {
        const float cx = static_cast<float>((view.left + view.right) / 2);
        const float cy = static_cast<float>((view.top + view.bottom) / 2);
        append(cx - scale * 9.5f, cy - scale * 9.5f, cx + scale * 8.5f, cy + scale * 8.5f,
               0.46414399f, 0.35086f, 0.49874699f, 0.385463f);
    }

    // 0x46C414..0x46C6C5: global/local target strip. All three variants
    // occupy the same 120x30 rectangle and select a vertical atlas band.
    const bool playback = app->PlaybackActive() != 0;
    if (!playback) {
        float targetV0 = 0.470705f;
        float targetV1 = 0.52734601f;
        const auto target = app->state.coordinateSystem;
        if (target == ViewportCoordinates::World) {
            targetV0 = 0.52929902f;
            targetV1 = 0.58594f;
        } else if (target == ViewportCoordinates::Accessory) {
            targetV0 = 0.58789301f;
            targetV1 = 0.64453399f;
        }
        append(right - scale * 130.0f, bottom - scale * 115.0f, right - scale * 10.0f,
               bottom - scale * 85.0f, 0.001953f, targetV0, 0.23242199f, targetV1);
    }

    // 0x46C6E2..0x46CE84: camera and bone operation rows. Playback takes
    // LABEL_105 and deliberately emits neither rows nor highlights.
    if (!playback) {
        if (app->CameraMode() != 0) {
            append(right - scale * 130.0f, bottom - scale * 80.0f, right - scale * 10.0f,
                   bottom - scale * 50.0f, 0.001953f, 0.41210899f, 0.23242199f, 0.46875f);
            append(right - scale * 130.0f, bottom - scale * 40.0f, right - scale * 10.0f,
                   bottom - scale * 10.0f, 0.001953f, 0.177734f, 0.23242199f, 0.234375f);
        } else {
            const auto rows = app->state.boneAxisRows;
            if (rows <= BoneAxisRows::Disabled) {
                const bool dimTranslation = !TranslationEnabled(rows);
                const bool dimRotation = !RotationEnabled(rows);
                append(right - scale * 130.0f, bottom - scale * 80.0f, right - scale * 10.0f,
                       bottom - scale * 50.0f, 0.001953f, dimRotation ? 0.35351601f : 0.29492199f,
                       0.23242199f, dimRotation ? 0.41015601f : 0.35156301f);
                append(right - scale * 130.0f, bottom - scale * 40.0f, right - scale * 10.0f,
                       bottom - scale * 10.0f, 0.001953f, dimTranslation ? 0.119141f : 0.060547002f,
                       0.23242199f, dimTranslation ? 0.175781f : 0.117188f);
            }
        }

        const auto operation = app->ViewportToolOperation();
        for (const auto& button : kViewportAxisButtons) {
            if (!button.Matches(operation))
                continue;
            const int column = button.column;
            const int row = button.rotation ? 0 : 1;
            const float x0 = right - scale * (130.0f - 40.0f * column);
            const float y0 = bottom - scale * (80.0f - 40.0f * row);
            const float u0 = 0.001953f + 0.078125f * column;
            const float v0 = row == 0 ? 0.23632801f : 0.001953f;
            append(x0, y0, x0 + scale * 40.0f, y0 + scale * 30.0f, u0, v0,
                   column == 2 ? 0.23242199f : u0 + 0.078125f, row == 0 ? 0.29296899f : 0.058594f);
            break;
        }

        if (app->CameraMode() == 0) {
            const float x = static_cast<float>(app->ViewportToolCenterX());
            const float y = static_cast<float>(app->ViewportToolCenterY());
            if (app->EditMode() == ViewportEditMode::Rotate) {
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
                append(x - 45.0f, y - 45.0f, x + 45.0f, y + 45.0f, u0, v0, u0 + 0.25f, v0 + 0.25f);
            } else if (app->EditMode() == ViewportEditMode::Move) {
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
                append(x - 13.0f, y - 67.0f, x + 62.0f, y + 8.0f, u0, v0, u0 + 0.25f, v0 + 0.25f);
            }
        }
    }

    DumpVertexBatch("sprite", spriteBegin, app->SpriteOverlayPrimitiveCount(), 84);
    vb->Unlock();
}

} // namespace mikudancestudio
