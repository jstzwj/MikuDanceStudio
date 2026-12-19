#pragma once

#include <d3d9.h>

namespace mme {

struct ObjectPlanState {
    int renderOrder = 0;
    int hostIndex = -1;
    bool visible = false;
    D3DMATRIX world = Identity();

    static D3DMATRIX Identity() {
        D3DMATRIX value = {};
        value.m[0][0] = value.m[1][1] = value.m[2][2] = value.m[3][3] = 1.0f;
        return value;
    }
};

} // namespace mme
