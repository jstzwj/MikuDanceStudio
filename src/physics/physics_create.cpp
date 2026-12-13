#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#if defined(_M_IX86)
#include "mikudancestudio/mmd_math.hpp"
#endif
#include <Windows.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <cstring>

#include "btBulletDynamicsCommon.h"
#include "BulletDynamics/ConstraintSolver/btGeneric6DofSpringConstraint.h"

#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/physics_scene.hpp"
#include "mikudancestudio/ported_funcs.hpp"

namespace mikudancestudio {
namespace {

void SetRigidBasis(btMatrix3x3& basis, const float rotation[4]) {
#if defined(_M_IX86)
    mmd_math::rotationBasis(reinterpret_cast<float*>(&basis), rotation);
#else
    basis.setRotation(btQuaternion(rotation[0], rotation[1], rotation[2], rotation[3]));
#endif
}

#ifdef MIKUDANCESTUDIO_DIAG
void DumpRigidCreateState(int shape, int mode, const float* inputMatrix, const float* quaternion,
                          const btRigidBody* body) {
    char directory[MAX_PATH]{};
    const DWORD length =
        GetEnvironmentVariableA("MIKUDANCESTUDIO_STATE_DUMP_DIR", directory, MAX_PATH);
    if (length == 0 || length >= MAX_PATH || body == nullptr)
        return;
    CreateDirectoryA(directory, nullptr);
    char path[MAX_PATH]{};
    std::snprintf(path, sizeof(path), "%s\\rigid_create.jsonl", directory);
    std::FILE* stream = nullptr;
    if (fopen_s(&stream, path, "ab") != 0 || stream == nullptr)
        return;
    const auto writeWords = [stream](const void* source, int count) {
        const auto* bytes = static_cast<const unsigned char*>(source);
        for (int i = 0; i < count; ++i) {
            if (i != 0)
                std::fputc(',', stream);
            std::uint32_t value = 0;
            std::memcpy(&value, bytes + 4 * i, 4);
            std::fprintf(stream, "\"%08X\"", value);
        }
    };
    std::fprintf(stream,
                 "{\"shape\":%d,\"mode\":%d,"
                 "\"input_matrix_bits\":[",
                 shape, mode);
    writeWords(inputMatrix, 16);
    std::fputs("],\"quaternion_bits\":[", stream);
    writeWords(quaternion, 4);
    std::fputs("],\"world_bits\":[", stream);
    writeWords(&body->getWorldTransform(), 16);

    std::fputs("],\"solver_bits\":[", stream);
    writeWords(reinterpret_cast<const unsigned char*>(body) + 0x110, (0x208 - 0x110) / 4);
    std::fputs("]}\n", stream);
    std::fclose(stream);
}

void DumpConstraintCreateState(int index, btGeneric6DofSpringConstraint* constraint) {
    char directory[MAX_PATH]{};
    const DWORD length =
        GetEnvironmentVariableA("MIKUDANCESTUDIO_STATE_DUMP_DIR", directory, MAX_PATH);
    if (length == 0 || length >= MAX_PATH || constraint == nullptr)
        return;
    CreateDirectoryA(directory, nullptr);
    char path[MAX_PATH]{};
    std::snprintf(path, sizeof(path), "%s\\constraint_create.jsonl", directory);
    std::FILE* stream = nullptr;
    if (fopen_s(&stream, path, "ab") != 0 || stream == nullptr)
        return;
    const auto writeWords = [stream](const void* source, int count) {
        const auto* bytes = static_cast<const unsigned char*>(source);
        for (int i = 0; i < count; ++i) {
            if (i != 0)
                std::fputc(',', stream);
            std::uint32_t value = 0;
            std::memcpy(&value, bytes + 4 * i, 4);
            std::fprintf(stream, "\"%08X\"", value);
        }
    };
    const auto* base = reinterpret_cast<const unsigned char*>(constraint);
    const auto* linear = constraint->getTranslationalLimitMotor();
    std::fprintf(
        stream,
        "{\"index\":%d,\"object_size\":%u,"
        "\"user_constraint_id\":%d,"
        "\"frame_a_offset\":%u,\"frame_b_offset\":%u,"
        "\"linear_motor_offset\":%u,"
        "\"angular_motor_offset\":%u,\"frame_a_bits\":[",
        index, static_cast<unsigned>(sizeof(*constraint)), constraint->getUserConstraintId(),
        static_cast<unsigned>(
            reinterpret_cast<const unsigned char*>(&constraint->getFrameOffsetA()) - base),
        static_cast<unsigned>(
            reinterpret_cast<const unsigned char*>(&constraint->getFrameOffsetB()) - base),
        static_cast<unsigned>(reinterpret_cast<const unsigned char*>(linear) - base),
        static_cast<unsigned>(
            reinterpret_cast<const unsigned char*>(constraint->getRotationalLimitMotor(0)) - base));
    writeWords(&constraint->getFrameOffsetA(), 16);
    std::fputs("],\"frame_b_bits\":[", stream);
    writeWords(&constraint->getFrameOffsetB(), 16);
    std::fputs("],\"limit_bits\":[", stream);
    writeWords(&linear->m_lowerLimit, 3);
    std::fputc(',', stream);
    writeWords(&linear->m_upperLimit, 3);
    for (int axis = 0; axis < 3; ++axis) {
        const auto* motor = constraint->getRotationalLimitMotor(axis);
        std::fputc(',', stream);
        writeWords(&motor->m_loLimit, 1);
        std::fputc(',', stream);
        writeWords(&motor->m_hiLimit, 1);
    }
    std::fputs("],\"spring_tail_bits\":[", stream);
    writeWords(base + sizeof(*constraint) - 80, 20);
    std::fputs("]}\n", stream);
    std::fclose(stream);
}
#else
inline void DumpRigidCreateState(int, int, const float*, const float*, const btRigidBody*) {
}
inline void DumpConstraintCreateState(int, btGeneric6DofSpringConstraint*) {
}
#endif

void TransformJointPoint(float out[3], const float point[3], const float matrix[16]) {
#if defined(_M_IX86)
    mmd_math::transformPoint(out, point, matrix);
#else
    for (int column = 0; column < 3; ++column) {
        out[column] = point[0] * matrix[column] + point[1] * matrix[4 + column] +
                      point[2] * matrix[8 + column] + matrix[12 + column];
    }
#endif
}

float JointRadiusBound(const float limits[6], float distA, float distB) {
    float maxAbs[3];
    for (int axis = 0; axis < 3; ++axis) {
        float upper = std::fabs(limits[axis]);
        const float lower = std::fabs(limits[3 + axis]);
        if (lower > upper)
            upper = lower;
        maxAbs[axis] = upper;
    }
    return distA + distB +
           std::sqrt(maxAbs[0] * maxAbs[0] + maxAbs[1] * maxAbs[1] + maxAbs[2] * maxAbs[2]);
}

struct JointFrame {
    float pivot[3];
    float rotation[4];

