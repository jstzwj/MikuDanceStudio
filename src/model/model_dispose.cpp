#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <d3d9.h>

#include <cstdint>
#include <new>

#include "btBulletDynamicsCommon.h"

#include "model_physics.hpp"
#include "mikudancestudio/physics_scene.hpp"
#include "mikudancestudio/ported_funcs.hpp"

namespace mikudancestudio {
namespace {

template <typename T> inline void DeleteOwnedStorage(T*& pointer) {
    ::operator delete(pointer);
    pointer = nullptr;
}

template <typename T> inline void ReleaseCom(T*& object) {
    if (object != nullptr) {
        object->Release();
        object = nullptr;
    }
}

void ReleasePhysConstraint(PhysicsScene* physics, int constraintId) {
    if (constraintId < 0 || physics == nullptr || physics->world == nullptr)
        return;
    btDiscreteDynamicsWorld* const world = physics->world;
    for (int i = world->getNumConstraints() - 1; i >= 0; --i) {
        btTypedConstraint* const item = world->getConstraint(i);
        if (item != nullptr && item->getUid() == constraintId) {
            world->removeConstraint(item);
            delete item;
            return;
        }
    }
}

void ReleasePhysRigid(PhysicsScene* physics, btRigidBody* body) {
    if (physics == nullptr || physics->world == nullptr || body == nullptr)
        return;
    physics->world->removeRigidBody(body);
    delete body->getMotionState();
    delete body->getCollisionShape();
    delete body;
}

}

void ReleaseModelPhysics(mdl::ModelRecord& model) {
    PhysicsScene* scene = model.scenePtr;

    if (model.jointTable) {
        for (std::uint32_t i = 0; i < model.jointCount; ++i) {
            mdl::JointRecord* jt = &model.jointTable[i];
            ReleasePhysConstraint(scene, jt->constraint);
            DeleteOwnedStorage(jt->jpText);
            DeleteOwnedStorage(jt->enText);
        }
    }
    DeleteOwnedStorage(model.jointTable);

    if (model.rigidTable) {
        for (std::uint32_t i = 0; i < model.rigidCount; ++i) {
            mdl::RigidRecord* rb = &model.rigidTable[i];
            ReleasePhysRigid(scene, rb->body);
            rb->body = nullptr;
            DeleteOwnedStorage(rb->jpText);
            DeleteOwnedStorage(rb->enText);
        }
    }
    DeleteOwnedStorage(model.rigidTable);
    model.jointCount = 0;
    model.rigidCount = 0;
}

void ModelDispose(mdl::ModelRecord* m) {
    auto& model = *m;
    ReleaseModelPhysics(model);

    for (int slot = 0; slot < mdl::kUndoHistoryDepth; ++slot) {
        for (auto& ring : model.undoRings) {
            auto& undo = ring.slots[slot];
            DeleteOwnedStorage(undo.keySnapshots);
            DeleteOwnedStorage(undo.bonePose);
        }
    }

    DeleteOwnedStorage(model.morphTimelineRows);
    DeleteOwnedStorage(model.boneTimelineRows);

    if (model.displayKeys != nullptr) {
        for (int i = 0; i < static_cast<int>(mdl::kDisplayKeyCapacity); ++i) {
            DeleteOwnedStorage(mdl::IkStates(model.displayKeys[i]));
        }
        for (int i = 0; i < static_cast<int>(mdl::kDisplayKeyCapacity); ++i) {
            DeleteOwnedStorage(mdl::SelectorStates(model.displayKeys[i]));
        }
    }
    DeleteOwnedStorage(model.displayKeys);
    DeleteOwnedStorage(model.morphKeys);
    DeleteOwnedStorage(model.boneKeys);

    DeleteOwnedStorage(model.boneSelection);
    DeleteOwnedStorage(model.bonePhysicsState);
    DeleteOwnedStorage(model.displayBones);
    DeleteOwnedStorage(model.displayGroups);
    DeleteOwnedStorage(model.displayFrames);

    if (model.morphs != nullptr && model.morphCount > 0) {
        const std::uint32_t n = model.morphCount;
        for (std::uint32_t i = 0; i < n; ++i) {
            mdl::MorphRecord& morph = model.morphs[i];
            DeleteOwnedStorage(morph.jpText);
            DeleteOwnedStorage(morph.enText);
            DeleteOwnedStorage(morph.vertexEntries);
            for (auto& entries : morph.uvEntries)
                DeleteOwnedStorage(entries);
            DeleteOwnedStorage(morph.boneEntries);
            DeleteOwnedStorage(morph.groupEntries);
            DeleteOwnedStorage(morph.materialEntries);
        }
    }

    DeleteOwnedStorage(model.morph0Table);
    for (auto& table : model.uvMorphTables.byFamily)
        DeleteOwnedStorage(table);
    DeleteOwnedStorage(model.boneMorphTable);
    DeleteOwnedStorage(model.reservedMorphTable);
    DeleteOwnedStorage(model.materialMorphPools.base);
    DeleteOwnedStorage(model.materialMorphPools.additive);
    DeleteOwnedStorage(model.materialMorphPools.multiplicative);

    DeleteOwnedStorage(model.morphs);

    if (model.ikChains != nullptr && model.ikChainCount > 0) {
        const int n = model.ikChainCount;
        for (int i = 0; i < n; ++i)
            DeleteOwnedStorage(model.ikChains[i].links);
    }
    DeleteOwnedStorage(model.ikChains);

    DeleteOwnedStorage(model.morphKeyCursors);
    DeleteOwnedStorage(model.morphTrackActive);
    DeleteOwnedStorage(model.boneKeyCursors);
    DeleteOwnedStorage(model.boneTrackActive);

    if (model.boneTable) {
        for (std::uint32_t i = 0; i < model.boneCount; ++i) {
            auto& bone = model.boneTable[i];
            DeleteOwnedStorage(bone.jpText);
            DeleteOwnedStorage(bone.enText);
            DeleteOwnedStorage(bone.ikLinks);
        }
    }
    DeleteOwnedStorage(model.boneTable);

    DeleteOwnedStorage(model.materials);
    DeleteOwnedStorage(model.indices);
    DeleteOwnedStorage(model.rawVertices);
    DeleteOwnedStorage(model.pmxVertices);
    delete[] model.boneOrderTable;
    model.boneOrderTable = nullptr;

    ReleaseCom(model.vertexBuffer2);
    ReleaseCom(model.vertexBuffer);
    ReleaseCom(model.indexBuffer);

    for (auto& text : model.pmxTextBuffers)
        DeleteOwnedStorage(text);
}

void ClearModelSlot(mdl::ModelRecord*& slot) {
    if (!slot)
        return;
    ModelDispose(slot);
    delete slot;
    slot = nullptr;
}

}
