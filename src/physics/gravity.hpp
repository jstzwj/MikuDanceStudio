#pragma once

#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "LinearMath/btVector3.h"

namespace mikudancestudio {

// Editing or stepping a zero direction corrects the live Y field. Loading
// a project only computes the world vector from the values in the file.
inline void EnsureGravityDirection(MMDApp& app) {
    if (app.GravityX() == 0 && app.GravityY() == 0 && app.GravityZ() == 0)
        app.GravityY() = 0.1f;
}

inline btVector3 GravityVector(const MMDAppState& state) {
    float direction[] = {state.gravityX, state.gravityY, state.gravityZ};
    d3dx::Api::vec3Normalize(direction, direction);
    const float magnitude = state.gravityMagnitude;
    return btVector3(direction[0] * magnitude * 10.0f, direction[1] * magnitude * 10.0f,
                     direction[2] * magnitude * 10.0f);
}

} // namespace mikudancestudio
