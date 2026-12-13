#pragma once

#include "btBulletDynamicsCommon.h"

namespace mikudancestudio {

class MMDApp;

inline constexpr float kPhysicsStep = 1.0f / 60.0f;

inline void StepPhysicsWorld(btDiscreteDynamicsWorld& world, float elapsed = kPhysicsStep) {
    world.stepSimulation(elapsed, 10, kPhysicsStep);
}

void EvaluateModelPoses(MMDApp& app, bool afterPhysics, int mode, int skipSlot = -1);
void SyncKinematicBodies(MMDApp& app, int skipSlot = -1);

} // namespace mikudancestudio
