#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#if defined(_M_IX86)
#include "mikudancestudio/mmd_math.hpp"
#endif
#include <Windows.h>
#include <d3d9.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "vertex_layout.hpp"
#include "mikudancestudio/ported_funcs.hpp"

namespace mikudancestudio {
namespace {

// Porting-era VB dump under MIKUDANCESTUDIO_VB_DUMP_DIR (CMake option
// MIKUDANCESTUDIO_DIAG, default OFF); the OFF stub below keeps the call
// site valid and inlines away to nothing.
#ifdef MIKUDANCESTUDIO_DIAG
bool ModelVbCaptureReady(char directory[MAX_PATH]) {
    const DWORD length =
        GetEnvironmentVariableA("MIKUDANCESTUDIO_VB_DUMP_DIR", directory, MAX_PATH);
    if (length == 0 || length >= MAX_PATH)
        return false;

    char stable[2]{};
    if (GetEnvironmentVariableA("MIKUDANCESTUDIO_AB_STABLE_CAPTURE", stable, sizeof(stable)) != 1 ||
        stable[0] != '1')
        return true;

    char requireLine[2]{};
    const bool refreshed = GetEnvironmentVariableA("MIKUDANCESTUDIO_AB_REQUIRE_LINE", requireLine,
                                                   sizeof(requireLine)) == 1 &&
                           requireLine[0] == '1';
    char gate[MAX_PATH]{};
    std::snprintf(gate, sizeof(gate), "%s\\%s", directory,
                  refreshed ? "vb.capture.active" : "vb.capture.ready");
    const DWORD attributes = GetFileAttributesA(gate);
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

void WriteBytes(const char* path, const void* bytes, DWORD size) {
    HANDLE file = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return;
    DWORD written = 0;
    WriteFile(file, bytes, size, &written, nullptr);
    CloseHandle(file);
}

void DumpModelVertexBuffers(MMDApp* app, mdl::ModelRecord* model,
                            const void* mainVertices,
                            const mdl::EdgeVertex* edgeVertices, std::uint32_t count,
                            std::uint32_t mainStride) {
    char directory[MAX_PATH]{};
    if (!ModelVbCaptureReady(directory))
        return;

    int slot = -1;
    // port diagnostic: bound = model-slot capacity (kModelSlotCount)
    for (int i = 0; i < kModelSlotCount; ++i) {
        if (app->ModelSlot(i) == model) {
            slot = i;
            break;
        }
    }
    if (slot < 0)
        return;

    // sized to the slot capacity: the old [100] let a slot >= 100 index past
    // the array (out-of-bounds InterlockedCompareExchange write)
    static LONG dumped[kModelSlotCount]{};
    if (InterlockedCompareExchange(&dumped[slot], 1, 0) != 0)
        return;

    CreateDirectoryA(directory, nullptr);
    char path[MAX_PATH]{};
    std::snprintf(path, sizeof(path), "%s\\model.%03d.main.bin", directory, slot);
    WriteBytes(path, mainVertices, mainStride * count);
    std::snprintf(path, sizeof(path), "%s\\model.%03d.edge.bin", directory, slot);
    WriteBytes(path, edgeVertices, sizeof(*edgeVertices) * count);
    std::snprintf(path, sizeof(path), "%s\\model.%03d.meta.json", directory, slot);
    char metadata[160]{};
    const mdl::ModelRecord& state = *model;
    const int chars =
        std::snprintf(metadata, sizeof(metadata),
                      "{\"schema\":1,\"slot\":%d,\"format\":%u,"
                      "\"vertex_count\":%u,\"main_stride\":%u,\"edge_stride\":16}\n",
                      slot, static_cast<unsigned>(state.physicsMode), count, mainStride);
    WriteBytes(path, metadata, static_cast<DWORD>(chars));
}
#else
inline void DumpModelVertexBuffers(MMDApp*, mdl::ModelRecord*, const void*,
                                   const mdl::EdgeVertex*, std::uint32_t, std::uint32_t) {
}
#endif

float TransformComponent(const float input[3], const float matrix[16], int component,
                         bool position) {
    float value = input[0] * matrix[component];
    value += input[1] * matrix[component + 4];
    value += input[2] * matrix[component + 8];
    if (position)
        value += matrix[component + 12];
    return value;
}

float EdgeComponent(float position, float normal, float amount) {
#if defined(_M_IX86)
    return mikudancestudio::mmd_math::edgeComponent(position, normal, amount);
#else
    return position + normal * amount;
#endif
}

float PmxEdgeComponent(float position, float normal, float frameScale, float vertexScale,
                       float materialSize) {
#if defined(_M_IX86)
    return mikudancestudio::mmd_math::pmxEdgeComponent(position, normal, frameScale, vertexScale, materialSize);
#else
    float amount = frameScale * normal;
    amount *= vertexScale;
    amount *= materialSize;
    return position + amount;
#endif
}

const float* SkinMatrix(const mdl::BoneRecord* bones, int boneCount, int index) {
    static constexpr float zero[16]{};
    return index >= 0 && index < boneCount ? bones[index].matInit : zero;
}

void SkinPmxBdef1(const mdl::PmxVertex& source, const mdl::BoneRecord* bones, int boneCount,
                  mdl::SkinnedVertexBase& destination) {
    const float* matrix = SkinMatrix(bones, boneCount, source.bone[0]);
    for (int c = 0; c < 3; ++c) {
        destination.position[c] = TransformComponent(source.position, matrix, c, true);
        destination.normal[c] = TransformComponent(source.normal, matrix, c, false);
    }
}

float BlendTransformComponent(const float* input, const float* matrix0, const float* matrix1,
                              int component, float weight0, bool position) {
#if defined(_M_IX86)
    return mikudancestudio::mmd_math::blendTransformComponent(input, matrix0, matrix1, component, weight0,
                                              position);
#else
    const float a = TransformComponent(input, matrix0, component, position);
    const float b = TransformComponent(input, matrix1, component, position);
    return b * (1.0f - weight0) + a * weight0;
#endif
}

template <typename Vertex>
void SkinTwoBones(const Vertex& source, const mdl::BoneRecord* bones, int boneCount,
                  float weight0, mdl::SkinnedVertexBase& destination) {
    const float* matrix0 = SkinMatrix(bones, boneCount, source.bone[0]);
    const float* matrix1 = SkinMatrix(bones, boneCount, source.bone[1]);
    for (int component = 0; component < 3; ++component) {
        destination.position[component] =
            BlendTransformComponent(source.position, matrix0, matrix1, component, weight0, true);
        destination.normal[component] =
            BlendTransformComponent(source.normal, matrix0, matrix1, component, weight0, false);
    }
}

// Keep the original accumulation order for positions and normals.
void SkinPmxBdef4(const mdl::PmxVertex& source, const mdl::BoneRecord* bones, int boneCount,
                  mdl::SkinnedVertexBase& destination) {
    const float* matrix0 = SkinMatrix(bones, boneCount, source.bone[0]);
    const float* matrix1 = SkinMatrix(bones, boneCount, source.bone[1]);
    const float* matrix2 = SkinMatrix(bones, boneCount, source.bone[2]);
    const float* matrix3 = SkinMatrix(bones, boneCount, source.bone[3]);
    for (int component = 0; component < 3; ++component) {
        float position =
            TransformComponent(source.position, matrix1, component, true) * source.weight[1];
        position +=
            TransformComponent(source.position, matrix0, component, true) * source.weight[0];
        position +=
            TransformComponent(source.position, matrix2, component, true) * source.weight[2];
        position +=
            TransformComponent(source.position, matrix3, component, true) * source.weight[3];
        destination.position[component] = position;

        float normal =
            TransformComponent(source.normal, matrix0, component, false) * source.weight[0];
        normal += TransformComponent(source.normal, matrix1, component, false) * source.weight[1];
        normal += TransformComponent(source.normal, matrix2, component, false) * source.weight[2];
        normal += TransformComponent(source.normal, matrix3, component, false) * source.weight[3];
        destination.normal[component] = normal;
    }
}

// x64 helper RVA 0xC2D20: SDEF rotates through a blended quaternion that
// the original builds with a dot-sign-corrected normalized lerp (not a
// true slerp). `t` reaches 1 - weight0, so weight0 = 1 keeps q0.
void BlendSdefQuaternions(float out[4], const float from[4], const float to[4], float t) {
    const float dot = ((to[0] * from[0] + to[3] * from[3]) + to[1] * from[1]) + to[2] * from[2];
    float delta[4];
    if (dot >= 0.0f) {
        delta[0] = to[0] - from[0];
        delta[1] = to[1] - from[1];
        delta[2] = to[2] - from[2];
        delta[3] = to[3] - from[3];
    } else {
        t = -t;
        delta[0] = to[0] + from[0];
        delta[1] = to[1] + from[1];
        delta[2] = to[2] + from[2];
        delta[3] = to[3] + from[3];
    }
    out[0] = delta[0] * t + from[0];
    out[1] = delta[1] * t + from[1];
    out[2] = delta[2] * t + from[2];
    out[3] = delta[3] * t + from[3];
    const float length =
        std::sqrt(((out[0] * out[0] + out[1] * out[1]) + out[2] * out[2]) + out[3] * out[3]);
    if (length <= 0.0f) {
        out[0] = 0.0f;
        out[1] = 0.0f;
        out[2] = 0.0f;
        out[3] = 1.0f;
        return;
    }
    const float inverse = 1.0f / length;
    out[0] *= inverse;
    out[1] *= inverse;
    out[2] *= inverse;
    out[3] *= inverse;
}

// x64 PMX worker 0x140120285. The loader has already rebased R0/R1 onto the
// weighted SDEF midpoint, which makes the blend stable at the bind pose.
// For every component the original computes
//   Pc = M0(C)*w0 + M1(C)*(1-w0)            (full affine transforms)
//   U  = M0linear(R0)*w0 + M1linear(R1)*(1-w0)  (no translation)
//   center = ((U + Pc) + Pc) * 0.5          (exact x64 folding)
// and places the vertex at R * (position - C) + center, where R comes from
// D3DXQuaternionRotationMatrix on both bone matrices, the nlerp above, and
// D3DXMatrixRotationQuaternion - the very entry points the x64 imports, so
// even degenerate zero-matrix references produce identical bits.
void SkinPmxSdef(const mdl::PmxVertex& source, const mdl::BoneRecord* bones,
                 int boneCount, mdl::SkinnedVertexBase& destination) {
    const float* matrix0 = SkinMatrix(bones, boneCount, source.bone[0]);
    const float* matrix1 = SkinMatrix(bones, boneCount, source.bone[1]);
    const float weight0 = source.weight[0];
    const float weight1 = 1.0f - weight0;
    const float* center = source.sdef.center;
    const float* r0 = source.sdef.r0Offset;
    const float* r1 = source.sdef.r1Offset;

    float pivot[3];
    for (int component = 0; component < 3; ++component) {
        const float blendedCenter = TransformComponent(center, matrix0, component, true) * weight0 +
                                    TransformComponent(center, matrix1, component, true) * weight1;
        const float blendedArms = TransformComponent(r0, matrix0, component, false) * weight0 +
                                  TransformComponent(r1, matrix1, component, false) * weight1;
        pivot[component] = ((blendedArms + blendedCenter) + blendedCenter) * 0.5f;
    }

    float quaternion0[4];
    float quaternion1[4];
    float quaternion[4];
    d3dx::Api::quatFromMatrix(quaternion0, reinterpret_cast<const d3dx::D3DXMATRIXF*>(matrix0));
    d3dx::Api::quatFromMatrix(quaternion1, reinterpret_cast<const d3dx::D3DXMATRIXF*>(matrix1));
    BlendSdefQuaternions(quaternion, quaternion0, quaternion1, weight1);
    d3dx::D3DXMATRIXF blended;
    d3dx::Api::matrixRotationQuaternion(&blended, quaternion);
    const float* rotation = &blended.m[0][0];

    const float delta[3] = {source.position[0] - center[0], source.position[1] - center[1],
                            source.position[2] - center[2]};
    for (int component = 0; component < 3; ++component) {
        destination.position[component] =
            TransformComponent(delta, rotation, component, false) + pivot[component];
        destination.normal[component] =
            TransformComponent(source.normal, rotation, component, false);
    }
}

// x64 PMX common tail 0x140120A01/0x140120A9C: both branches truncate the
// material's edge channels to 8 bits. The self-shadow render pass forces an
// opaque alpha word; the regular pass keeps the material's own edge alpha.
std::uint32_t PackPmxEdgeColor(const mdl::ModelMaterialRecord& material, bool opaqueAlpha) {
    const auto channel = [](float value) -> std::uint32_t {
        return static_cast<std::uint8_t>(static_cast<std::int32_t>(value * 255.0f));
    };
    const std::uint32_t red = channel(material.edgeColor[0]);
    const std::uint32_t green = channel(material.edgeColor[1]);
    const std::uint32_t blue = channel(material.edgeColor[2]);
    const std::uint32_t alpha = opaqueAlpha ? 0xFFu : channel(material.edgeColor[3]);
    return (alpha << 24) | (red << 16) | (green << 8) | blue;
}

// One PMX morph's vertex/UV contribution (the x64 direct ladder at
// RVA 0xC2030..0xC2659; group references RVA 0xC1870 reuse it with the
// group weight folded in after the morph value, one multiply at a time).
// Bone (2) and material (8) morphs live in ModelApplyMorphs instead.
void AccumPmxVertexMorph(mdl::PmxVertex* vertices, const mdl::MorphRecord& morph, float value,
                         float groupWeight) {
    if (morph.type == 1) {
        const int count = morph.offsetCount;
        for (int k = 0; k < count; ++k) {
            const mdl::PmdVertexMorphEntry& entry = morph.vertexEntries[k];
            mdl::PmxVertex& vertex = vertices[entry.vertexIndex];
            vertex.position[0] += entry.offset[0] * value * groupWeight;
            vertex.position[1] += entry.offset[1] * value * groupWeight;
            vertex.position[2] += entry.offset[2] * value * groupWeight;
        }
        return;
    }
    if (morph.type < 3 || morph.type > 7)
        return;
    const int family = morph.type - 3;
    const int count = morph.uvCounts[family];
    const mdl::PmxUvMorphEntry* entries = morph.uvEntries[family];
    for (int k = 0; k < count; ++k) {
        const mdl::PmxUvMorphEntry& entry = entries[k];
        mdl::PmxVertex& vertex = vertices[entry.vertexIndex];
        if (family == 0) {
            vertex.uv[0] += entry.offset[0] * value * groupWeight;
            vertex.uv[1] += entry.offset[1] * value * groupWeight;
        } else {
            for (int component = 0; component < 4; ++component)
                vertex.additionalUvByComponent[component][family - 1] +=
                    entry.offset[component] * value * groupWeight;
        }
    }
}

// RVA 0xC1415..0xC17EB plus 0xC17FE..0xC2670: the PMX twin of
// the PMD morph pass. Morph zero's aggregated position table and the five
// flattened UV base tables restore every morph-targeted component first,
// then each morph (including morph zero - unlike PMD) accumulates its
// weighted offsets; group morphs scale the vertex/UV morphs they reference.
void ApplyPmxVertexMorphs(mdl::ModelRecord* model) {
    mdl::ModelRecord& record = *model;
    mdl::MorphRecord* morphs = model->morphs;
    mdl::PmxVertex* vertices = record.pmxVertices;
    if (morphs == nullptr || vertices == nullptr)
        return;

    const mdl::PmdVertexMorphEntry* base = model->morph0Table;
    const std::uint32_t baseCount = model->morph0Count;
    if (base != nullptr) {
        for (std::uint32_t i = 0; i < baseCount; ++i) {
            mdl::PmxVertex& vertex = vertices[base[i].vertexIndex];
            vertex.position[0] = base[i].offset[0];
            vertex.position[1] = base[i].offset[1];
            vertex.position[2] = base[i].offset[2];
        }
    }

    for (int family = 0; family < 5; ++family) {
        const mdl::PmxUvMorphEntry* entries = model->uvMorphTables.byFamily[family];
        const std::int32_t count = model->uvMorphCounts.byFamily[family];
        if (entries == nullptr || count <= 0)
            continue;
        for (int i = 0; i < count; ++i) {
            mdl::PmxVertex& vertex = vertices[entries[i].vertexIndex];
            if (family == 0) {
                vertex.uv[0] = entries[i].offset[0];
                vertex.uv[1] = entries[i].offset[1];
            } else {
                for (int component = 0; component < 4; ++component)
                    vertex.additionalUvByComponent[component][family - 1] =
                        entries[i].offset[component];
            }
        }
    }

    const int morphCount = record.morphCount;
    for (int i = 0; i < morphCount; ++i) {
        const mdl::MorphRecord& morph = morphs[i];
        const float weight = morph.value;
        if (weight == 0.0f)
            continue;
        if (morph.type != 0) {
            AccumPmxVertexMorph(vertices, morph, weight, 1.0f);
            continue;
        }
        const int groupCount = morph.groupCount;
        for (int k = 0; k < groupCount; ++k) {
            const mdl::PmxGroupMorphEntry& ref = morph.groupEntries[k];
            AccumPmxVertexMorph(vertices, morphs[ref.morphIndex], weight, ref.weight);
        }
    }
}

// 0x4B0C74..0x4B0CE9 and 0x4B1C9C..0x4B1D8B.  PMD morph zero is
// the base table; all following morphs contain offsets indexed through it.
void ApplyPmdVertexMorphs(mdl::ModelRecord* model) {
    mdl::ModelRecord& record = *model;
    mdl::PmdVertex* vertices = record.rawVertices;
    const mdl::PmdVertexMorphEntry* base = model->morph0Table;
    const std::uint32_t baseCount = model->morph0Count;
    if (vertices == nullptr || base == nullptr)
        return;

    for (std::uint32_t i = 0; i < baseCount; ++i) {
        const mdl::PmdVertexMorphEntry& entry = base[i];
        mdl::PmdVertex& vertex = vertices[entry.vertexIndex];
        vertex.position[0] = entry.offset[0];
        vertex.position[1] = entry.offset[1];
        vertex.position[2] = entry.offset[2];
    }

    mikudancestudio::mdl::MorphRecord* morphs = model->morphs;
    const int morphCount = record.morphCount;
    if (morphs == nullptr || morphCount <= 1)
        return;
    for (int i = 1; i < morphCount; ++i) {
        mikudancestudio::mdl::MorphRecord* morph = &morphs[i];
        const float weight = morph->value;
        if (weight == 0.0f)
            continue;
        auto* entries = morph->vertexEntries;
        const std::uint32_t count = morph->offsetCount;
        if (entries == nullptr)
            continue;
        for (std::uint32_t k = 0; k < count; ++k) {
            const mdl::PmdVertexMorphEntry& entry = entries[k];
            mdl::PmdVertex& vertex = vertices[entry.vertexIndex];
            vertex.position[0] += entry.offset[0] * weight;
            vertex.position[1] += entry.offset[1] * weight;
            vertex.position[2] += entry.offset[2] * weight;
        }
    }
}

float ModelEdgeDistance(MMDApp* app, const mdl::ModelRecord& model, const float world[16]) {
    float point[4] = {0, 0, 0, 1};
    if (model.boneTable && model.boneCount) {
        const auto& anchor = model.boneTable[model.boneCount > 1 ? 1 : 0];
        for (int c = 0; c < 4; ++c)
            point[c] = TransformComponent(anchor.position, anchor.matInit, c, true);
    }

    const auto worldCoordinate = [&](int c) {
        return TransformComponent(point, world, c, false) + point[3] * world[c + 12];
    };
    const float dx = worldCoordinate(0) - app->ViewOffsetX();
    const float dy = worldCoordinate(1) - app->ViewOffsetY();
    const float dz = worldCoordinate(2) - app->CameraDistance();
    const float distance = std::sqrt(dx * dx + dy * dy + dz * dz);
#if defined(_M_IX86)
    return mmd_math::edgeDistanceScale(distance, app->CameraFov(), model.edgeScale);
#else
    return distance * 0.000045f * (app->CameraFov() * 0.6f + 1.0f) * model.edgeScale;
#endif
}

void SkinPmd(const mdl::ModelRecord* model, float edgeDistance, mdl::EdgeVertex* edgeVertices,
             mdl::SkinnedVertexBase* mainVertices) {
    const auto* vertices = model->rawVertices;
    const auto* bones = model->boneTable;
    if (vertices == nullptr || bones == nullptr)
        return;

#pragma omp parallel for
    for (int i = 0; i < static_cast<int>(model->vertexCount); ++i) {
        const mdl::PmdVertex& src = vertices[i];
        mdl::SkinnedVertexBase& main = mainVertices[i];
        mdl::EdgeVertex& edge = edgeVertices[i];
        SkinTwoBones(src, bones, model->boneCount, src.weightPercent * 0.01f, main);
        main.uv[0] = src.uv[0];
        main.uv[1] = src.uv[1];

        const float amount = src.edgeDisabled ? -0.005f : edgeDistance;
        for (int c = 0; c < 3; ++c)
            edge.position[c] = EdgeComponent(main.position[c], main.normal[c], amount);
    }
}

template <std::size_t AdditionalUvCount>
void SkinPmx(const mdl::ModelRecord* model, float edgeDistance, bool opaqueEdge,
             mdl::EdgeVertex* edgeVertices, mdl::SkinnedVertex<AdditionalUvCount>* mainVertices) {
    const mdl::ModelRecord& record = *model;
    const std::uint32_t vertexCount = record.vertexCount;
    const mdl::PmxVertex* vertices = record.pmxVertices;
    const mdl::BoneRecord* bones = model->boneTable;
    const mdl::ModelMaterialRecord* materials = model->materials;
    const int boneCount = static_cast<int>(record.boneCount);
    if (vertices == nullptr || bones == nullptr || materials == nullptr)
        return;

    // x64 forks the stride workers through VCOMP90 (_vcomp_for_static_simple_
    // init/end): the per-vertex loop is the original's default-schedule
    // parallel region. MSVC /openmp (OpenMP 2.0) only accepts signed loop
    // indexes, so this is one signed index where the port kept unsigned.
#pragma omp parallel for
    for (int i = 0; i < static_cast<int>(vertexCount); ++i) {
        const mdl::PmxVertex& source = vertices[i];
        mdl::SkinnedVertex<AdditionalUvCount>& main = mainVertices[i];
        mdl::EdgeVertex& edge = edgeVertices[i];
        switch (source.weightType) {
        case mdl::PmxWeightType::bdef2:
            SkinTwoBones(source, bones, boneCount, source.weight[0], main.base);
            break;
        case mdl::PmxWeightType::bdef1:
            SkinPmxBdef1(source, bones, boneCount, main.base);
            break;
        case mdl::PmxWeightType::bdef4:
            SkinPmxBdef4(source, bones, boneCount, main.base);
            break;
        case mdl::PmxWeightType::sdef:
            SkinPmxSdef(source, bones, boneCount, main.base);
            break;
        default:
            break;
        }
        mdl::CopyPmxUvs(source, main);

        const mdl::ModelMaterialRecord& material = materials[source.materialIndex];
        edge.diffuse = PackPmxEdgeColor(material, opaqueEdge);
        if (source.hasPmxEdgeData == 0) {
            for (int component = 0; component < 3; ++component)
                edge.position[component] =
                    EdgeComponent(main.base.position[component], main.base.normal[component],
                                  -0.005f);
        } else {
            for (int component = 0; component < 3; ++component) {
                edge.position[component] =
                    PmxEdgeComponent(main.base.position[component], main.base.normal[component],
                                     edgeDistance, source.edgeScale, material.edgeSize);
            }
        }
    }
}

} // namespace

void UpdateModelVertexBuffers(MMDApp* app, mdl::ModelRecord* model, const float frameWorld[16]) {
    if (!app || !model || !frameWorld || !model->loadComplete || !model->vertexCount)
        return;

    const bool pmx = model->physicsMode == 2;
    if (pmx)
        ApplyPmxVertexMorphs(model);
    else
        ApplyPmdVertexMorphs(model);

    auto* mainBuffer = model->vertexBuffer;
    auto* edgeBuffer = model->vertexBuffer2;
    const unsigned additionalUvs = pmx ? model->pmxAdditionalUvCount : 0;
    if (!mainBuffer || !edgeBuffer || additionalUvs > mdl::kMaxAdditionalUvs)
        return;

    const float edgeDistance = ModelEdgeDistance(app, *model, frameWorld);
    const auto format = mdl::ModelVertexFormat(additionalUvs);
    const UINT count = model->vertexCount;
    void* vertices = nullptr;
    void* edges = nullptr;
    if (FAILED(mainBuffer->Lock(0, format.stride * count, &vertices, 0)))
        return;
    if (FAILED(edgeBuffer->Lock(0, mdl::kEdgeFormat.stride * count, &edges, 0))) {
        mainBuffer->Unlock();
        return;
    }

    auto* edgeVertices = static_cast<mdl::EdgeVertex*>(edges);
    if (pmx) {
        const bool opaque = app->state.selfShadowEnabled != 0;
        mdl::WritePmxVertices(additionalUvs, vertices, [&](auto* output) {
            SkinPmx(model, edgeDistance, opaque, edgeVertices, output);
        });
    } else {
        SkinPmd(model, edgeDistance, edgeVertices, static_cast<mdl::SkinnedVertexBase*>(vertices));
    }
    DumpModelVertexBuffers(app, model, vertices, edgeVertices, count, format.stride);
    mainBuffer->Unlock();
    edgeBuffer->Unlock();
}

} // namespace mikudancestudio
