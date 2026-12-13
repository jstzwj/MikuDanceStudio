#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "../model/bone_rotation.hpp"
#include "physics_step.hpp"

namespace mikudancestudio {
namespace {

using d3dx::LoadMatrix;
using d3dx::StoreMatrix;
using bone_rotation::LoadRotation;
using bone_rotation::RotationProduct;
using bone_rotation::StoreRotation;

bool IsDynamic(const mdl::RigidRecord& rigid) {
    return static_cast<std::int8_t>(rigid.mode) > 0;
}

// Bullet's column-major export is the row-vector matrix used by D3DX.
D3DXMATRIX BodyMatrix(const btRigidBody& body) {
    D3DXMATRIX matrix;
    body.getWorldTransform().getOpenGLMatrix(&matrix._11);
    return matrix;
}

btTransform BoneFollowTransform(const mdl::ModelRecord& model, const mdl::RigidRecord& rigid,
                                int boneIndex) {
    D3DXMATRIX matrix, step;
    D3DXMatrixRotationZ(&matrix, rigid.rotation[2]);
    D3DXMatrixRotationX(&step, rigid.rotation[0]);
    D3DXMatrixMultiply(&matrix, &matrix, &step);
    D3DXMatrixRotationY(&step, rigid.rotation[1]);
    D3DXMatrixMultiply(&matrix, &matrix, &step);
    D3DXMatrixTranslation(&step, rigid.position[0], rigid.position[1], rigid.position[2]);
    D3DXMatrixMultiply(&matrix, &matrix, &step);

    if (static_cast<std::uint32_t>(boneIndex) < model.boneCount) {
        const auto& bone = model.boneTable[boneIndex];
        D3DXMatrixTranslation(&step, bone.position[0], bone.position[1], bone.position[2]);
        D3DXMatrixMultiply(&matrix, &matrix, &step);
        const auto world = LoadMatrix(bone.matInit);
        D3DXMatrixMultiply(&matrix, &matrix, &world);
    }

    btTransform transform;
    transform.setFromOpenGLMatrix(&matrix._11);
    return transform;
}

void StopBodyAt(btRigidBody& body, const btTransform& transform) {
    const btVector3 zero(0, 0, 0);
    body.setWorldTransform(transform);
    body.setLinearVelocity(zero);
    body.setAngularVelocity(zero);
}

void CorrectJointStretch(const mdl::ModelRecord& model, const mdl::JointRecord& joint) {
    if (static_cast<std::uint32_t>(joint.rigidA) >= model.rigidCount ||
        static_cast<std::uint32_t>(joint.rigidB) >= model.rigidCount)
        return;
    const auto* bodyA = model.rigidTable[joint.rigidA].body;
    auto* bodyB = model.rigidTable[joint.rigidB].body;
    if (!bodyA || !bodyB)
        return;

    auto world = BodyMatrix(*bodyA);
    const auto& end = bodyB->getWorldTransform().getOrigin();
    const float dx = world._41 - end.x();
    const float dy = world._42 - end.y();
    const float dz = world._43 - end.z();
    const float distance = std::sqrt(dy * dy + dx * dx + dz * dz);
    if (distance - joint.radiusBound < 2.0f)
        return;

    const float scale = joint.radiusBound / distance;
    D3DXMATRIX translation;
    D3DXMatrixTranslation(&translation, -dx * scale, -dy * scale, -dz * scale);
    D3DXMatrixMultiply(&world, &world, &translation);
    auto transform = bodyB->getWorldTransform();
    transform.setOrigin(btVector3(world._41, world._42, world._43));
    // A joint correction keeps the interpolation velocities from the last step.
    StopBodyAt(*bodyB, transform);
}

D3DXQUATERNION Conjugate(const D3DXQUATERNION& rotation) {
    return {-rotation.x, -rotation.y, -rotation.z, rotation.w};
}

D3DXQUATERNION RemoveRotationGrants(const mdl::BoneRecord& bone, const mdl::BoneRecord& source,
                                    const D3DXMATRIX& local) {
    D3DXQUATERNION rotation;
    D3DXQuaternionRotationMatrix(&rotation, &local);
    if (bone.type == mdl::BoneType::RotateGrant) {
        const auto grant = Conjugate(LoadRotation(source.physicsQuat));
        rotation = RotationProduct(grant, rotation);
    }
    if (bone.flags & mdl::kBoneFlagRotInherit) {
        const auto matrix = LoadMatrix(source.matLocal);
        D3DXQUATERNION inherited;
        D3DXQuaternionRotationMatrix(&inherited, &matrix);
        const auto grant = Conjugate(bone_rotation::ScaledRotation(
            inherited, bone.inheritRatio, bone_rotation::GrantUnit::Fraction));
        rotation =
            bone.parent >= 0 ? RotationProduct(grant, rotation) : RotationProduct(rotation, grant);
    }
    return rotation;
}

void ReadLocalPose(mdl::BoneRecord& bone, const mdl::ModelRecord& model, bool rotationOnly) {
    const auto* bones = model.boneTable;
    const bool hasParent = static_cast<std::uint32_t>(bone.parent) < model.boneCount;
    const auto world = LoadMatrix(bone.matInit);
    auto local = world;
    if (hasParent) {
        const auto parentWorld = LoadMatrix(bones[bone.parent].matInit);
        D3DXMATRIX inverse;
        if (!D3DXMatrixInverse(&inverse, nullptr, &parentWorld))
            return;
        D3DXMatrixMultiply(&local, &world, &inverse);
    }
    StoreMatrix(bone.matLocal, local);

    const auto& pivot = bone.position;
    D3DXMATRIX toPivot, fromPivot, work, pose;
    D3DXMatrixTranslation(&toPivot, pivot[0], pivot[1], pivot[2]);
    D3DXMatrixTranslation(&fromPivot, -pivot[0], -pivot[1], -pivot[2]);
    D3DXMatrixMultiply(&work, &toPivot, &local);
    D3DXMatrixMultiply(&pose, &work, &fromPivot);
    std::memcpy(bone.ikBackup, pose.m[3], sizeof(bone.trans));

    const auto& source = static_cast<std::uint32_t>(bone.tailIdx) < model.boneCount
                             ? bones[bone.tailIdx]
                             : bone;
    StoreRotation(bone.ikBackup + 3, RemoveRotationGrants(bone, source, local));
    if (bone.flags & mdl::kBoneFlagTransInherit) {
        for (int axis = 0; axis < 3; ++axis)
            bone.physicsOffset[axis] -= source.physicsOffset[axis] * bone.inheritRatio;
    }

    if (!rotationOnly)
        return;

    std::memset(bone.trans, 0, sizeof(bone.trans));
    std::memset(bone.ikBackup, 0, sizeof(bone.trans));
    work._41 = work._42 = work._43 = 0.0f;
    D3DXMatrixMultiply(&local, &fromPivot, &work);
    D3DXMatrixMultiply(&local, &local, &toPivot);
    StoreMatrix(bone.matLocal, local);
    if (hasParent) {
        const auto parentWorld = LoadMatrix(bones[bone.parent].matInit);
        D3DXMATRIX corrected;
        D3DXMatrixMultiply(&corrected, &local, &parentWorld);
        StoreMatrix(bone.matInit, corrected);
    }
}

} // namespace

void ModelKinematicSync(mdl::ModelRecord* model) {
    for (std::uint32_t i = 0; i < model->rigidCount; ++i) {
        const auto& rigid = model->rigidTable[i];
        if (rigid.mode != 0 || !rigid.body)
            continue;
        if (auto* motion = rigid.body->getMotionState())
            motion->setWorldTransform(BoneFollowTransform(*model, rigid, rigid.boneIndex));
    }
}

void ModelDynamicReseat(mdl::ModelRecord* model) {
    const int count = model->rigidCount;
    if (count <= 0)
        return;
    const auto* rigids = model->rigidTable;
#ifdef MIKUDANCESTUDIO_DIAG
    static int reseatCalls = 0;
    const bool traceReseat = getenv("MIKUDANCESTUDIO_TRACE_RESEAT") != nullptr;
    if (traceReseat && reseatCalls < 12) {
        int active = 0;
        for (int i = 0; i < count; ++i)
            if (IsDynamic(rigids[i]))
                ++active;
        std::fprintf(stderr, "RESEAT call=%d count=%d active(rec80>0)=%d\n", reseatCalls, count,
                     active);
    }
    ++reseatCalls;
#endif
    for (int i = 0; i < count; ++i) {
        const auto& rigid = rigids[i];
        auto* body = rigid.body;
        if (!IsDynamic(rigid) || !body)
            continue;
#ifdef MIKUDANCESTUDIO_DIAG
        if (traceReseat && reseatCalls <= 3) {
            const int id = body->m_debugBodyId;
            if (id == 3) {
                unsigned bits;
                const float ox = body->getWorldTransform().getOrigin().getX();
                std::memcpy(&bits, &ox, 4);
                std::fprintf(stderr, "RESEAT body3 iter=%d rec80=%d pre_origin=%08X\n", reseatCalls,
                             static_cast<int>(rigid.mode), bits);
            }
        }
#endif
        const int link = rigid.boneIndex < 0 ? model->centerBone : rigid.boneIndex;
        StopBodyAt(*body, BoneFollowTransform(*model, rigid, link));
        body->setInterpolationLinearVelocity(btVector3(0, 0, 0));
        body->setInterpolationAngularVelocity(btVector3(0, 0, 0));
    }
}

void ModelPhysicsReadback(mdl::ModelRecord* model) {
    for (std::uint32_t i = 0; i < model->jointCount; ++i)
        CorrectJointStretch(*model, model->jointTable[i]);

    // Resolve every world matrix before looking up a parent in rigid-body order.
    auto* bones = model->boneTable;
    for (std::uint32_t i = 0; i < model->rigidCount; ++i) {
        const auto& rigid = model->rigidTable[i];
        if (!IsDynamic(rigid) || !rigid.body ||
            static_cast<std::uint32_t>(rigid.boneIndex) >= model->boneCount)
            continue;
        const auto inverse = LoadMatrix(rigid.invTransform);
        const auto bodyWorld = BodyMatrix(*rigid.body);
        D3DXMATRIX world;
        D3DXMatrixMultiply(&world, &inverse, &bodyWorld);
        StoreMatrix(bones[rigid.boneIndex].matInit, world);
    }

    for (std::uint32_t i = 0; i < model->rigidCount; ++i) {
        const auto& rigid = model->rigidTable[i];
        if (!IsDynamic(rigid) || !rigid.body ||
            static_cast<std::uint32_t>(rigid.boneIndex) >= model->boneCount)
            continue;
        auto& bone = bones[rigid.boneIndex];
        ReadLocalPose(bone, *model, rigid.mode == 2);
        std::memcpy(bone.matExtra, bone.matInit, sizeof(bone.matExtra));
    }
}

void SetPhysicsMode(mdl::ModelRecord* model, int afterPhysics, mdl::ModelRecord* const* modelSlots,
                    int physicsMode) {
    for (std::uint32_t i = 0; i < model->boneCount; ++i) {
        auto& bone = model->boneTable[i];
        const bool simulated =
            bone.hasRigidBody && (physicsMode == 1 || (physicsMode >= 2 && !bone.physicsDisabled));
        std::memcpy(bone.physicsOffset, simulated ? bone.ikBackup : bone.trans,
                    sizeof(bone.physicsOffset));
        std::memcpy(bone.physicsQuat, simulated ? bone.ikBackup + 3 : bone.rotQuat,
                    sizeof(bone.physicsQuat));
    }

    if (model->physicsMode == 2) {
        for (int i = 0; i < model->boneMorphCount; ++i) {
            const auto& morph = model->boneMorphTable[i];
            auto& bone = model->boneTable[morph.boneIndex];
            for (int axis = 0; axis < 3; ++axis)
                bone.physicsOffset[axis] += morph.translation[axis];
            const auto rotation =
                RotationProduct(LoadRotation(bone.physicsQuat), LoadRotation(morph.rotation));
            StoreRotation(bone.physicsQuat, rotation);
        }
    }

    for (int layer = 0; layer <= model->maxBoneLayer; ++layer)
        BoneFrameTransform(model, afterPhysics, layer, modelSlots, physicsMode);
}

void EvaluateModelPoses(MMDApp& app, bool afterPhysics, int mode, int skipSlot) {
    auto** models = app.ModelSlots();
    for (int order = 0; order < kModelSlotCount; ++order) {
        for (int slot = 0; slot < kModelSlotCount; ++slot) {
            auto* model = models[slot];
            if (!model || model->comboSelIndex2 != order)
                continue;
            if (slot != skipSlot) {
                ModelApplyMorphs(model);
                SetPhysicsMode(model, afterPhysics, models, mode);
            }
            break;
        }
    }
}

void SyncKinematicBodies(MMDApp& app, int skipSlot) {
    auto** models = app.ModelSlots();
    for (int slot = 0; slot < kModelSlotCount; ++slot) {
        if (slot != skipSlot && models[slot])
            ModelKinematicSync(models[slot]);
    }
}

} // namespace mikudancestudio
