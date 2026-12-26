#pragma once

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"

namespace mikudancestudio {

inline void EvaluateModelPose(MMDApp& app, mdl::ModelRecord& model, bool afterPhysics, int mode) {
    ModelApplyMorphs(&model);
    SetPhysicsMode(&model, afterPhysics, app.ModelSlots(), mode);
}

inline void EvaluateCameraParentPose(MMDApp& app) {
    const int parent = app.CameraParentModel();
    if (parent < 0 || parent >= kModelSlotCount)
        return;
    if (auto* model = app.ModelSlot(parent))
        EvaluateModelPose(app, *model, false, app.PlaybackPhysicsMode());
}

} // namespace mikudancestudio
