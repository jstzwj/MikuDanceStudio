#include "camera.hpp"
#include "../model/bone_position.hpp"

#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/ported_funcs.hpp"

#ifdef MIKUDANCESTUDIO_DIAG
#include <cstdio>
#include <cstdlib>
#endif

namespace mikudancestudio {
namespace {

D3DXVECTOR3 BonePoint(const mdl::BoneRecord& bone) {
    float point[3];
    BoneWorldPosition(point, bone);
    return {point[0], point[1], point[2]};
}

const mdl::BoneRecord* CameraParent(MMDApp& app) {
    const int slot = app.CameraParentModel();
    if (slot < 0 || slot >= kModelSlotCount)
        return nullptr;
    const auto* model = app.ModelSlot(slot);
    const int index = app.CameraParentBone();
    if (!model || !model->boneTable || index < 0 || static_cast<unsigned>(index) >= model->boneCount)
        return nullptr;
    return &model->boneTable[index];
}

enum class MissingSelection { Origin, FirstBone };

D3DXVECTOR3 ReferencePoint(const MMDApp& app, CameraAttachmentReference mode,
                           MissingSelection fallback) {
    const auto* model = app.SelectedModelSlot() < kModelSlotCount ? app.SelectedModel() : nullptr;
    if (!model || !model->boneTable)
        return {0, 0, 0};
    if (mode == CameraAttachmentReference::ModelRoot &&
        static_cast<unsigned>(model->centerBone) < model->boneCount) {
        const auto& matrix = model->boneTable[model->centerBone].matInit;
        return {matrix[12], matrix[13], matrix[14]};
    }
    if (mode == CameraAttachmentReference::SelectedBone) {
        int index = model->selectedBone;
        if (index < 0 && fallback == MissingSelection::FirstBone)
            index = 0;
        if (index >= 0 && static_cast<unsigned>(index) < model->boneCount)
            return BonePoint(model->boneTable[index]);
    }
    return {0, 0, 0};
}

D3DXMATRIX CameraRotation(MMDApp& app) {
    D3DXMATRIX rotation, axis;
    D3DXMatrixRotationY(&rotation, app.CameraYaw());
    D3DXMatrixRotationX(&axis, app.CameraPitch());
    D3DXMatrixMultiply(&rotation, &rotation, &axis);
    D3DXMatrixRotationZ(&axis, app.CameraRoll());
    D3DXMatrixMultiply(&rotation, &rotation, &axis);
    return rotation;
}

D3DXMATRIX ParentBasis(const mdl::BoneRecord& bone) {
    D3DXMATRIX basis;
    D3DXMatrixIdentity(&basis);
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 3; ++col)
            basis.m[row][col] = bone.matInit[col * 4 + row];
    return basis;
}

// MMD rotates both translations before subtracting. Rounding the difference
// in world space first changes the view after repeated reference switches.
D3DXVECTOR3 ViewDifference(const D3DXMATRIX& rotation, D3DXVECTOR3 from, D3DXVECTOR3 to) {
    const auto translate = [&](D3DXVECTOR3 point) {
        D3DXMATRIX translated;
        D3DXMatrixTranslation(&translated, point.x, point.y, point.z);
        D3DXMatrixMultiply(&translated, &translated, &rotation);
        return D3DXVECTOR3(translated._41, translated._42, translated._43);
    };
    const auto first = translate(from);
    const auto second = translate(to);
    return {first.x - second.x, first.y - second.y, first.z - second.z};
}

D3DXVECTOR3 Negated(D3DXVECTOR3 point) {
    return {-point.x, -point.y, -point.z};
}

void SubtractViewOffset(MMDApp& app, const D3DXVECTOR3& delta) {
    app.ViewOffsetX() -= delta.x;
    app.ViewOffsetY() -= delta.y;
    app.CameraDistance() -= delta.z;
}

D3DXVECTOR3 CameraFocus(MMDApp& app, const mdl::BoneRecord* parent) {
    const bool tracking =
        app.state.followCameraEnabled &&
        (app.PlaybackActive() || app.SelectedModelSlot() == app.CameraParentModel());
    if (app.CameraMode() || tracking) {
        if (!parent)
            return {app.CameraPositionX(), app.CameraPositionY(), app.CameraPositionZ()};
        app.ViewOffsetX() = app.CameraPositionX();
        app.ViewOffsetY() = app.CameraPositionY();
        app.CameraDistance() = app.CameraPositionZ();
        return BonePoint(*parent);
    }

    return ReferencePoint(app, app.CameraReferenceMode(), MissingSelection::Origin);
}

// Track can rotate the view even when the editing pivot belongs to another model.
D3DXMATRIX CameraBasis(MMDApp& app, const mdl::BoneRecord* parent) {
    if (app.state.followCameraEnabled || app.CameraMode()) {
        if (parent && !app.CameraAttachmentTransformSuppressed())
            return ParentBasis(*parent);
        ResetCameraBasis(app);
    }
    return D3DXMATRIX(app.CameraAttachmentBasis());
}

void SetViewLight(MMDApp& app, IDirect3DDevice9& device, const D3DXMATRIX& rotation) {
    // Ground shadows and LightDir still need the unrotated key direction.
    const float* light = app.LightDirection();
    const auto component = [&](int column) {
        return (rotation.m[1][column] * light[1] + rotation.m[0][column] * light[0]) +
               rotation.m[2][column] * light[2];
    };
    auto& viewLight = app.SceneLight();
    viewLight.Direction = {component(0), component(1), component(2)};
    device.SetLight(0, &viewLight);
}

void SetOrthographicProjection(D3DRenderer& renderer, float distance) {
    D3DMATRIX projection{};
    projection._11 = -2.0f / distance;
    projection._22 = projection._11 * renderer.aspectRatio;
    projection._33 = 0.0013f;
    projection._44 = 1.0f;
    renderer.device->SetTransform(D3DTS_PROJECTION, &projection);
}

} // namespace

