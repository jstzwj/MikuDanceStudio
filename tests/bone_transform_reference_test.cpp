#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/ported_funcs.hpp"

#include <array>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <vector>

namespace {
void Check(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
} // namespace

#include "original_physics_module.hpp"

namespace {
using namespace mikudancestudio;
using Transform = void(__thiscall*)(mdl::ModelRecord*, unsigned char, int, mdl::ModelRecord* const*,
                                    int);
constexpr std::size_t transformRva = sizeof(void*) == 8 ? 0xBA210 : 0x93A60;

struct Rig {
    std::unique_ptr<mdl::ModelRecord> model = std::make_unique<mdl::ModelRecord>();
    std::array<mdl::BoneRecord, 7> bones{};
    mdl::ModelRecord* slots[1] = {model.get()};
    mdl::BoneOrderEntry parent{};
    mdl::IkChain chain{};
    std::uint16_t links[2] = {2, 1};

    Rig() {
        model->boneTable = bones.data();
        model->boneCount = static_cast<unsigned>(bones.size());
        model->boneOrderTable = &parent;
        parent.linkedModel = -1;
        model->ikChains = &chain;
        model->ikChainCount = 1;
        model->physicsMode = 2;
        chain.boneIndex = 4;
        chain.targetBone = 3;
        chain.linkCount = 2;
        chain.links = links;
        chain.enabled = 1;
        chain.iterations = 5;
        chain.maxAngle = 0.12f;
        for (auto& bone : bones) {
            bone.parent = 0;
            bone.slotIndex = -1;
            bone.physicsQuat[3] = 1;
        }
        bones[0].parent = -1;
        bones[1].type = bones[2].type = mdl::BoneType::UnderIk;
        bones[1].position[1] = 2;
        bones[2].parent = 1;
        bones[2].position[1] = 1;
        bones[3].parent = 2;
        bones[4].position[0] = 0.4f;
        bones[4].position[1] = 0.5f;
        bones[4].position[2] = -0.3f;
        bones[5].type = mdl::BoneType::CoRotate;
        bones[5].tailBone = 2;
        bones[5].tailIdx = 37;
        bones[5].recomputeAfterIk = 1;
        bones[6].type = mdl::BoneType::RotateGrant;
        bones[6].tailIdx = 1;
        bones[6].recomputeAfterIk = 1;
    }
};

template <class Setup>
void Compare(Transform original, const char* name, Setup setup, int mode = 0,
             unsigned char after = 0) {
    Rig expected, actual;
    setup(expected);
    setup(actual);
    original(expected.model.get(), after, 0, expected.slots, mode);
    BoneFrameTransform(actual.model.get(), after, 0, actual.slots, mode);
    for (std::size_t i = 0; i < actual.bones.size(); ++i) {
        const auto& a = actual.bones[i];
        const auto& b = expected.bones[i];
        const auto compare = [&](const char* field, const auto& lhs, const auto& rhs) {
            for (std::size_t j = 0; j < std::size(lhs); ++j) {
                if (std::memcmp(&lhs[j], &rhs[j], sizeof(float)) == 0)
                    continue;
                std::fprintf(stderr, "%s bone %zu %s[%zu] port %.9g original %.9g\n", name, i,
                             field, j, lhs[j], rhs[j]);
                throw std::runtime_error("bone output differs");
            }
        };
        compare("ik", a.rotQuat2, b.rotQuat2);
        compare("rotation", a.physicsQuat, b.physicsQuat);
        compare("offset", a.physicsOffset, b.physicsOffset);
        compare("local", a.matLocal, b.matLocal);
        compare("world", a.matInit, b.matInit);
        compare("parent", a.matWorld, b.matWorld);
        compare("external", a.matExtra, b.matExtra);
    }
}

void Run(Transform original) {
    Compare(original, "free", [](Rig&) {});
    Compare(original, "disabled parent", [](Rig& r) {
        r.bones[1].physicsOffset[0] = 0.5f;
        r.bones[2].slotIndex = 0;
        r.parent.linkedModel = -2;
    });
    Compare(original, "whole-model attachment", [](Rig& r) {
        r.bones[0].position[0] = 2.0f;
        r.parent.linkedModel = 0;
        r.parent.linkedBone = 4;
        auto& parent = r.bones[4].matExtra;
        parent[0] = parent[5] = parent[10] = parent[15] = 1;
        parent[13] = 1.25f;
    });
    Compare(original, "bone attachment", [](Rig& r) {
        r.bones[0].layer = 1;
        r.bones[2].slotIndex = 0;
        r.parent.linkedModel = 0;
        r.parent.linkedBone = 1;
        r.bones[1].physicsOffset[0] = 0.25f;
    });
    Compare(original, "different layer", [](Rig& r) {
        r.bones[4].layer = 1;
        r.bones[2].physicsOffset[2] = 0.5f;
    });
    Compare(original, "aligned", [](Rig& r) {
        r.bones[4].position[0] = r.bones[4].position[2] = 0;
        r.bones[1].position[0] = 0.2f;
    });
    Compare(original, "knee", [](Rig& r) {
        r.model->physicsMode = 0;
        strcpy_s(r.bones[2].name, "\x8d\xb6\x82\xd0\x82\xb4");
    });
    Compare(original, "inherit", [](Rig& r) {
        r.chain.enabled = 0;
        r.bones[1].physicsOffset[0] = 1.5f;
        r.bones[1].physicsQuat[0] = 0.6f;
        r.bones[1].physicsQuat[3] = -0.8f;
        for (int i : {2, 6}) {
            r.bones[i].flags = mdl::kBoneFlagInheritMask;
            r.bones[i].tailIdx = 1;
            r.bones[i].inheritRatio = 0.4f;
        }
    });
    Compare(original, "fixed", [](Rig& r) {
        r.bones[2].flags = mdl::kBoneFlagFixedAxis;
        r.bones[2].axis[0] = 1;
    });
    for (int axis = 0; axis < 3; ++axis) {
        Compare(original, "hinge", [axis](Rig& r) {
            auto& link = r.bones[2];
            link.ikLimitsEnabled = 1;
            link.ikLimitMin[axis] = -0.5f;
            link.ikLimitMax[axis] = 0.3f;
        });
        Compare(original, "euler", [axis](Rig& r) {
            auto& link = r.bones[2];
            link.ikLimitsEnabled = 1;
            for (int i = 0; i < 3; ++i) {
                link.ikLimitMin[i] = i < axis ? -2.0f : -0.15f;
                link.ikLimitMax[i] = i < axis ? 2.0f : 0.2f;
            }
        });
    }
    for (int mode : {1, 2, 3}) {
        Compare(original, "rigid", [](Rig& r) { r.bones[2].hasRigidBody = 1; }, mode);
        Compare(
            original, "after",
            [](Rig& r) {
                for (auto& bone : r.bones)
                    bone.flags = mdl::kBoneFlagAfterPhysics;
                r.bones[1].hasRigidBody = 1;
            },
            mode, 1);
    }
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    try {
        Check(argc == 3, "expected --original executable");
        OriginalPhysicsModule module(argv[2]);
        Run(module.Function<Transform>(transformRva));
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
