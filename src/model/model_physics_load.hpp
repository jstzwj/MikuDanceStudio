#pragma once

#include "model_file.hpp"
#include "model_load_storage.hpp"
#include "model_physics.hpp"
#include "mikudancestudio/ported_funcs.hpp"

namespace mikudancestudio::model_load {

enum class RigidSpace {
    bone,
    model
};

inline void BeginRigidBodies(mdl::ModelRecord& model) {
    SetPhysicsMode(&model, 0, nullptr, 0);
    SetPhysicsMode(&model, 1, nullptr, 0);
    model.rigidTable = AllocateArray<mdl::RigidRecord>(model.rigidCount ? model.rigidCount : 1);
}

inline void ReadRigidBody(ModelFile& file, mdl::ModelRecord& model, mdl::RigidRecord& rigid,
                          RigidSpace space) {
    file.Read(rigid.group);
    file.Read(rigid.noCollapse);
    file.Read(rigid.shape);
    file.Read(rigid.size);
    file.Read(rigid.position);
    file.Read(rigid.rotation);
    file.Read(rigid.mass);
    file.Read(rigid.linearDamping);
    file.Read(rigid.angularDamping);
    file.Read(rigid.restitution);
    file.Read(rigid.friction);
    file.Read(rigid.mode);
    const auto index = rigid.boneIndex < 0 ? 0u : static_cast<unsigned>(rigid.boneIndex);
    if (index >= model.boneCount || rigid.group >= 16 || rigid.shape > 2)
        throw InvalidModel{};
    auto& bone = model.boneTable[index];
    rigid.kinematicFlag = rigid.mode == 2;
    rigid.staticFlag = rigid.mode == 0;
    if (space == RigidSpace::model) {
        for (int axis = 0; axis < 3; ++axis)
            rigid.position[axis] -= bone.position[axis];
    }
    CreateModelRigidBody(model.scenePtr, rigid, bone);
}

inline void AllocateJoints(mdl::ModelRecord& model) {
    model.jointTable = AllocateArray<mdl::JointRecord>(model.jointCount ? model.jointCount : 1);
    for (std::uint32_t i = 0; i < model.jointCount; ++i)
        model.jointTable[i].constraint = -1;
}

inline void ReadJoint(ModelFile& file, mdl::ModelRecord& model, mdl::JointRecord& joint) {
    file.Read(joint.position);
    file.Read(joint.rotation);
    // Each pair is stored lower then upper on disk, upper then lower in the editor.
    for (int base : {0, 6}) {
        file.ReadBytes(joint.limits + base + 3, 3 * sizeof(float));
        file.ReadBytes(joint.limits + base, 3 * sizeof(float));
    }
    file.Read(joint.springs);
    CreatePhysJoint(model.scenePtr, model, joint);
}

} // namespace mikudancestudio::model_load