void ResetCameraBasis(MMDApp& app) {
    D3DXMATRIX identity;
    D3DXMatrixIdentity(&identity);
    app.CameraAttachmentBasis() = identity;
}

void DetachCameraParent(MMDApp& app) {
    if (const auto* parent = CameraParent(app)) {
        BoneWorldPosition(app.CameraPosition(), *parent);
        app.CameraDistance() = -20.0f;
        app.CameraPitch() = app.CameraYaw() = app.CameraRoll() = 0.0f;
    }
    app.CameraParentModel() = -1;
}

void AdjustCameraReference(MMDApp& app, CameraAttachmentReference previous) {
    auto rotation = CameraRotation(app);
    if (app.CameraParentModel() >= 0) {
        const D3DXMATRIX saved(app.CameraAttachmentBasis());
        D3DXMatrixMultiply(&rotation, &saved, &rotation);
    }
    const auto origin = [&](CameraAttachmentReference mode) {
        return Negated(ReferencePoint(app, mode, MissingSelection::FirstBone));
    };
    const auto delta = ViewDifference(rotation, origin(previous), origin(app.CameraReferenceMode()));
    SubtractViewOffset(app, delta);
}

void PostModelReload(MMDApp* app) {
#ifdef MIKUDANCESTUDIO_DIAG
    if (const auto* path = std::getenv("MIKUDANCESTUDIO_TRACE_REC")) {
        if (auto* file = std::fopen(path, "a")) {
            std::fprintf(file, "PostModelReload targetSlot=%d\n", app->CameraParentModel());
            std::fclose(file);
        }
    }
#endif
    const auto* parent = CameraParent(*app);
    auto rotation = CameraRotation(*app);
    const auto fallback = parent ? MissingSelection::FirstBone : MissingSelection::Origin;
    const auto reference = ReferencePoint(*app, app->CameraReferenceMode(), fallback);
    if (parent) {
        const auto basis = ParentBasis(*parent);
        app->CameraAttachmentBasis() = basis;
        D3DXMatrixMultiply(&rotation, &basis, &rotation);
        const auto delta = ViewDifference(rotation, BonePoint(*parent), reference);
        app->ViewOffsetX() = delta.x + app->CameraPositionX();
        app->ViewOffsetY() = delta.y + app->CameraPositionY();
        app->CameraDistance() = delta.z + app->CameraPositionZ();
    } else {
        const D3DXVECTOR3 focus(app->CameraPositionX(), app->CameraPositionY(), app->CameraPositionZ());
        SubtractViewOffset(*app, ViewDifference(rotation, Negated(focus), Negated(reference)));
    }
}

D3DXVECTOR3 CameraEye(MMDApp& app) {
    return {app.ViewOffsetX(), app.ViewOffsetY(), app.CameraDistance()};
}

void ApplyCameraProjection(MMDApp& app) {
    auto* renderer = app.Renderer();
    if (!renderer || !renderer->device)
        return;
    constexpr float radiansPerDegree = 0.01745329238474369f;
    const float angle = app.CameraFov() * radiansPerDegree;
    D3DXMATRIX projection;
    D3DXMatrixPerspectiveFovLH(&projection, angle, renderer->aspectRatio, 1.0f, 100000.0f);
    renderer->device->SetTransform(D3DTS_PROJECTION, &projection);
}

FrameTransforms SetupFrameWorldTransform(MMDApp* app) {
    const auto* parent = CameraParent(*app);
    const auto focus = CameraFocus(*app, parent);
    D3DXMATRIX translation;
    D3DXMatrixTranslation(&translation, -focus.x, -focus.y, -focus.z);
    auto rotation = CameraRotation(*app);
    const auto attachment = CameraBasis(*app, parent);
    D3DXMatrixMultiply(&rotation, &attachment, &rotation);
    app->ViewRotationTransform() = rotation;

    auto* renderer = app->Renderer();
    auto* device = renderer->device;
    SetViewLight(*app, *device, rotation);

    D3DXMATRIX world;
    D3DXMatrixMultiply(&world, &translation, &rotation);
    device->SetTransform(D3DTS_WORLD, &world);

    // The viewport supplies the perspective projection. Orthographic mode overrides it.
    if (app->CameraPerspective())
        SetOrthographicProjection(*renderer, app->CameraDistance());

    const auto eye = CameraEye(*app);
    const D3DXVECTOR3 target(eye.x, eye.y, eye.z + 80.0f);
    const D3DXVECTOR3 up(0.0f, 1.0f, 0.0f);
    D3DXMATRIX view;
    D3DXMatrixLookAtLH(&view, &eye, &target, &up);
    device->SetTransform(D3DTS_VIEW, &view);
    return {world, view};
}

} // namespace mikudancestudio
