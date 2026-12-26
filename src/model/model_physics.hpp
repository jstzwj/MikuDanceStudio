#pragma once

#include "mikudancestudio/model.hpp"

namespace mikudancestudio {

struct PhysicsEditorState;

void CreateModelRigidBody(PhysicsScene* scene, mdl::RigidRecord& body, mdl::BoneRecord& bone,
                          const float* pose = nullptr);
void ReleaseModelPhysics(mdl::ModelRecord& model);
bool ApplyModelPhysics(mdl::ModelRecord& model, const PhysicsEditorState& editor);

} // namespace mikudancestudio
