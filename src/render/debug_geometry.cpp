#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <d3d9.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <memory>
#include <wrl/client.h>

#include "accessory_render.hpp"
#include "../physics/scene_gizmo_data.hpp"
#include "../model/vertex_layout.hpp"

#include "btBulletDynamicsCommon.h"

#include "mikudancestudio/accessory_layout.hpp"
#include "mikudancestudio/bone_axis.hpp"
#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/mme_bridge.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/model.hpp"

namespace mikudancestudio {
namespace {

void SetVertexColor(IDirect3DVertexBuffer9* buffer, UINT count, D3DCOLOR color) {
    void* data = nullptr;
    if (!buffer || FAILED(buffer->Lock(0, count * sizeof(mdl::EdgeVertex), &data, 0)))
        return;
    auto* vertices = static_cast<mdl::EdgeVertex*>(data);
    for (UINT i = 0; i < count; ++i)
        vertices[i].diffuse = color;
    buffer->Unlock();
}

void SetDebugColor(PhysicsScene* scene, std::uint8_t r, std::uint8_t g, std::uint8_t b) {
    const auto color = D3DCOLOR_XRGB(r, g, b);
    SetVertexColor(scene->gizmoSphereVB, std::size(gizmo::kSphereVertices), color);
    SetVertexColor(scene->gizmoCubeVB, std::size(gizmo::kBoxVertices), color);
    SetVertexColor(scene->gizmoSphere33VB, std::size(gizmo::kHemisphereVertices), color);
    SetVertexColor(scene->gizmoArrowVB, std::size(gizmo::kCylinderVertices), color);
}

void DrawGizmo(IDirect3DDevice9* device, IDirect3DVertexBuffer9* vb, IDirect3DIndexBuffer9* ib,
               UINT vertices, UINT indices, D3DPRIMITIVETYPE type = D3DPT_LINELIST) {
    device->SetFVF(mdl::kEdgeFormat.fvf);
    device->SetStreamSource(0, vb, 0, mdl::kEdgeFormat.stride);
    device->SetIndices(ib);
    const UINT primitives = indices / (type == D3DPT_LINELIST ? 2 : 3);
    mme::DrawIndexedPrimitive(device, type, 0, 0, vertices, 0, primitives);
}

void DrawSphere(PhysicsScene* scene, float radius, const D3DXMATRIX& transform) {
    auto* device = scene->owner->device;
    D3DXMATRIX world, previous;
    D3DXMatrixScaling(&world, radius, radius, radius);
    D3DXMatrixMultiply(&world, &world, &transform);
    device->GetTransform(D3DTS_WORLD, &previous);
    D3DXMatrixMultiply(&world, &world, &previous);
    device->SetTransform(D3DTS_WORLD, &world);
    device->SetTexture(0, nullptr);
    DrawGizmo(device, scene->gizmoSphereVB, scene->gizmoSphereIB, std::size(gizmo::kSphereVertices),
              std::size(gizmo::kSphereIndices));
    device->SetTransform(D3DTS_WORLD, &previous);
}

void DrawBox(PhysicsScene* scene, float x, float y, float z, const D3DXMATRIX& transform) {
    auto* device = scene->owner->device;
    D3DXMATRIX world, previous;
    D3DXMatrixScaling(&world, x * 2.0f, y * 2.0f, z * 2.0f);
    D3DXMatrixMultiply(&world, &world, &transform);
    device->GetTransform(D3DTS_WORLD, &previous);
    D3DXMatrixMultiply(&world, &world, &previous);
    device->SetTransform(D3DTS_WORLD, &world);
    DrawGizmo(device, scene->gizmoCubeVB, scene->gizmoCubeIB, std::size(gizmo::kBoxVertices),
              std::size(gizmo::kBoxIndices));
    device->SetTransform(D3DTS_WORLD, &previous);
}

void DrawCapsule(PhysicsScene* scene, float radius, float halfHeight, const D3DXMATRIX& transform) {
    auto* device = scene->owner->device;
    D3DXMATRIX previous, base, world;
    device->GetTransform(D3DTS_WORLD, &previous);
    D3DXMatrixMultiply(&base, &transform, &previous);

    const auto drawEnd = [&](float scale, float height) {
        D3DXMATRIX scaling, translation;
        D3DXMatrixScaling(&scaling, scale, scale, scale);
        D3DXMatrixTranslation(&translation, 0.0f, height, 0.0f);
        D3DXMatrixMultiply(&world, &scaling, &translation);
        D3DXMatrixMultiply(&world, &world, &base);
        device->SetTransform(D3DTS_WORLD, &world);
        DrawGizmo(device, scene->gizmoSphere33VB, scene->gizmoSphere33IB,
                  std::size(gizmo::kHemisphereVertices), std::size(gizmo::kHemisphereIndices));
    };
    drawEnd(-radius, -halfHeight);
    drawEnd(radius, halfHeight);

    D3DXMatrixScaling(&world, radius, halfHeight * 2.0f, radius);
    D3DXMatrixMultiply(&world, &world, &base);
    device->SetTransform(D3DTS_WORLD, &world);
    DrawGizmo(device, scene->gizmoArrowVB, scene->gizmoIdentityIB,
              std::size(gizmo::kCylinderVertices), std::size(gizmo::kCylinderIndices));
    device->SetTransform(D3DTS_WORLD, &previous);
}

void DrawSelectionBox(PhysicsScene* scene) {
    // The selection draw submits the index count as the vertex range as well.
    constexpr UINT count = std::size(gizmo::kSelectionIndices);
    DrawGizmo(scene->owner->device, scene->gizmoBoxSelVB, scene->gizmoBoxSelIB, count, count,
              D3DPT_TRIANGLELIST);
}

void BulletTransformToMatrix(const btTransform& source, D3DXMATRIX* out) {
    D3DXMatrixIdentity(out);
    const btMatrix3x3& basis = source.getBasis();
    for (int row = 0; row < 3; ++row)
        for (int column = 0; column < 3; ++column)
            out->m[row][column] = basis[column][row];
    const btVector3& origin = source.getOrigin();
    out->m[3][0] = origin.x();
    out->m[3][1] = origin.y();
    out->m[3][2] = origin.z();
}

void DrawAxisMesh(mdl::AccessoryRecord* axis, MMDApp* app) {
    D3DRenderer* sub = app->Renderer();
    auto* device = sub->device;
    mdl::AccessoryRecord& gizmo = *axis;
    const DWORD count = gizmo.materialCount;
    auto* materials = gizmo.materials;
    for (DWORD i = 0; i < count; ++i) {
        device->SetMaterial(&materials[i]);
        device->SetTexture(0, nullptr);
        mme::DrawAccessorySubset(app, axis, i);
    }
}

void AttachToBone(MMDApp* app, D3DXMATRIX* world, int boneIndex) {
    const auto* model = app->SelectedModel();
    const auto& bone = model->boneTable[boneIndex < 0 ? 0 : boneIndex];
    const auto pose = d3dx::LoadMatrix(bone.matInit);
    D3DXMATRIX translation;
    D3DXMatrixTranslation(&translation, bone.position[0], bone.position[1], bone.position[2]);
    D3DXMatrixMultiply(world, world, &translation);
    D3DXMatrixMultiply(world, world, &pose);
}

D3DXMATRIX DebugTransform(const float* rotation, const float* position, bool joint) {
    D3DXMATRIX world, part;
    D3DXMatrixRotationZ(&world, rotation[2]);
    D3DXMatrixRotationX(&part, rotation[0]);
    D3DXMatrixMultiply(&world, &world, &part);
    if (joint) {
        D3DXMatrixScaling(&part, 1.5f, 1.5f, 1.5f);
        D3DXMatrixMultiply(&world, &part, &world);
    }
    D3DXMatrixRotationY(&part, rotation[1]);
    D3DXMatrixMultiply(&world, &world, &part);
    D3DXMatrixTranslation(&part, position[0], position[1], position[2]);
    D3DXMatrixMultiply(&world, &world, &part);
    return world;
}

} // namespace

void InitAccessoryRecord(mdl::AccessoryRecord* object) {
    mdl::AccessoryRecord& accessory = *object;
    accessory.mesh = nullptr;
    accessory.materials = nullptr;
    accessory.texturePaths = nullptr;
    accessory.textureTypes = nullptr;
    accessory.visible = 1;
    accessory.position[0] = accessory.position[1] = accessory.position[2] = 0.0f;
    accessory.rotation[0] = accessory.rotation[1] = accessory.rotation[2] = 0.0f;
    accessory.scale = 1.0f;
    accessory.parentModel = -1;
    accessory.parentBone = 0;
    accessory.shadowEnabled = 0;
    accessory.order = 0;
    accessory.additiveBlend = 0;
    accessory.materialCount = 0;
    accessory.opacity = 1.0f;
    accessory.currentMaterial = -1;
    accessory.rowSelected = 0;
}

bool InitAxisMesh(MMDApp* app) {
    constexpr int kAxisResource = 115;
    const HRSRC resource = FindResourceA(nullptr, MAKEINTRESOURCEA(kAxisResource), "XFILE");
    const DWORD size = SizeofResource(nullptr, resource);
    const void* data = LockResource(LoadResource(nullptr, resource));
    Microsoft::WRL::ComPtr<ID3DXBuffer> materialBuffer;
    Microsoft::WRL::ComPtr<ID3DXMesh> mesh;
    DWORD count = 0;
    if (!data ||
        D3DXLoadMeshFromXInMemory(data, size, kManagedMeshOptions, app->Renderer()->device, nullptr,
                                  &materialBuffer, nullptr, &count, &mesh) != D3D_OK ||
        !mesh || (count && !materialBuffer)) {
        MessageBoxA(nullptr, "failed load axis.x from memory!", "", MB_OK);
        return false;
    }

    auto materials = std::make_unique<D3DMATERIAL9[]>(count);
    if (count) {
        const auto* source = static_cast<const D3DXMATERIAL*>(materialBuffer->GetBufferPointer());
        for (DWORD i = 0; i < count; ++i)
            materials[i] = source[i].MatD3D;
    }
    auto* axis = app->AxisMeshObject();
    DisposeAccessory(axis);
    axis->mesh = mesh.Detach();
    axis->materials = materials.release();
    axis->materialCount = count;
    return true;
}

void DrawPhysicsCollisionDebug(PhysicsScene* scene) {
    auto* world = scene->world;
    for (bool dynamic : {true, false}) {
        if (dynamic)
            SetDebugColor(scene, 255, 0, 0);
        else
            SetDebugColor(scene, 155, 255, 0);
        const int count = world->getNumCollisionObjects();
        for (int i = 0; i < count; ++i) {
            btCollisionObject* object = world->getCollisionObjectArray()[i];
            btRigidBody* body = btRigidBody::upcast(object);
            if (body == nullptr || ((body->getInvMass() != 0.0f) != dynamic))
                continue;
            btCollisionShape* shape = body->getCollisionShape();
            D3DXMATRIX transform;
            BulletTransformToMatrix(body->getWorldTransform(), &transform);
            if (shape->getShapeType() == SPHERE_SHAPE_PROXYTYPE) {
                auto* sphere = static_cast<btSphereShape*>(shape);
                DrawSphere(scene, sphere->getRadius(), transform);
            } else if (shape->getShapeType() == BOX_SHAPE_PROXYTYPE) {
                const btVector3 extents =
                    static_cast<btBoxShape*>(shape)->getHalfExtentsWithMargin();
                DrawBox(scene, extents.x(), extents.y(), extents.z(), transform);
            } else if (shape->getShapeType() == CAPSULE_SHAPE_PROXYTYPE) {
                auto* capsule = static_cast<btCapsuleShape*>(shape);
                DrawCapsule(scene, capsule->getRadius(), capsule->getHalfHeight(), transform);
            }
        }
    }
}

// Physics-editor scratch-array capacity (must track the dialog's own
// kMaxEditRecords: x86 original 10,000 slots, x64 recompile 100,000).
void DrawAccessoryDebug(MMDApp* app) {
    auto* scene = app->Physics();
    auto& records = app->PhysicsEditor();
    auto& bodies = records.bodies;
    auto& joints = records.joints;
    const auto count = static_cast<int>(std::min(bodies.size(), joints.size()));
    const bool dialogSelection = app->state.physicsEditorJointPage != 0;
    for (int index = 0; index < count; ++index) {
        mdl::RigidRecord* record = &bodies[index];
        const int comboSlot = static_cast<int>(record->bodyId);
        if (comboSlot >= 0) {
            auto world = DebugTransform(record->rotation, record->position, false);
            AttachToBone(app, &world, record->boneIndex);

            bool selected = false;
            if (dialogSelection) {
                const int linkIndex = app->state.selectedJointIndex;
                if (linkIndex >= 0 && linkIndex < count) {
                    const mdl::JointRecord* link = &joints[linkIndex];
                    selected = index == link->rigidA || index == link->rigidB;
                }
            } else {
                selected = index == app->state.selectedRigidIndex;
            }
            if (selected)
                SetDebugColor(scene, 255, dialogSelection ? 75 : 0, dialogSelection ? 75 : 0);

            const std::uint8_t type = record->shape;
            if (type == 0)
                DrawSphere(scene, record->size[0], world);
            else if (type == 1)
                DrawBox(scene, record->size[0], record->size[1], record->size[2], world);
            else
                DrawCapsule(scene, record->size[0], record->size[1] * 0.5f, world);
            if (selected)
                SetDebugColor(scene, 155, 255, 0);
        }

        mdl::JointRecord* link = &joints[index];
        if (link->constraint < 0)
            continue;
        auto world = DebugTransform(link->rotation, link->position, true);
        auto* device = scene->owner->device;
        D3DXMATRIX oldWorld;
        device->GetTransform(D3DTS_WORLD, &oldWorld);
        D3DXMatrixMultiply(&world, &world, &oldWorld);
        device->SetTransform(D3DTS_WORLD, &world);
        if (dialogSelection && index == app->state.selectedJointIndex) {
            device->SetRenderState(D3DRS_ZENABLE, TRUE);
            device->SetRenderState(D3DRS_LIGHTING, TRUE);
            device->Clear(0, nullptr, D3DCLEAR_ZBUFFER, 0x00FFFFFF, 1.0f, 0);
            DrawAxisMesh(app->state.axisMeshObject, app);
            device->SetRenderState(D3DRS_ZENABLE, FALSE);
            device->SetRenderState(D3DRS_LIGHTING, FALSE);
        } else {
            DrawSelectionBox(scene);
        }
        device->SetTransform(D3DTS_WORLD, &oldWorld);
    }
}

void DrawBoneOperationAxis(MMDApp* app, const mdl::ModelRecord* model,
                           const float frameMatrix[16]) {
    if (!model || !model->boneTable)
        return;
    const int selected = model->selectedBone;
    if (selected < 0 || static_cast<unsigned>(selected) >= model->boneCount)
        return;
    const auto* bone = &model->boneTable[selected];
    if (mdl::HasFixedRotationAxis(*bone))
        return;

    const auto tool = app->ViewportToolOperation();
    const auto mode = app->InteractionDragMode();
    using Tool = ViewportToolAction;
    using Drag = ViewportDragMode;
    if (!((tool >= Tool::AxisRotateX && tool <= Tool::AxisMoveZ) ||
          (mode >= Drag::AxisRotateX && mode <= Drag::BoneMoveHorizontal) ||
          (mode >= Drag::AxisMoveX && mode <= Drag::AxisMoveZ)))
        return;

    const auto pose = d3dx::LoadMatrix(bone->matInit);
    D3DXMATRIX world, translation;
    D3DXMatrixTranslation(&translation, bone->position[0], bone->position[1], bone->position[2]);
    if (app->state.coordinateSystem == ViewportCoordinates::World) {
        D3DXMatrixMultiply(&world, &translation, &pose);
        D3DXMatrixTranslation(&world, world._41, world._42, world._43);
    } else {
        D3DXMATRIX basis;
        BoneLocalAxes(model, &basis.m[0][0]);
        D3DXMatrixMultiply(&world, &basis, &translation);
        D3DXMatrixMultiply(&world, &world, &pose);
    }
    const auto frame = d3dx::LoadMatrix(frameMatrix);
    D3DXMatrixMultiply(&world, &world, &frame);

    const auto component = [&](int column) {
        return pose.m[0][column] * bone->position[0] + pose.m[1][column] * bone->position[1] +
               pose.m[2][column] * bone->position[2] + pose.m[3][column];
    };
    const float x = component(0), y = component(1), z = component(2), w = component(3);
    const auto transform = [&](int column) {
        return x * frame.m[0][column] + y * frame.m[1][column] + z * frame.m[2][column] +
               w * frame.m[3][column];
    };
    const float dx = transform(0) - app->ViewOffsetX();
    const float dy = transform(1) - app->ViewOffsetY();
    const float dz = transform(2) - app->CameraDistance();
    const float scale = std::sqrt(dx * dx + dy * dy + dz * dz) * (app->CameraFov() * 0.001f);
    D3DXMATRIX scaleMatrix;
    D3DXMatrixScaling(&scaleMatrix, scale, scale, scale);
    D3DXMatrixMultiply(&world, &scaleMatrix, &world);
    auto* device = app->Physics()->owner->device;
    device->SetTransform(D3DTS_WORLD, &world);
    device->Clear(0, nullptr, D3DCLEAR_ZBUFFER, 0x00FFFFFF, 1.0f, 0);
    DrawAxisMesh(app->state.axisMeshObject, app);
}

} // namespace mikudancestudio
