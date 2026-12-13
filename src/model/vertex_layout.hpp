#pragma once

#include <d3d9.h>
#include "mikudancestudio/subrecord_layout.hpp"

namespace mikudancestudio::mdl {

struct VertexFormat {
    UINT stride;
    DWORD fvf;
};

inline constexpr VertexFormat kEdgeFormat{sizeof(EdgeVertex), D3DFVF_XYZ | D3DFVF_DIFFUSE};
inline constexpr unsigned kMaxAdditionalUvs = 4;

constexpr VertexFormat ModelVertexFormat(unsigned additionalUvs) {
    if (additionalUvs > kMaxAdditionalUvs)
        additionalUvs = 0;
    DWORD fvf = D3DFVF_XYZ | D3DFVF_NORMAL | ((1 + additionalUvs) << D3DFVF_TEXCOUNT_SHIFT);
    for (unsigned i = 1; i <= additionalUvs; ++i)
        fvf |= D3DFVF_TEXCOORDSIZE4(i);
    const UINT stride = sizeof(SkinnedVertexBase) + additionalUvs * sizeof(float[4]);
    return {stride, fvf};
}

template <class Write>
void WritePmxVertices(unsigned additionalUvs, void* data, Write write) {
    switch (additionalUvs) {
    case 0: write(static_cast<SkinnedVertex<0>*>(data)); break;
    case 1: write(static_cast<SkinnedVertex<1>*>(data)); break;
    case 2: write(static_cast<SkinnedVertex<2>*>(data)); break;
    case 3: write(static_cast<SkinnedVertex<3>*>(data)); break;
    case 4: write(static_cast<SkinnedVertex<4>*>(data)); break;
    }
}

template <std::size_t Count>
void CopyPmxUvs(const PmxVertex& source, SkinnedVertex<Count>& vertex) {
    vertex.base.uv[0] = source.uv[0];
    vertex.base.uv[1] = source.uv[1];
    if constexpr (Count > 0) {
        for (std::size_t uv = 0; uv < Count; ++uv)
            for (std::size_t c = 0; c < 4; ++c)
                vertex.additionalUv[uv][c] = source.additionalUvByComponent[c][uv];
    }
}

} // namespace mikudancestudio::mdl