    float Distance() const {
        return std::sqrt(pivot[0] * pivot[0] + pivot[1] * pivot[1] + pivot[2] * pivot[2]);
    }

    btTransform Transform() const {
        btTransform frame;
        frame.setOrigin(btVector3(pivot[0], pivot[1], pivot[2]));
        SetRigidBasis(frame.getBasis(), rotation);
        return frame;
    }
};

JointFrame LocalJointFrame(const mdl::JointRecord& joint, const mdl::RigidRecord& rigid) {
    JointFrame frame;
    TransformJointPoint(frame.pivot, joint.position, rigid.invTransform);
    d3dx::D3DXMATRIXF rot, step;
    d3dx::Api::rotZ(&rot, joint.rotation[2]);
    d3dx::Api::rotX(&step, joint.rotation[0]);
    d3dx::Api::multiply(&rot, &rot, &step);
    d3dx::Api::rotY(&step, joint.rotation[1]);
    d3dx::Api::multiply(&rot, &rot, &step);
    d3dx::Api::rotY(&step, -rigid.rotation[1]);
    d3dx::Api::multiply(&rot, &rot, &step);
    d3dx::Api::rotX(&step, -rigid.rotation[0]);
    d3dx::Api::multiply(&rot, &rot, &step);
    d3dx::Api::rotZ(&step, -rigid.rotation[2]);
    d3dx::Api::multiply(&rot, &rot, &step);
    d3dx::Api::quatFromMatrix(frame.rotation, &rot);
    return frame;
}

#ifdef MIKUDANCESTUDIO_DIAG
static unsigned JointBits(float value) {
    unsigned bits;
    std::memcpy(&bits, &value, 4);
    return bits;
}

static std::string WordsHex(const float* values, int count) {
    std::string out;
    char cell[16];
    for (int i = 0; i < count; ++i) {
        std::snprintf(cell, sizeof cell, "%08X ", JointBits(values[i]));
        out += cell;
    }
    return out;
}
#endif

} // namespace

void CreateRigidBody(PhysicsScene* scene, RigidBodyCreationResult& out, int shape, float sx,
                     float sy, float sz, const float* mat16, int mode, float mass, float dampLin,
                     float dampAng, float restitution, float friction, char grp,
                     std::uint16_t mask) {
    btDiscreteDynamicsWorld* world = scene->world;
    std::unique_ptr<btCollisionShape> shapeData;
    switch (shape) {
    case 0:
        shapeData = std::make_unique<btSphereShape>(sx);
        break;
    case 1:
        shapeData = std::make_unique<btBoxShape>(btVector3(sx, sy, sz));
        break;
    case 2:
        shapeData = std::make_unique<btCapsuleShape>(sx, sy);
        break;
    default:
        out.id = -1;
        out.body = nullptr;
        return;
    }

    // Creation rounds the rotation through a quaternion. Following a bone uses the matrix directly.
    btTransform start;
    start.setOrigin(btVector3(mat16[12], mat16[13], mat16[14]));
    const auto matrix = d3dx::LoadMatrix(mat16);
    D3DXQUATERNION rotation;
    D3DXQuaternionRotationMatrix(&rotation, &matrix);
    SetRigidBasis(start.getBasis(), &rotation.x);

    const float bodyMass = mode ? mass : 0.0f;
    btVector3 inertia(0, 0, 0);
    shapeData->calculateLocalInertia(bodyMass, inertia);
    auto motion = std::make_unique<btDefaultMotionState>(start);
    btRigidBody::btRigidBodyConstructionInfo info(bodyMass, motion.get(), shapeData.get(), inertia);
    auto body = std::make_unique<btRigidBody>(info);
    world->addRigidBody(body.get(), 1 << grp, mask);
    body->setDamping(dampLin, dampAng);
    body->setRestitution(restitution);
    body->setFriction(friction);
    if (mode == 0)
        body->setCollisionFlags(body->getCollisionFlags() | btCollisionObject::CF_KINEMATIC_OBJECT);
    body->setActivationState(DISABLE_DEACTIVATION);
    DumpRigidCreateState(shape, mode, mat16, &rotation.x, body.get());

    // The scene destroys the motion state and collision shape together with the body.
    motion.release();
    shapeData.release();
    out.id = body->m_debugBodyId;
    out.body = body.release();
}

void CreatePhysJoint(PhysicsScene* scene, const mdl::ModelRecord& model, mdl::JointRecord& joint) {
    joint.constraint = -1;
    if (static_cast<std::uint32_t>(joint.rigidA) >= model.rigidCount ||
        static_cast<std::uint32_t>(joint.rigidB) >= model.rigidCount)
        return;
    const auto& rigidA = model.rigidTable[joint.rigidA];
    const auto& rigidB = model.rigidTable[joint.rigidB];
    if (!rigidA.body || !rigidB.body)
        return;

    const auto a = LocalJointFrame(joint, rigidA);
    const auto b = LocalJointFrame(joint, rigidB);
    joint.radiusBound = JointRadiusBound(joint.limits, a.Distance(), b.Distance());
    const auto frameA = a.Transform();
    const auto frameB = b.Transform();
#ifdef MIKUDANCESTUDIO_DIAG
    static FILE* jointArgLog = []() -> FILE* {
        const char* path = std::getenv("MIKUDANCESTUDIO_DUMP_JOINTARGS");
        return path ? std::fopen(path, "w") : nullptr;
    }();
    if (jointArgLog) {
        std::fprintf(jointArgLog,
                     "jnt a=%08X %08X %08X qa=%08X %08X %08X %08X "
                     "b=%08X %08X %08X qb=%08X %08X %08X %08X "
                     "spr=%08X %08X %08X %08X %08X %08X\n",
                     JointBits(a.pivot[0]), JointBits(a.pivot[1]), JointBits(a.pivot[2]),
                     JointBits(a.rotation[0]), JointBits(a.rotation[1]), JointBits(a.rotation[2]),
                     JointBits(a.rotation[3]), JointBits(b.pivot[0]), JointBits(b.pivot[1]),
                     JointBits(b.pivot[2]), JointBits(b.rotation[0]), JointBits(b.rotation[1]),
                     JointBits(b.rotation[2]), JointBits(b.rotation[3]),
                     JointBits(joint.springs[0]), JointBits(joint.springs[1]),
                     JointBits(joint.springs[2]), JointBits(joint.springs[3]),
                     JointBits(joint.springs[4]), JointBits(joint.springs[5]));
        std::fprintf(jointArgLog, "frm A=%s B=%s\n",
                     WordsHex(reinterpret_cast<const float*>(&frameA), 16).c_str(),
                     WordsHex(reinterpret_cast<const float*>(&frameB), 16).c_str());
        std::fflush(jointArgLog);
    }
#endif

    auto* constraint =
        new btGeneric6DofSpringConstraint(*rigidA.body, *rigidB.body, frameA, frameB, true);
    const auto& limits = joint.limits;
    constraint->setLinearLowerLimit(btVector3(limits[3], limits[4], limits[5]));
    constraint->setLinearUpperLimit(btVector3(limits[0], limits[1], limits[2]));
    // VC9 normalizes signed zero when wrapping angular limits.
    const auto angularLimits = [](const float* values) {
        const auto canonical = [](float value) { return value == 0.0f ? 0.0f : value; };
        return btVector3(canonical(values[0]), canonical(values[1]), canonical(values[2]));
    };
    constraint->setAngularLowerLimit(angularLimits(limits + 9));
    constraint->setAngularUpperLimit(angularLimits(limits + 6));
    scene->world->addConstraint(constraint, false);

    bool hasSpring = false;
    for (int axis = 0; axis < 6; ++axis) {
        if (joint.springs[axis] > 0.0f) {
            constraint->enableSpring(axis, true);
            constraint->setStiffness(axis, joint.springs[axis]);
            hasSpring = true;
        }
    }
    if (hasSpring)
        constraint->setEquilibriumPoint();

    joint.constraint = scene->constraintId++;
    constraint->setUserConstraintId(joint.constraint);
    DumpConstraintCreateState(joint.constraint, constraint);
}

} // namespace mikudancestudio
