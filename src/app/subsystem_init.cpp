#include "mikudancestudio/physics_scene.hpp"
#include "mikudancestudio/ported_funcs.hpp"

namespace mikudancestudio {

void PhysicsSceneInit(PhysicsScene* scene) {
    // 0x401362..0x40138F: every slot except owner(+0) and groundBody is
    // explicitly zeroed (dword stores on x86, qword on x64).
    scene->gizmoSphereVB = nullptr;
    scene->gizmoSphereIB = nullptr;
    scene->gizmoCubeVB = nullptr;
    scene->gizmoCubeIB = nullptr;
    scene->gizmoSphere33VB = nullptr;
    scene->gizmoSphere33IB = nullptr;
    scene->gizmoArrowVB = nullptr;
    scene->gizmoIdentityIB = nullptr;
    scene->gizmoBoxSelVB = nullptr;
    scene->gizmoBoxSelIB = nullptr;
    scene->collisionConfig = nullptr;
    scene->dispatcher = nullptr;
    scene->broadphase = nullptr;
    scene->solver = nullptr;
    scene->world = nullptr;
    scene->constraintId = 0;
}

} // namespace mikudancestudio
