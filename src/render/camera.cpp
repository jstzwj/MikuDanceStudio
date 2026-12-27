#include "camera.hpp"

#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/ported_funcs.hpp"

namespace mikudancestudio {
namespace {

D3DXVECTOR3 BoneWorldPosition(const mdl::BoneRecord& bone) {
    const auto component = [&](int i) {
        return bone.matInit[i] * bone.position[0] + bone.matInit[4 + i] * bone.position[1] +
               bone.matInit[8 + i] * bone.position[2] + bone.matInit[12 + i];
    };
    return {component(0), component(1), component(2)};
}

const mdl::BoneRecord* CameraParent(MMDApp& app) {
    const int slot = app.CameraParentModel();
    if (slot < 0 || slot >= kModelSlotCount)
        return nullptr;
    const auto* model = app.ModelSlot(slot);
    const int index = app.CameraParentBone();
    if (!model || index < 0 || static_cast<unsigned>(index) >= model->boneCount)
        return nullptr;
    return &model->boneTable[index];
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
        return BoneWorldPosition(*parent);
    }

    const auto* model = app.SelectedModel();
    if (model && app.CameraReferenceMode() == CameraAttachmentReference::ModelRoot) {
        const auto& matrix = model->boneTable[model->centerBone].matInit;
        return {matrix[12], matrix[13], matrix[14]};
    }
    if (model && app.CameraReferenceMode() == CameraAttachmentReference::SelectedBone &&
        model->selectedBone >= 0)
        return BoneWorldPosition(model->boneTable[model->selectedBone]);
    return {0.0f, 0.0f, 0.0f};
}

// Track can rotate the view even when the editing pivot belongs to another model.
D3DXMATRIX CameraBasis(MMDApp& app, const mdl::BoneRecord* parent) {
    if (!app.state.followCameraEnabled && !app.CameraMode())
        return D3DXMATRIX(app.CameraAttachmentBasis());

    D3DXMATRIX basis;
    D3DXMatrixIdentity(&basis);
    if (!parent || app.CameraAttachmentTransformSuppressed()) {
        app.CameraAttachmentBasis() = basis;
        return basis;
    }
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 3; ++col)
            basis.m[row][col] = parent->matInit[col * 4 + row];
    return basis;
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
    D3DXMATRIX translation, rotation, axis;
    D3DXMatrixTranslation(&translation, -focus.x, -focus.y, -focus.z);
    D3DXMatrixRotationY(&rotation, app->CameraYaw());
    D3DXMatrixRotationX(&axis, app->CameraPitch());
    D3DXMatrixMultiply(&rotation, &rotation, &axis);
    D3DXMatrixRotationZ(&axis, app->CameraRoll());
    D3DXMatrixMultiply(&rotation, &rotation, &axis);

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
