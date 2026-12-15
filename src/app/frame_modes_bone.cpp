#include "mikudancestudio/bone_axis.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "bone_selection.hpp"
#include "pump_input.hpp"

#if defined(_M_IX86)
#include "mikudancestudio/mmd_math.hpp"
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <string_view>

namespace mikudancestudio {
namespace {

using Drag = ViewportDragMode;
using Scalar = ViewportDragScalar;
using Vector = std::array<float, 3>;

float Sin(float angle) {
#if defined(_M_IX86)
    return mmd_math::sinTimes(angle, 1);
#else
    return std::sin(angle);
#endif
}

float Cos(float angle) {
#if defined(_M_IX86)
    return mmd_math::cosine(angle);
#else
    return std::cos(angle);
#endif
}

Vector Normalize(Vector v) {
    d3dx::Api::vec3Normalize(v.data(), v.data());
    return v;
}

Vector Cross(const Vector& a, const Vector& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

bool UsesArmBasis(const mdl::BoneRecord& bone) {
    // Bone names are stored in CP932. Finger names also include a joint number.
    constexpr std::string_view finger = "\x8E\x77";
    constexpr std::string_view left = "\x8D\xB6", right = "\x89\x45";
    constexpr std::string_view arm = "\x98\x72", elbow = "\x82\xD0\x82\xB6",
                               wrist = "\x8E\xE8\x8E\xF1";
    const std::string_view name(bone.name, strnlen_s(bone.name, sizeof bone.name));
    if (name.find(finger) != name.npos)
        return true;
    if (name.substr(0, 2) != left && name.substr(0, 2) != right)
        return false;
    const auto part = name.substr(2);
    return part == arm || part == elbow || part == wrist;
}

} // namespace

void BoneLocalAxes(const mdl::ModelRecord* model, float out[16]) {
    std::fill_n(out, 16, 0.0f);
    out[0] = out[5] = out[10] = out[15] = 1;
    if (!HasActiveBone(model))
        return;

    const auto& bone = model->boneTable[model->selectedBone];
    const auto& axes = bone.localAxes;
    if (model->physicsMode == 2 && (axes[0] != 0 || axes[1] != 0 || axes[2] != 0)) {
        const auto x = Normalize({axes[0], axes[1], axes[2]});
        const auto zHint = Normalize({axes[3], axes[4], axes[5]});
        const auto y = Normalize(Cross(x, zHint));
        const auto z = Normalize(Cross(x, y));
        std::copy(x.begin(), x.end(), out);
        std::copy(y.begin(), y.end(), out + 4);
        std::copy(z.begin(), z.end(), out + 8);
        return;
    }

    if (!UsesArmBasis(bone) || bone.tailBone < 0 ||
        static_cast<unsigned>(bone.tailBone) >= model->boneCount)
        return;
    const auto& tail = model->boneTable[bone.tailBone];
    const float dx = tail.position[0] - bone.position[0];
    const float dy = tail.position[1] - bone.position[1];
    const float length = std::sqrt(dx * dx + dy * dy);
    if (length > 0) {
        out[0] = out[5] = dx / length;
        out[1] = dy / length;
        out[4] = -out[1];
    }
}

namespace {

// The pose maps local vectors into the scene. For each selected root the
// inverse conversion uses the rows of its own world basis.
Vector ToWorld(const mdl::BoneRecord& bone, const Vector& v, bool point = false) {
    const auto& m = bone.matInit;
    Vector result;
    for (int i = 0; i < 3; ++i) {
        const Scalar component =
            Scalar(v[0]) * m[i] + Scalar(v[1]) * m[4 + i] + Scalar(v[2]) * m[8 + i];
        result[i] = static_cast<float>(point ? component + m[12 + i] : component);
    }
    return result;
}

Vector WorldPosition(const mdl::BoneRecord& bone) {
    return ToWorld(bone, {bone.position[0], bone.position[1], bone.position[2]}, true);
}

Vector ToBone(const mdl::BoneRecord& bone, const Vector& world) {
    Vector result;
    for (int i = 0; i < 3; ++i) {
        const float* row = bone.matWorld + 4 * i;
        result[i] = static_cast<float>(Scalar(world[0]) * row[0] + Scalar(world[1]) * row[1] +
                                       Scalar(world[2]) * row[2]);
    }
    return result;
}

Vector LocalAxisInWorld(const mdl::ModelRecord& model, int axis, float distance) {
    float basis[16];
    BoneLocalAxes(&model, basis);
    const float* row = basis + 4 * axis;
    return ToWorld(model.boneTable[model.selectedBone],
                   {row[0] * distance, row[1] * distance, row[2] * distance});
}

template <class Edit> void EditSelectedRoots(mdl::ModelRecord& model, int exclude, Edit edit) {
    if (!model.boneSelection)
        return;
    for (unsigned i = 0; i < model.boneCount; ++i) {
        if (static_cast<int>(i) == exclude || !(model.boneSelection[i] & 1))
            continue;
        auto& bone = model.boneTable[i];
        if (bone.type != mdl::BoneType::Move && bone.type != mdl::BoneType::Ik)
            continue;
        // A selected parent already carries this bone along.
        if (bone.parent >= 0 && static_cast<unsigned>(bone.parent) < model.boneCount &&
            (model.boneSelection[bone.parent] & 1))
            continue;
        if (model.bonePhysicsState)
            model.bonePhysicsState[i] = 1;
        edit(bone);
    }
}

void TranslateSelection(mdl::ModelRecord& model, const Vector& world) {
    EditSelectedRoots(model, -1, [&](mdl::BoneRecord& bone) {
        const auto delta = ToBone(bone, world);
        for (int i = 0; i < 3; ++i)
            bone.trans[i] += delta[i];
    });
}

float ScaleDrag(const MMDApp& app, float amount, float coarse) {
    if (app.ShiftModifierActive())
        return amount * coarse;
    if (app.CtrlModifierActive())
        return amount * 0.1f;
    return amount;
}

void MoveInView(MMDApp& app, mdl::ModelRecord& model, Drag mode) {
    const auto* renderer = app.Renderer();
    if (!renderer || !renderer->screenWidth || !renderer->screenHeight || !app.RenderHeight() ||
        !renderer->viewScale)
        return;

    const bool perspective = app.CameraPerspective() != 0;
    const Scalar depth = app.state.selectedClipW;
    // Each component moves the selection separately, rounding the resulting
    // translation before the second component of a plane drag is applied.
    if (mode != Drag::BoneMoveVertical) {
        Scalar step = (app.MouseX() - app.PreviousMouseX()) * depth / renderer->screenWidth;
        step = step * app.RenderWidth() / app.RenderHeight();
        if (perspective)
            step *= -app.CameraDistance();
        step /= renderer->viewScale;
        if (perspective)
            step *= 0.9f;
        const float distance = ScaleDrag(app, static_cast<float>(step), 10);
        const float yaw = app.CameraYaw();
        TranslateSelection(model, {Cos(yaw) * distance, 0, Sin(yaw) * distance});
    }
    if (mode != Drag::BoneMoveHorizontal) {
        Scalar step = (app.PreviousMouseY() - app.MouseY()) * depth / renderer->screenHeight;
        if (perspective)
            step *= -app.CameraDistance();
        step /= renderer->viewScale;
        step *= perspective ? 0.95f : 1.05f;
        const float distance = ScaleDrag(app, static_cast<float>(step), 10);
        const float pitch = -app.CameraPitch(), yaw = -app.CameraYaw();
        TranslateSelection(model, {Sin(yaw) * Sin(pitch) * distance, Cos(pitch) * distance,
                                   Cos(yaw) * Sin(pitch) * distance});
    }
}

void MoveAlongAxis(MMDApp& app, mdl::ModelRecord& model, int axis) {
    const auto step = PositionDragStep(app);
    const int dy = app.MouseY() - app.PreviousMouseY();
    const float distance = static_cast<float>((axis == 2 ? dy : -dy) * step);
    Vector world{};
    if (app.state.coordinateSystem == ViewportCoordinates::World)
        world[axis] = distance;
    else
        world = LocalAxisInWorld(model, axis, distance);
    TranslateSelection(model, world);
}

float RotationAngle(MMDApp& app, Drag mode) {
    if (mode == Drag::ViewAxisRotateZ) {
        const auto ringAngle = [&](int x, int y) {
            const Scalar dx = x - app.ViewportToolDragOriginX();
            const Scalar dy = y - app.ViewportToolDragOriginY();
            return static_cast<float>(std::atan2(dx, dy) * 0.5f);
        };
        const float current = ringAngle(app.MouseX(), app.MouseY());
        const float previous = ringAngle(app.PreviousMouseX(), app.PreviousMouseY());
        return ScaleDrag(app, current - previous, 5);
    }

    const int pixels = mode == Drag::ViewAxisRotateX ? app.PreviousMouseX() - app.MouseX()
                                                     : app.PreviousMouseY() - app.MouseY();
    return ScaleDrag(app, pixels * 0.005f, 5);
}

Vector RotationAxis(MMDApp& app, const mdl::ModelRecord& model, Drag mode) {
    const auto& bone = model.boneTable[model.selectedBone];
    const float pitch = -app.CameraPitch(), yaw = -app.CameraYaw();
    switch (mode) {
    case Drag::ViewAxisRotateX:
        return ToBone(bone, {Sin(yaw) * Sin(pitch), Cos(pitch), Cos(yaw) * Sin(pitch)});
    case Drag::ViewAxisRotateY:
        return ToBone(bone, {Cos(app.CameraYaw()), 0, Sin(app.CameraYaw())});
    case Drag::ViewAxisRotateZ:
        return ToBone(bone, {Sin(yaw) * Cos(pitch), -Sin(pitch), Cos(yaw) * Cos(pitch)});
    default:
        const int axis = int(mode) - int(Drag::AxisRotateX);
        if (app.state.coordinateSystem == ViewportCoordinates::World)
            return {bone.matWorld[axis], bone.matWorld[4 + axis], bone.matWorld[8 + axis]};
        return Normalize(ToBone(bone, LocalAxisInWorld(model, axis, 1)));
    }
}

void RotateSelection(mdl::ModelRecord& model, const Vector& axis, float angle) {
    auto& active = model.boneTable[model.selectedBone];
    if (model.bonePhysicsState)
        model.bonePhysicsState[model.selectedBone] = 1;
    // The handle sensitivity already supplies the quaternion half-angle.
    const float sine = Sin(angle);
    const float delta[] = {sine * axis[0], sine * axis[1], sine * axis[2], Cos(angle)};
    d3dx::Api::quatMultiply(active.rotQuat, active.rotQuat, delta);

    const auto pivot = WorldPosition(active);
    const float inverse[] = {-delta[0], -delta[1], -delta[2], delta[3]};
    EditSelectedRoots(model, model.selectedBone, [&](mdl::BoneRecord& bone) {
        const auto point = WorldPosition(bone);
        const float offset[] = {point[0] - pivot[0], point[1] - pivot[1], point[2] - pivot[2], 0};
        float intermediate[4], rotated[4];
        d3dx::Api::quatMultiply(intermediate, inverse, offset);
        d3dx::Api::quatMultiply(rotated, intermediate, delta);
        for (int i = 0; i < 3; ++i)
            bone.trans[i] += rotated[i] - offset[i];
        d3dx::Api::quatMultiply(bone.rotQuat, bone.rotQuat, delta);
    });
}

} // namespace

void BoneEditModes(MMDApp* app) {
    const auto mode = app->InteractionDragMode();
    if (mode < Drag::ViewAxisRotateX || mode > Drag::AxisMoveZ)
        return;
    if (app->FrameCopyOrPhysicsDialog()) {
        if (mode >= Drag::AxisMoveX) {
            DragPhysicsAxis(app, int(mode) - int(Drag::AxisMoveX), false);
            return;
        }
        if (mode <= Drag::AxisRotateZ) {
            if (mode >= Drag::AxisRotateX)
                DragPhysicsAxis(app, int(mode) - int(Drag::AxisRotateX), true);
            return;
        }
    }

    auto* model = app->SelectedModel();
    if (!HasActiveBone(model))
        return;
    if (mode >= Drag::AxisMoveX) {
        MoveAlongAxis(*app, *model, int(mode) - int(Drag::AxisMoveX));
    } else if (mode >= Drag::BoneMoveHorizontal) {
        MoveInView(*app, *model, mode);
    } else {
        const auto& active = model->boneTable[model->selectedBone];
        Vector axis;
        if (mdl::HasFixedRotationAxis(active)) {
            float fixed[3];
            if (!mdl::GetFixedRotationAxis(*model, active, fixed))
                return;
            axis = {fixed[0], fixed[1], fixed[2]};
        } else {
            axis = RotationAxis(*app, *model, mode);
        }
        RotateSelection(*model, axis, RotationAngle(*app, mode));
    }
}

} // namespace mikudancestudio
