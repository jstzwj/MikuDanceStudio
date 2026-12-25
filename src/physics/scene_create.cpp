#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <d3d9.h>

#include <cstring>
#include <wrl/client.h>

#include "btBulletDynamicsCommon.h"
#include "BulletCollision/BroadphaseCollision/btAxisSweep3.h" // bt32BitAxisSweep3

#include "mikudancestudio/d3d_wrapper.hpp"
#include "mikudancestudio/physics_scene.hpp"
#include "mikudancestudio/physics_world.hpp"

#include "scene_gizmo_data.hpp"
#include "../model/vertex_layout.hpp"

namespace mikudancestudio {
namespace {

template <class Buffer>
bool UploadGizmoBuffer(Buffer& buffer, const void* data, UINT size, UINT lockSize) {
    void* destination = nullptr;
    if (FAILED(buffer.Lock(0, lockSize, &destination, 0)))
        return false;
    std::memcpy(destination, data, size);
    return SUCCEEDED(buffer.Unlock());
}

template <size_t V, size_t I>
bool CreateGizmo(IDirect3DDevice9& device, IDirect3DVertexBuffer9*& vb, IDirect3DIndexBuffer9*& ib,
                 const mdl::EdgeVertex (&vertices)[V], const std::uint16_t (&indices)[I]) {
    Microsoft::WRL::ComPtr<IDirect3DVertexBuffer9> vertexBuffer;
    Microsoft::WRL::ComPtr<IDirect3DIndexBuffer9> indexBuffer;
    if (FAILED(device.CreateVertexBuffer(sizeof(vertices), D3DUSAGE_WRITEONLY, mdl::kEdgeFormat.fvf,
                                         D3DPOOL_MANAGED, &vertexBuffer, nullptr)) ||
        !UploadGizmoBuffer(*vertexBuffer.Get(), vertices, sizeof(vertices), sizeof(vertices)))
        return false;
    if (FAILED(device.CreateIndexBuffer(sizeof(indices), 0, D3DFMT_INDEX16, D3DPOOL_MANAGED,
                                        &indexBuffer, nullptr)) ||
        !UploadGizmoBuffer(*indexBuffer.Get(), indices, sizeof(indices), 0))
        return false;

    vb = vertexBuffer.Detach();
    ib = indexBuffer.Detach();
    return true;
}

} // namespace

bool SceneConstruct(PhysicsScene* scene, D3DRenderer* d3dSub) {
    scene->owner = d3dSub;
    auto& device = *d3dSub->device;
    if (!CreateGizmo(device, scene->gizmoSphereVB, scene->gizmoSphereIB, gizmo::kSphereVertices,
                     gizmo::kSphereIndices) ||
        !CreateGizmo(device, scene->gizmoCubeVB, scene->gizmoCubeIB, gizmo::kBoxVertices,
                     gizmo::kBoxIndices) ||
        !CreateGizmo(device, scene->gizmoSphere33VB, scene->gizmoSphere33IB,
                     gizmo::kHemisphereVertices, gizmo::kHemisphereIndices) ||
        !CreateGizmo(device, scene->gizmoArrowVB, scene->gizmoIdentityIB, gizmo::kCylinderVertices,
                     gizmo::kCylinderIndices) ||
        !CreateGizmo(device, scene->gizmoBoxSelVB, scene->gizmoBoxSelIB, gizmo::kSelectionVertices,
                     gizmo::kSelectionIndices))
        return false;

    // ---- Bullet world stack -------------------------------------------------
    scene->collisionConfig = new btDefaultCollisionConfiguration();        // 0x405D0B (0x58)
    scene->dispatcher = new btCollisionDispatcher(scene->collisionConfig); // 0x405D4F (0x12F0)
    scene->broadphase = new bt32BitAxisSweep3(                             // 0x405DE3
        btVector3(-10000.0f, -10000.0f, -10000.0f), btVector3(10000.0f, 10000.0f, 10000.0f),
        1500000);
    scene->solver = new btSequentialImpulseConstraintSolver(); // 0x405E18
    scene->world = new PhysicsWorld(                           // 0x405E5D (0x110)
        scene->dispatcher, scene->broadphase, scene->solver, scene->collisionConfig);
    btDiscreteDynamicsWorld* world = scene->world;

    world->getSolverInfo().m_solverMode &= ~1; // 0x405E6B
    // m_localTime keeps the constructor's 1/60 (orig ctor 0x4FAC30 stores
    // flt_52EA00 there and nothing zeroes it); the load-pass main step
    // consumes it for exactly one substep (orig maindt probe: first call
    // runs with m_localTime=1/60, dt=0).
    // x64 original 0x7FF7CB4257CF loads dword_7FF7CB552CA8 =
    // 0xC2C40000 = -98.0f exactly (x and z come from the zeroed xmm6).
    // The x86 build's 0x405EAB instead stores C2C3FFFF, one ULP below;
    // this port follows the x64 baseline, which is the behavioral
    // reference for both build flavors here.
    world->setGravity(btVector3(0.0f, -98.0f, 0.0f)); // x64 0x7FF7CB4257CF (x86 0x405EAB)

    // ---- static ground body -------------------------------------------------
    auto* plane = new btStaticPlaneShape( // 0x405EF8 (0x60)
        btVector3(0.0f, 1.0f, 0.0f), 0.0f);
    btDefaultMotionState* motionState = // 0x405F4D (0xE0)
        new btDefaultMotionState(btTransform::getIdentity(), btTransform::getIdentity());
    btVector3 zeroInertia(0.0f, 0.0f, 0.0f);
    btRigidBody::btRigidBodyConstructionInfo ci( // 0x405F6D
        0.0f, motionState, plane, zeroInertia);

    if (scene->groundBody != nullptr) { // 0x405F77
        delete scene->groundBody;
        scene->groundBody = nullptr;
    }
    scene->groundBody = new btRigidBody(ci); // 0x405FB5
    world->addRigidBody(scene->groundBody,   // 0x405FDF
                        static_cast<short>(0x8000), static_cast<short>(-1));
    scene->groundBody->setRestitution(0.88f); // 0x405FEA
    return true;
}

} // namespace mikudancestudio
