#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#if defined(_M_IX86)
#include "mikudancestudio/mmd_math.hpp"
#endif
#include <Windows.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/model.hpp"
#include "bone_rotation.hpp"

namespace mikudancestudio {
namespace {

using bone_rotation::GrantUnit;
using bone_rotation::LoadRotation;
using bone_rotation::RotationProduct;
using bone_rotation::ScaledRotation;
using bone_rotation::StoreRotation;
using d3dx::LoadMatrix;
using d3dx::StoreMatrix;

#ifdef MIKUDANCESTUDIO_DIAG
// ---- IK CCD probe under MIKUDANCESTUDIO_STATE_DUMP_DIR --------------------
// (porting-era A/B tooling; see ../app/frame_state_dump.hpp for the gate.
//  Lives in the hottest IK loop, so the OFF build must carry none of it.)

LONG gIkProbeArmed = 0;
LONG gIkProbeWritten = 0;

void WriteFloatBits(std::FILE* stream, const float* values, int count) {
    std::fputc('[', stream);
    for (int i = 0; i < count; ++i) {
        if (i != 0)
            std::fputc(',', stream);
        std::uint32_t bits = 0;
        std::memcpy(&bits, values + i, sizeof(bits));
        std::fprintf(stream, "\"%08X\"", bits);
    }
    std::fputc(']', stream);
}

void WriteIkProbe(const mdl::ModelRecord* model, int chainIndex, int iteration, int linkIndex,
                  int loopCount, int targetIndex, int rootIndex, int boneIndex, const float d1[3],
                  const float d2[3], const float axis[3], float dot, float half, const float acc[4],
                  const float rotq[4]) {
    if (InterlockedCompareExchange(&gIkProbeArmed, 0, 0) == 0 || chainIndex != 0)
        return;
    const LONG recordIndex = InterlockedIncrement(&gIkProbeWritten);
    if (recordIndex > 512)
        return;
    char directory[MAX_PATH]{};
    const DWORD length =
        GetEnvironmentVariableA("MIKUDANCESTUDIO_STATE_DUMP_DIR", directory, MAX_PATH);
    if (length == 0 || length >= MAX_PATH)
        return;
    char path[MAX_PATH]{};
    std::snprintf(path, sizeof(path), "%s\\ik_trace.jsonl", directory);
    std::FILE* stream = nullptr;
    if (fopen_s(&stream, path, recordIndex == 1 ? "wb" : "ab") != 0 || stream == nullptr)
        return;
    std::fprintf(stream,
                 "{\"bone_count\":%d,\"chain\":%d,\"iteration\":%d,\"loops\":%d,"
                 "\"link_position\": %d, \"target\": %d, \"root\": %d, "
                 "\"bone\":%d,\"d1_bits\":",
                 static_cast<int>(model->boneCount), chainIndex, iteration, loopCount, linkIndex,
                 targetIndex, rootIndex, boneIndex);
    WriteFloatBits(stream, d1, 3);
    std::fputs(",\"d2_bits\":", stream);
    WriteFloatBits(stream, d2, 3);
    std::fputs(",\"axis_bits\":", stream);
    WriteFloatBits(stream, axis, 3);
    std::fputs(",\"dot_bits\":", stream);
    WriteFloatBits(stream, &dot, 1);
    std::fputs(",\"half_bits\":", stream);
    WriteFloatBits(stream, &half, 1);
    std::fputs(",\"acc_bits\":", stream);
    WriteFloatBits(stream, acc, 4);
    std::fputs(",\"rotation_bits\":", stream);
    WriteFloatBits(stream, rotq, 4);
    std::fputs("}\n", stream);
    std::fclose(stream);
}

void WriteIkPrecheck(const mdl::ModelRecord* model, int chainIndex, int iteration, int linkIndex,
                     const float d1[3], const float d2[3], float diff2,
                     const mdl::BoneRecord& target, const mdl::BoneRecord& root,
                     const mdl::BoneRecord& link) {
    if (InterlockedCompareExchange(&gIkProbeArmed, 0, 0) == 0 || chainIndex != 0 ||
        iteration != 1 || linkIndex != 0)
        return;
    char directory[MAX_PATH]{};
    const DWORD length =
        GetEnvironmentVariableA("MIKUDANCESTUDIO_STATE_DUMP_DIR", directory, MAX_PATH);
    if (length == 0 || length >= MAX_PATH)
        return;
    char path[MAX_PATH]{};
    std::snprintf(path, sizeof(path), "%s\\ik_precheck.json", directory);
    std::FILE* stream = nullptr;
    if (fopen_s(&stream, path, "wb") != 0 || stream == nullptr)
        return;
    std::fputs("{\n  \"d1_bits\": ", stream);
    WriteFloatBits(stream, d1, 3);
    std::fputs(",\n  \"d2_bits\": ", stream);
    WriteFloatBits(stream, d2, 3);
    std::uint32_t diffBits = 0;
    std::memcpy(&diffBits, &diff2, sizeof(diffBits));
    std::fprintf(stream, ",\n  \"diff2_bits\": \"%08X\"", diffBits);
    const mdl::BoneRecord* records[] = {&target, &root, &link};
    const char* names[] = {"target_matrix_bits", "root_matrix_bits", "link_matrix_bits"};
    for (int record = 0; record < 3; ++record) {
        std::fprintf(stream, ",\n  \"%s\": [", names[record]);
        for (int i = 0; i < 16; ++i) {
            if (i != 0)
                std::fputc(',', stream);
            std::uint32_t bits = 0;
            std::memcpy(&bits, records[record]->matInit + i, sizeof(bits));
            std::fprintf(stream, "\"%08X\"", bits);
        }
        std::fputc(']', stream);
    }
    std::fputs("\n}\n", stream);
    std::fclose(stream);
}

#endif // MIKUDANCESTUDIO_DIAG

const char kNameKneeLJp[7] = "\x8d\xb6\x82\xd0\x82\xb4";
const char kNameKneeRJp[7] = "\x89\x45\x82\xd0\x82\xb4";

bool IsKnee(const mdl::BoneRecord& bone) {
    return std::strncmp(bone.name, kNameKneeLJp, 6) == 0 ||
           std::strncmp(bone.name, kNameKneeRJp, 6) == 0;
}

D3DXMATRIX RotationMatrix(const D3DXQUATERNION& rotation) {
    D3DXMATRIX result;
    D3DXMatrixRotationQuaternion(&result, &rotation);
    return result;
}

void SetLocalTransform(mdl::BoneRecord& bone, D3DXMATRIX rotation) {
    const auto& pivot = bone.position;
    const auto& offset = bone.physicsOffset;
    D3DXMATRIX translation;
    D3DXMatrixTranslation(&translation, -pivot[0], -pivot[1], -pivot[2]);
    D3DXMatrixMultiply(&rotation, &translation, &rotation);
    D3DXMatrixTranslation(&translation, offset[0], offset[1], offset[2]);
    D3DXMatrixMultiply(&rotation, &rotation, &translation);
    D3DXMatrixTranslation(&translation, pivot[0], pivot[1], pivot[2]);
    D3DXMatrixMultiply(&rotation, &rotation, &translation);
    StoreMatrix(bone.matLocal, rotation);
}

enum class LocalPass {
    BeforeIk,
    Standard,
    AfterIk
};

D3DXQUATERNION GrantSource(const mdl::BoneRecord& source, LocalPass pass) {
    if (pass == LocalPass::AfterIk && source.type == mdl::BoneType::UnderIk)
        return LoadRotation(source.rotQuat2);
    return LoadRotation(source.physicsQuat);
}

void UpdateLocal(mdl::BoneRecord& bone, const mdl::BoneRecord* bones, LocalPass pass) {
    if (pass == LocalPass::Standard && bone.type == mdl::BoneType::UnderIk)
        StoreRotation(bone.rotQuat2, {0, 0, 0, 1});

    auto rotation = LoadRotation(bone.physicsQuat);
    if (pass != LocalPass::BeforeIk) {
        if (bone.type == mdl::BoneType::CoRotate) {
            rotation = ScaledRotation(GrantSource(bones[bone.tailBone], pass),
                                      static_cast<float>(bone.tailIdx), GrantUnit::Percent);
            StoreRotation(bone.physicsQuat, rotation);
        } else if (bone.type == mdl::BoneType::RotateGrant) {
            rotation = RotationProduct(GrantSource(bones[bone.tailIdx], pass), rotation);
        }
    }

    if (bone.flags & mdl::kBoneFlagRotInherit) {
        const auto source = LoadMatrix(bones[bone.tailIdx].matLocal);
        D3DXQUATERNION inherited;
        D3DXQuaternionRotationMatrix(&inherited, &source);
        rotation = RotationProduct(
            ScaledRotation(inherited, bone.inheritRatio, GrantUnit::Fraction), rotation);
    }

    auto local = RotationMatrix(rotation);
    if (!(bone.flags & mdl::kBoneFlagTransInherit)) {
        SetLocalTransform(bone, local);
        return;
    }

    const auto& source = bones[bone.tailIdx].physicsOffset;
    const float x = source[0] * bone.inheritRatio;
    const float y = source[1] * bone.inheritRatio;
    const float z = source[2] * bone.inheritRatio;
    D3DXMATRIX translation;
    D3DXMatrixTranslation(&translation, x, y, z);
    D3DXMatrixMultiply(&local, &local, &translation);
    SetLocalTransform(bone, local);
    // Deferred bones use a provisional transform until their IK sources have settled.
    if (pass != LocalPass::BeforeIk) {
        bone.physicsOffset[0] += x;
        bone.physicsOffset[1] += y;
        bone.physicsOffset[2] += z;
    }
}

bool PhysicsControlsBone(const mdl::BoneRecord& bone, int physicsMode) {
    return (bone.hasRigidBody & 1) &&
           (physicsMode == 1 || (physicsMode >= 2 && !bone.physicsDisabled));
}

void PublishTransform(mdl::BoneRecord& bone, int physicsMode) {
    if (!PhysicsControlsBone(bone, physicsMode))
        std::memcpy(bone.matExtra, bone.matInit, sizeof(bone.matExtra));
}

void ApplyParent(mdl::BoneRecord& bone, D3DXMATRIX parent) {
    const auto local = LoadMatrix(bone.matLocal);
    D3DXMATRIX world;
    D3DXMatrixMultiply(&world, &local, &parent);
    StoreMatrix(bone.matInit, world);
    parent._41 = parent._42 = parent._43 = 0;
    parent._44 = 1;
    StoreMatrix(bone.matWorld, parent);
}

void UseLocalAsWorld(mdl::BoneRecord& bone) {
    std::memcpy(bone.matInit, bone.matLocal, sizeof(bone.matInit));
    D3DXMATRIX identity;
    D3DXMatrixIdentity(&identity);
    StoreMatrix(bone.matWorld, identity);
}

void UpdateWorld(mdl::BoneRecord& bone, const mdl::BoneRecord* bones) {
    if (bone.parent >= 0)
        ApplyParent(bone, LoadMatrix(bones[bone.parent].matInit));
    else
        UseLocalAsWorld(bone);
}

void ResolveParent(mdl::BoneRecord& bone, const mdl::ModelRecord& model,
                   mdl::ModelRecord* const* slots) {
    const auto* parents = model.boneOrderTable;
    const auto* binding = parents && bone.slotIndex >= 0 ? &parents[bone.slotIndex] : nullptr;
    if (binding && binding->linkedModel < -1) {
        UseLocalAsWorld(bone);
        return;
    }
    const bool perBone = binding && binding->linkedModel >= 0;
    if (!perBone && bone.parent < 0)
        binding = parents;
    if (!binding || binding->linkedModel < 0 || !slots || !slots[binding->linkedModel]) {
        UpdateWorld(bone, model.boneTable);
        return;
    }

    const auto& source = slots[binding->linkedModel]->boneTable[binding->linkedBone];
    auto parent = LoadMatrix(source.matExtra);
    D3DXMATRIX translation;
    D3DXMatrixTranslation(&translation, source.position[0], source.position[1], source.position[2]);
    D3DXMatrixMultiply(&parent, &translation, &parent);
    if (perBone) {
        D3DXMatrixTranslation(&translation, -bone.position[0], -bone.position[1],
                              -bone.position[2]);
        D3DXMatrixMultiply(&parent, &translation, &parent);
    }
    ApplyParent(bone, parent);
}

void WorldPos(float dst[3], const mdl::BoneRecord& bone) {
    const float* mw = bone.matInit;
    const float* rest = bone.position;
#if defined(_M_IX86)
    mikudancestudio::mmd_math::transformPoint(dst, rest, mw);
#else
    dst[0] = mw[0] * rest[0] + mw[4] * rest[1] + mw[8] * rest[2] + mw[12];
    dst[1] = mw[1] * rest[0] + mw[5] * rest[1] + mw[9] * rest[2] + mw[13];
    dst[2] = mw[2] * rest[0] + mw[6] * rest[1] + mw[10] * rest[2] + mw[14];
#endif
}

float Dot3(const float a[3], const float b[3]) {
#if defined(_M_IX86)
    return mikudancestudio::mmd_math::dot3(a, b);
#else
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
#endif
}

float SquaredDistance3(const float a[3], const float b[3]) {
#if defined(_M_IX86)
    return mikudancestudio::mmd_math::squaredDistance3(a, b);
#else
    const float dx = a[0] - b[0];
    const float dy = a[1] - b[1];
    const float dz = a[2] - b[2];
    return dy * dy + dx * dx + dz * dz;
#endif
}

void Cross3(float dst[3], const float a[3], const float b[3]) {
#if defined(_M_IX86)
    mikudancestudio::mmd_math::cross3(dst, a, b);
#else
    dst[0] = a[1] * b[2] - a[2] * b[1];
    dst[1] = a[2] * b[0] - a[0] * b[2];
    dst[2] = a[0] * b[1] - a[1] * b[0];
#endif
}

void ProjectAxisOnLocal(float axis[3], const mdl::BoneRecord& bone) {
    const float* r = bone.matWorld;
    float out[3];
    out[0] = Dot3(r, axis);
    out[1] = Dot3(r + 4, axis);
    out[2] = Dot3(r + 8, axis);
    d3dx::Api::vec3Normalize(axis, out);
}

void SetHingeAxis(float axis[3], const mdl::BoneRecord& link, int component) {
    const float* basis = link.matWorld + component * 4;
    const float direction = basis[0] * axis[0] + basis[1] * axis[1] + basis[2] * axis[2];
    axis[0] = axis[1] = axis[2] = 0;
    axis[component] = direction < 0.0f ? -1.0f : 1.0f;
}

float SelectIkAxis(float axis[3], const mdl::BoneRecord& link, bool pmx, bool firstHalf) {
    if (!pmx && IsKnee(link)) {
        SetHingeAxis(axis, link, 0);
        return 1.0f;
    }
    if (pmx && firstHalf && link.ikLimitsEnabled) {
        const auto locked = [&](int i) {
            return link.ikLimitMin[i] == 0 && link.ikLimitMax[i] == 0;
        };
        for (int i = 0; i < 3; ++i) {
            if (locked((i + 1) % 3) && locked((i + 2) % 3)) {
                SetHingeAxis(axis, link, i);
                return 1.0f;
            }
        }
    }

    ProjectAxisOnLocal(axis, link);
    if (!pmx || !(link.flags & mdl::kBoneFlagFixedAxis))
        return 1.0f;
    const auto& fixed = link.axis;
    const float alignment = fixed[1] * axis[1] + fixed[0] * axis[0] + fixed[2] * axis[2];
    std::memcpy(axis, fixed, 3 * sizeof(float));
    return alignment;
}

float LimitAngle(float angle, float low, float high, bool firstHalf) {
    if (angle < low) {
        const float reflected = 2.0f * low - angle;
        return firstHalf && reflected <= high ? reflected : low;
    }
    if (angle > high) {
        const float reflected = 2.0f * high - angle;
        return firstHalf && reflected >= low ? reflected : high;
    }
    return angle;
}

float MiddleAngle(float sine) {
    constexpr float limit = 1.535889f;
    const float angle = std::asin(sine);
    return std::clamp(angle, -limit, limit);
}

void LimitPmxRotation(D3DXMATRIX& rotation, mdl::BoneRecord& link, bool firstHalf) {
    const auto& low = link.ikLimitMin;
    const auto& high = link.ikLimitMax;
    const auto& m = rotation.m;
    constexpr float halfPi = 1.570796f;
    enum class Order {
        ZXY,
        XYZ,
        YZX
    };
    Order order;
    float x, y, z;
    if (low[0] > -halfPi && high[0] < halfPi) {
        order = Order::ZXY;
        x = MiddleAngle(-m[2][1]);
        const float c = std::cos(x);
        y = std::atan2(m[2][0] / c, m[2][2] / c);
        z = std::atan2(m[0][1] / c, m[1][1] / c);
    } else if (low[1] > -halfPi && high[1] < halfPi) {
        order = Order::XYZ;
        y = MiddleAngle(-m[0][2]);
        const float c = std::cos(y);
        x = std::atan2(m[1][2] / c, m[2][2] / c);
        z = std::atan2(m[0][1] / c, m[0][0] / c);
    } else {
        order = Order::YZX;
        z = MiddleAngle(-m[1][0]);
        const float c = std::cos(z);
        x = std::atan2(m[1][2] / c, m[1][1] / c);
        y = std::atan2(m[2][0] / c, m[0][0] / c);
    }

    D3DXMATRIX mx, my, mz, partial;
    D3DXMatrixRotationX(&mx, LimitAngle(x, low[0], high[0], firstHalf));
    D3DXMatrixRotationY(&my, LimitAngle(y, low[1], high[1], firstHalf));
    D3DXMatrixRotationZ(&mz, LimitAngle(z, low[2], high[2], firstHalf));
    switch (order) {
    case Order::ZXY:
        D3DXMatrixMultiply(&partial, &mz, &mx);
        D3DXMatrixMultiply(&rotation, &partial, &my);
        break;
    case Order::XYZ:
        D3DXMatrixMultiply(&partial, &mx, &my);
        D3DXMatrixMultiply(&rotation, &partial, &mz);
        break;
    case Order::YZX:
        D3DXMatrixMultiply(&partial, &my, &mz);
        D3DXMatrixMultiply(&rotation, &partial, &mx);
        break;
    }
    D3DXQUATERNION limited;
    D3DXQuaternionRotationMatrix(&limited, &rotation);
    StoreRotation(link.rotQuat2, limited);
}

void RotateIkLink(mdl::BoneRecord& link, const D3DXQUATERNION& step, bool pmx, bool initial,
                  bool firstHalf) {
    auto rotation = RotationProduct(LoadRotation(link.rotQuat2), step);
    if (initial)
        rotation = RotationProduct(LoadRotation(link.physicsQuat), rotation);
    StoreRotation(link.rotQuat2, rotation);
    auto local = RotationMatrix(rotation);
    if (pmx && link.ikLimitsEnabled) {
        LimitPmxRotation(local, link, firstHalf);
    } else if (!pmx && IsKnee(link) && std::atan2(local._32, local._33) < 0.0f) {
        local._23 = -local._23;
        local._32 = -local._32;
        link.rotQuat2[0] = -link.rotQuat2[0];
    }
    SetLocalTransform(link, local);
}

void RefreshIkChain(mdl::BoneRecord* bones, const mdl::IkChain& chain, int index, int physicsMode) {
    for (int i = index; i >= 0; --i) {
        auto& link = bones[chain.links[i]];
        if (physicsMode == 3 && PhysicsControlsBone(link, physicsMode))
            continue;
        UpdateWorld(link, bones);
        PublishTransform(link, physicsMode);
    }
    auto& effector = bones[chain.targetBone];
    UpdateWorld(effector, bones);
    PublishTransform(effector, physicsMode);
}

void SolveIkChain(mdl::ModelRecord& model, int chainIndex, int physicsMode) {
    const auto& chain = model.ikChains[chainIndex];
    auto* bones = model.boneTable;
    const auto& target = bones[chain.boneIndex];
    auto& effector = bones[chain.targetBone];
    if (effector.parent >= 0 && PhysicsControlsBone(bones[effector.parent], physicsMode))
        return;

    float goal[3];
    WorldPos(goal, target);
    SetLocalTransform(effector, RotationMatrix(LoadRotation(effector.physicsQuat)));
    const bool pmx = model.physicsMode == 2;
    for (int iteration = 0; iteration < chain.iterations; ++iteration) {
        const bool firstHalf = iteration < chain.iterations / 2;
        for (int index = 0; index < chain.linkCount; ++index) {
            auto& link = bones[chain.links[index]];
            float end[3], pivot[3], from[3], to[3];
            WorldPos(end, effector);
            WorldPos(pivot, link);
            for (int c = 0; c < 3; ++c) {
                from[c] = pivot[c] - end[c];
                to[c] = pivot[c] - goal[c];
            }
            d3dx::Api::vec3Normalize(from, from);
            d3dx::Api::vec3Normalize(to, to);
            const float difference = SquaredDistance3(from, to);
#ifdef MIKUDANCESTUDIO_DIAG
            WriteIkPrecheck(&model, chainIndex, iteration, index, from, to, difference, target,
                            effector, link);
#endif
            if (difference < 1e-7f)
                return;

            float axis[3];
            Cross3(axis, from, to);
            const float alignment = SelectIkAxis(axis, link, pmx, firstHalf);
            const float dot = std::clamp(Dot3(to, from), -1.0f, 1.0f);
            const float half = std::acos(dot) * 0.5f * alignment;
            const float limit = (index + 1) * chain.maxAngle * 2.0f;
            const float angle = half >= 0.0f ? std::min(half, limit) : std::max(half, -limit);
            const float sine = std::sin(angle);
            const D3DXQUATERNION step{sine * axis[0], sine * axis[1], sine * axis[2],
                                      std::cos(angle)};
#ifdef MIKUDANCESTUDIO_DIAG
            WriteIkProbe(&model, chainIndex, iteration, index, chain.iterations, chain.boneIndex,
                         chain.targetBone, chain.links[index], from, to, axis, dot, angle,
                         link.rotQuat2, &step.x);
#endif
            RotateIkLink(link, step, pmx, iteration == 0, firstHalf);
            RefreshIkChain(bones, chain, index, physicsMode);
        }
    }
}

} // namespace

void ArmBoneTransformIkProbe() {
#ifdef MIKUDANCESTUDIO_DIAG
    InterlockedExchange(&gIkProbeArmed, 1);
    InterlockedExchange(&gIkProbeWritten, 0);
#endif
}

void BoneFrameTransform(mdl::ModelRecord* model, unsigned char afterPhysics, int layer,
                        mdl::ModelRecord* const* modelSlots, int physicsMode) {
    auto* bones = model->boneTable;
    const auto active = [&](const mdl::BoneRecord& bone) {
        const bool after = (bone.flags & mdl::kBoneFlagAfterPhysics) != 0;
        return bone.layer == layer && after == (afterPhysics != 0);
    };

    // A grant can read an earlier bone's local matrix even before IK solves its source.
    for (std::uint32_t i = 0; i < model->boneCount; ++i) {
        auto& bone = bones[i];
        if (active(bone) && bone.recomputeAfterIk)
            UpdateLocal(bone, bones, LocalPass::BeforeIk);
    }
    for (std::uint32_t i = 0; i < model->boneCount; ++i) {
        auto& bone = bones[i];
        if (active(bone) && !bone.recomputeAfterIk)
            UpdateLocal(bone, bones, LocalPass::Standard);
    }
    for (std::uint32_t i = 0; i < model->boneCount; ++i) {
        auto& bone = bones[i];
        if (!active(bone))
            continue;
        ResolveParent(bone, *model, modelSlots);
        PublishTransform(bone, physicsMode);
    }
    for (std::uint32_t i = 0; i < model->ikChainCount; ++i) {
        const auto& chain = model->ikChains[i];
        if (chain.enabled && active(bones[chain.boneIndex]))
            SolveIkChain(*model, i, physicsMode);
    }
    for (std::uint32_t i = 0; i < model->boneCount; ++i) {
        auto& bone = bones[i];
        if (!active(bone) || !bone.recomputeAfterIk || bone.type == mdl::BoneType::UnderIk)
            continue;
        UpdateLocal(bone, bones, LocalPass::AfterIk);
        UpdateWorld(bone, bones);
        PublishTransform(bone, physicsMode);
    }
}

} // namespace mikudancestudio
