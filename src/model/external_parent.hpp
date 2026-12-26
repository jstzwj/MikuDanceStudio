#pragma once

#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/model.hpp"

namespace mikudancestudio {

inline D3DXMATRIX ExternalParentMatrix(const mdl::BoneRecord& parent, const float transform[16],
                                       const mdl::BoneRecord* child) {
    auto matrix = d3dx::LoadMatrix(transform);
    D3DXMATRIX offset;
    const auto& origin = parent.position;
    D3DXMatrixTranslation(&offset, origin[0], origin[1], origin[2]);
    D3DXMatrixMultiply(&matrix, &offset, &matrix);
    if (child) {
        const auto& pivot = child->position;
        D3DXMatrixTranslation(&offset, -pivot[0], -pivot[1], -pivot[2]);
        D3DXMatrixMultiply(&matrix, &offset, &matrix);
    }
    return matrix;
}

} // namespace mikudancestudio
