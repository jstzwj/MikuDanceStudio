#include "camera.hpp"

#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/ported_funcs.hpp"

#include <cstring>

namespace mikudancestudio {
namespace {

void BoneWorldPosition(const mdl::BoneRecord& bone, float position[3]) {
    for (int row = 0; row < 3; ++row) {
        position[row] = bone.matInit[row] * bone.position[0] +
                        bone.matInit[4 + row] * bone.position[1] +
                        bone.matInit[8 + row] * bone.position[2] + bone.matInit[12 + row];
    }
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
    // In model editing the pivot follows the selected bone unless Track takes over.
    float focus[3]{};
    const int targetModel = app->CameraParentModel();
    const int targetBone = app->CameraParentBone();
    const bool cameraView =
        app->CameraMode() != 0 || (app->state.followCameraEnabled != 0 &&
                                   (app->PlaybackActive() != 0 ||
                                    (targetModel >= 0 && app->SelectedModelSlot() == targetModel)));
    if (cameraView) {
        if (targetModel < 0) {
            focus[0] = app->CameraPositionX();
            focus[1] = app->CameraPositionY();
            focus[2] = app->CameraPositionZ();
        } else {
            const auto& bone = app->ModelSlot(targetModel)->boneTable[targetBone];
            BoneWorldPosition(bone, focus);
            app->ViewOffsetX() = app->CameraPositionX();
            app->ViewOffsetY() = app->CameraPositionY();
            app->CameraDistance() = app->CameraPositionZ();
        }
    } else if (app->CameraReferenceMode() == CameraAttachmentReference::ModelRoot) {
        auto* model = app->SelectedModel();
        const auto& bone = model->boneTable[model->centerBone];
        std::memcpy(focus, &bone.matInit[12], sizeof(focus));
    } else if (app->CameraReferenceMode() == CameraAttachmentReference::SelectedBone) {
        auto* model = app->SelectedModel();
        const int selected = model->selectedBone;
        if (selected >= 0)
            BoneWorldPosition(model->boneTable[selected], focus);
    }
    D3DXMATRIX translation, rotation, axis, attachment;
    D3DXMatrixTranslation(&translation, -focus[0], -focus[1], -focus[2]);
    D3DXMatrixRotationY(&rotation, app->CameraYaw());
    D3DXMatrixRotationX(&axis, app->CameraPitch());
    D3DXMatrixMultiply(&rotation, &rotation, &axis);
    D3DXMatrixRotationZ(&axis, app->CameraRoll());
    D3DXMatrixMultiply(&rotation, &rotation, &axis);

    D3DXMatrixIdentity(&attachment);
    if (app->state.followCameraEnabled != 0 || app->CameraMode() != 0) {
        if (targetModel >= 0 && app->CameraAttachmentTransformSuppressed() == 0) {
            // A tracked bone contributes only its transposed rotation.
            const auto& bone = app->ModelSlot(targetModel)->boneTable[targetBone];
            for (int row = 0; row < 3; ++row)
                for (int col = 0; col < 3; ++col)
                    attachment.m[row][col] = bone.matInit[col * 4 + row];
        } else {
            app->CameraAttachmentBasis() = attachment;
        }
    } else {
        attachment = app->CameraAttachmentBasis();
    }
    D3DXMatrixMultiply(&rotation, &attachment, &rotation);
    app->ViewRotationTransform() = rotation;

    const float* light = app->LightDirection();
    const auto component = [&](int column) {
        return (rotation.m[1][column] * light[1] + rotation.m[0][column] * light[0]) +
               rotation.m[2][column] * light[2];
    };
    app->SceneLight().Direction = {component(0), component(1), component(2)};
    auto* renderer = app->Renderer();
    auto* device = renderer->device;
    device->SetLight(0, &app->SceneLight());

    D3DXMATRIX world;
    D3DXMatrixMultiply(&world, &translation, &rotation);
    device->SetTransform(D3DTS_WORLD, &world);

    // The viewport supplies the perspective projection. Orthographic mode overrides it.
    if (app->CameraPerspective())
        SetOrthographicProjection(*renderer, app->CameraDistance());

    const D3DXVECTOR3 eye(app->ViewOffsetX(), app->ViewOffsetY(), app->CameraDistance());
    const D3DXVECTOR3 target(eye.x, eye.y, eye.z + 80.0f);
    const D3DXVECTOR3 up(0.0f, 1.0f, 0.0f);
    D3DXMATRIX view;
    D3DXMatrixLookAtLH(&view, &eye, &target, &up);
    device->SetTransform(D3DTS_VIEW, &view);
    return {world, view};
}

} // namespace mikudancestudio
