#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <d3d9.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <memory>
#include <vector>
#include <cmath>

#include <fcntl.h>
#include <io.h>

#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/d3d_wrapper.hpp"
#include "mikudancestudio/model.hpp"
#include "vertex_layout.hpp"
#include "mikudancestudio/physics_scene.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "model_geometry.hpp"
#include "model_skeleton.hpp"
#include "model_load_storage.hpp"
#include "model_physics_load.hpp"
#include "material_texture.hpp"

namespace mikudancestudio {
namespace {
using model_load::AllocateArray;
using model_load::AllocateUninitialized;

#include "model_labels.inc"

static const char kMsgPmxVersionJp[] = "PMX"
                                       "\x83\x74\x83\x40\x83\x43\x83\x8B"
                                       "\x82\xCC"
                                       "\x83\x6F\x81\x5B\x83\x57\x83\x87\x83\x93"
                                       "\x82\xCD"
                                       "2.0"
                                       "\x82\xB5\x82\xA9"
                                       "\x93\xC7\x82\xDD\x8D\x9E\x82\xDF"
                                       "\x82\xDC\x82\xB9\x82\xF1";
static const char kMsgPmxUtf8Jp[] = "MMD"
                                    "\x82\xC5\x82\xCD"
                                    "\x83\x47\x83\x93\x83\x52\x81\x5B\x83\x68"
                                    "\x95\xFB\x8E\xAE"
                                    "\x82\xAA"
                                    "UTF16"
                                    "\x82\xCC"
                                    "PMX"
                                    "\x83\x74\x83\x40\x83\x43\x83\x8B"
                                    "\x82\xB5\x82\xA9"
                                    "\x93\xC7\x82\xDD\x8D\x9E\x82\xDF"
                                    "\x82\xDC\x82\xB9\x82\xF1";
static const wchar_t kFmtPmxWrongMorphDataJp[] = L"\x30E2\x30C7\x30EB"
                                                 L"\"%s\""
                                                 L"\x306E"
                                                 L"\x8868\x60C5"
                                                 L"\"%s\""
                                                 L"\x306B"
                                                 L"\x4E0D\x6B63\x306A"
                                                 L"\x30C7\x30FC\x30BF"
                                                 L"\x304C"
                                                 L"\x542B\x307E\x308C\x3066"
                                                 L"\x304A\x308A\x307E\x3059"
                                                 L"\n"
                                                 L"\x5F37\x5236\x7684\x306B"
                                                 L"\x5909\x63DB\x3057\x307E\x3059";

template <std::size_t AdditionalUvCount>
void InitializePmxMainVertices(const mdl::PmxVertex* source, std::int32_t count,
                               mdl::SkinnedVertex<AdditionalUvCount>* destination) {
    for (std::int32_t i = 0; i < count; ++i) {
        const mdl::PmxVertex& vertex = source[i];
        mdl::SkinnedVertex<AdditionalUvCount>& output = destination[i];
        std::memcpy(output.base.position, vertex.position, sizeof(output.base.position));
        std::memcpy(output.base.normal, vertex.normal, sizeof(output.base.normal));
        mdl::CopyPmxUvs(vertex, output);
    }
}

void InitializePmxEdgeVertices(const mdl::PmxVertex* source, std::int32_t count,
                               mdl::EdgeVertex* destination) {
    for (std::int32_t i = 0; i < count; ++i) {
        const mdl::PmxVertex& vertex = source[i];
        mdl::EdgeVertex& output = destination[i];
        std::memcpy(output.position, vertex.position, sizeof(output.position));
        output.diffuse = 0xFF000000u;
    }
}

struct FreeText {
    void operator()(wchar_t* text) const noexcept { ::operator delete(text); }
};
using PmxText = std::unique_ptr<wchar_t[], FreeText>;

using model_load::ModelFile;

std::uint32_t TextLength(ModelFile& file) {
    const auto bytes = file.Read<std::uint32_t>();
    if (bytes % sizeof(wchar_t))
        throw model_load::InvalidModel{};
    file.Require(bytes);
    return bytes;
}

PmxText ReadTextPayload(ModelFile& file, std::uint32_t bytes) {
    if (!bytes)
        return {};
    PmxText text(AllocateArray<wchar_t>(bytes / sizeof(wchar_t) + 1));
    file.ReadBytes(text.get(), bytes);
    return text;
}
PmxText ReadText(ModelFile& file, int& nullIdx, const wchar_t* fallback = nullptr) {
    const auto bytes = TextLength(file);
    if (bytes)
        return ReadTextPayload(file, bytes);
    constexpr std::size_t capacity = 20;
    PmxText text(AllocateUninitialized<wchar_t>(capacity));
    if (fallback)
        wcscpy_s(text.get(), capacity, fallback);
    else
        swprintf_s(text.get(), capacity, L"Null_%02d", nullIdx++);
    return text;
}

#ifdef MIKUDANCESTUDIO_DIAG
void TracePmxOffset(const ModelFile& file, const char* phase, int index, int value) {
    char directory[MAX_PATH];
    const DWORD length =
        GetEnvironmentVariableA("MIKUDANCESTUDIO_PMX_TRACE_DIR", directory, MAX_PATH);
    if (length == 0 || length >= MAX_PATH)
        return;
    char path[MAX_PATH];
    sprintf_s(path, "%s\\pmx_load_trace.log", directory);
    FILE* stream = nullptr;
    if (fopen_s(&stream, path, "a") != 0 || stream == nullptr)
        return;
    fprintf(stream, "%s index=%d value=%d offset=%lld\n", phase, index, value, file.Position());
    fclose(stream);
}
#else
inline void TracePmxOffset(const ModelFile&, const char*, int, int) {
}
#endif
int ReadBoneReference(ModelFile& file, const mdl::ModelRecord& model) {
    const int bone = file.ReadIndex(model.pmxBoneIndexSize);
    if (static_cast<unsigned>(bone) >= model.boneCount)
        throw model_load::InvalidModel{};
    return bone;
}

void ReadIkLinks(ModelFile& file, const mdl::ModelRecord& model, mdl::BoneRecord& bone) {
    bone.ikTarget = ReadBoneReference(file, model);
    file.Read(bone.ikLoop);
    file.Read(bone.ikAngle);
    file.Read(bone.ikLinkCount);
    file.Require(bone.ikLinkCount, model.pmxBoneIndexSize + 1);
    if (!bone.ikLinkCount)
        return;
    bone.ikLinks = AllocateArray<mdl::PmxIkLinkRecord>(bone.ikLinkCount);
    for (int i = 0; i < bone.ikLinkCount; ++i) {
        auto& link = bone.ikLinks[i];
        link.boneIndex = ReadBoneReference(file, model);
        file.ReadBytes(&link.hasLimits, 1);
        if (link.hasLimits == 1) {
            file.Read(link.minimum);
            file.Read(link.maximum);
        }
    }
}

void BuildPmxChains(mdl::ModelRecord& model) {
    if (!model.ikChainCount)
        return;
    model.ikChains = AllocateArray<mdl::IkChain>(model.ikChainCount);
    auto* bones = model.boneTable;
    unsigned next = 0;
    for (std::uint32_t i = 0; i < model.boneCount; ++i) {
        auto& bone = bones[i];
        if (!(bone.flags & mdl::kBoneFlagIk))
            continue;
        bone.type = mdl::BoneType::Ik;
        bones[bone.ikTarget].type = mdl::BoneType::Effector;
        auto& chain = model.ikChains[next++];
        chain.boneIndex = i;
        chain.targetBone = bone.ikTarget;
        chain.linkCount = static_cast<std::uint8_t>(bone.ikLinkCount);
        chain.iterations = static_cast<std::uint16_t>(bone.ikLoop);
        chain.maxAngle = bone.ikAngle * 0.25f;
        if (chain.maxAngle > 0.0f) {
            const float minimum = (std::min)(3.141592f / chain.maxAngle, 360.0f);
            if (chain.iterations < static_cast<int>(minimum))
                chain.iterations = static_cast<std::uint16_t>(minimum);
        }
        chain.enabled = 1;
        if (!chain.linkCount)
            continue;
        chain.links = AllocateUninitialized<std::uint16_t>(chain.linkCount);
        for (unsigned l = 0; l < chain.linkCount; ++l) {
            const auto& link = bone.ikLinks[l];
            auto& member = bones[link.boneIndex];
            member.type = mdl::BoneType::UnderIk;
            chain.links[l] = static_cast<std::uint16_t>(link.boneIndex);
            if (link.hasLimits == 1) {
                member.ikLimitsEnabled = 1;
                std::copy_n(link.minimum, 3, member.ikLimitMin);
                std::copy_n(link.maximum, 3, member.ikLimitMax);
            }
        }
    }
}

void ReadPmxSkeleton(ModelFile& file, mdl::ModelRecord& model, D3DRenderer* renderer,
                     int& nullIdx) {
    file.Read(model.boneCount);
    if (!model.boneCount || model.boneCount > mdl::kBoneKeyCapacity)
        throw model_load::InvalidModel{};
    const auto width = model.pmxBoneIndexSize;
    file.Require(model.boneCount, 26 + 2 * width);
    TracePmxOffset(file, "bones-begin", model.boneCount, 0);
    model_load::AllocateBones(model);
    model.ikChainCount = 0;
    for (std::uint32_t i = 0; i < model.boneCount; ++i) {
        auto& bone = model.boneTable[i];
        bone.jpText = ReadText(file, nullIdx).release();
        WideToSjis(renderer, bone.name, bone.jpText, sizeof bone.name);
        bone.enText = ReadText(file, nullIdx).release();
        WideToSjis(renderer, bone.nameEn, bone.enText, sizeof bone.nameEn);
        file.Read(bone.position);
        bone.parent = file.ReadIndex(width);
        file.Read(bone.layer);
        model.maxBoneLayer = (std::max)(model.maxBoneLayer, bone.layer);
        file.Read(bone.flags);
        if (bone.flags & mdl::kBoneFlagTailIsBone)
            bone.tailBone = file.ReadIndex(width);
        else {
            file.Read(bone.tailOffset);
            for (int axis = 0; axis < 3; ++axis)
                bone.tailOffset[axis] += bone.position[axis];
        }
        if (bone.flags & mdl::kBoneFlagMovable)
            bone.type = mdl::BoneType::Move;
        if (bone.flags & mdl::kBoneFlagInheritMask) {
            bone.tailIdx = ReadBoneReference(file, model);
            file.Read(bone.inheritRatio);
        }
        if (bone.flags & mdl::kBoneFlagFixedAxis) {
            bone.type = mdl::BoneType::FixedAxis;
            file.Read(bone.axis);
            d3dx::Api::vec3Normalize(bone.axis, bone.axis);
        }
        if (bone.flags & mdl::kBoneFlagLocalAxes)
            file.Read(bone.localAxes);
        if (bone.flags & mdl::kBoneFlagExternalParent)
            file.Read(bone.extParent);
        if (bone.flags & mdl::kBoneFlagIk) {
            ++model.ikChainCount;
            ReadIkLinks(file, model, bone);
        }
        if (!(bone.flags & mdl::kBoneFlagVisible))
            bone.type = mdl::BoneType::InertTip;
        TracePmxOffset(file, "bone-end", i, bone.flags);
    }
    BuildPmxChains(model);
    model_load::FinishSkeleton(model);
}

bool ReadPmxGeometry(ModelFile& file, mdl::ModelRecord& model, D3DRenderer* renderer) {
    file.Read(model.vertexCount);
    const std::int32_t vertCount = static_cast<std::int32_t>(model.vertexCount);
    if (vertCount != 0) {
        file.Require(model.vertexCount,
                     37 + model.pmxBoneIndexSize + 16 * model.pmxAdditionalUvCount);
        if (!model_load::CreateVertexBuffers(model, renderer->device, model.pmxAdditionalUvCount))
            return false;
        auto* verts = model.pmxVertices = AllocateArray<mdl::PmxVertex>(vertCount);
        const std::uint8_t boneIdxSize = model.pmxBoneIndexSize;

        for (std::int32_t i = 0; i < vertCount; ++i) {
            mdl::PmxVertex& rec = verts[i];
            file.Read(rec.position);
            file.Read(rec.normal);
            file.Read(rec.uv);
            const int addl = model.pmxAdditionalUvCount;
            for (int j = 0; j < addl; ++j)
                for (int c = 0; c < 4; ++c)
                    file.Read(rec.additionalUvByComponent[c][j]);
            file.Read(rec.weightType);
            switch (rec.weightType) {
            case mdl::PmxWeightType::bdef2:
                rec.bone[0] = file.ReadIndex(boneIdxSize);
                rec.bone[1] = file.ReadIndex(boneIdxSize);
                file.Read(rec.weight[0]);
                break;
            case mdl::PmxWeightType::bdef4:
                for (int b = 0; b < 4; ++b)
                    rec.bone[b] = file.ReadIndex(boneIdxSize);
                file.Read(rec.weight);
                break;
            case mdl::PmxWeightType::sdef: {
                rec.bone[0] = file.ReadIndex(boneIdxSize);
                rec.bone[1] = file.ReadIndex(boneIdxSize);
                file.Read(rec.weight[0]);
                file.Read(rec.sdef.center);
                file.Read(rec.sdef.r0Offset);
                file.Read(rec.sdef.r1Offset);
                const float w = rec.weight[0];
                float mid[3];
                for (int c = 0; c < 3; ++c)
                    mid[c] = w * rec.sdef.r0Offset[c] + (1.0f - w) * rec.sdef.r1Offset[c];
                for (int c = 0; c < 3; ++c) {
                    rec.sdef.r0Offset[c] -= mid[c];
                    rec.sdef.r1Offset[c] -= mid[c];
                }
                break;
            }
            case mdl::PmxWeightType::bdef1:
                rec.bone[0] = file.ReadIndex(boneIdxSize);
                break;
            default:
                throw model_load::InvalidModel{};
            }
            file.Read(rec.edgeScale);
            rec.hasPmxEdgeData = 1;
        }

        void* data = nullptr;
        if (SUCCEEDED(model.vertexBuffer->Lock(0, 0, &data, 0))) {
            mdl::WritePmxVertices(model.pmxAdditionalUvCount, data, [&](auto* output) {
                InitializePmxMainVertices(verts, vertCount, output);
            });
            model.vertexBuffer->Unlock();
        }

        mdl::EdgeVertex* edgeVertices = nullptr;
        if (SUCCEEDED(
                model.vertexBuffer2->Lock(0, 0, reinterpret_cast<void**>(&edgeVertices), 0))) {
            InitializePmxEdgeVertices(verts, vertCount, edgeVertices);
            model.vertexBuffer2->Unlock();
        }
    }

    if (!model_load::ReadIndices(file, model, renderer->device, model.pmxVertexIndexSize))
        return false;

    return true;
}

void ReadPmxMaterials(ModelFile& file, mdl::ModelRecord& model, D3DRenderer* renderer) {
    const auto vertCount = static_cast<std::int32_t>(model.vertexCount);
    std::uint32_t texCount = 0;
    file.ReadBytes(&texCount, 4);
    file.Require(texCount, 4);
    auto texPaths = std::make_unique<PmxText[]>(texCount);
    for (std::uint32_t i = 0; i < texCount; ++i)
        texPaths[i] = ReadTextPayload(file, TextLength(file));
    for (int i = 0; i < 10; ++i)
        strcpy_s(model.pmdToonFileNames[i], sizeof(model.pmdToonFileNames[i]), kSharedToonNames[i]);

    file.Read(model.materialCount);
    const std::int32_t matCount = static_cast<std::int32_t>(model.materialCount);
    mdl::ModelMaterialRecord*& materials = model.materials;
    auto remaining = model.indexCount;
    file.Require(model.materialCount, 84 + 2 * model.pmxTextureIndexSize);
    if (matCount != 0) {
        materials = AllocateArray<mdl::ModelMaterialRecord>(matCount);
        const int texIdxSize = model.pmxTextureIndexSize;
        const auto readTexture = [&](auto& path) {
            const auto index = file.ReadIndex(texIdxSize);
            if (index >= 0 && static_cast<std::uint32_t>(index) < texCount &&
                LoadMaterialTexture(renderer, model.modelDirectory, texPaths[index].get(), path))
                return true;
            path[0] = L'\0';
            return false;
        };
        for (std::int32_t i = 0; i < matCount; ++i) {
            mdl::ModelMaterialRecord& mat = materials[i];
            file.Skip(TextLength(file));
            file.Skip(TextLength(file));
            model_load::ReadMaterialColors(file, mat, model_load::MaterialFormat::pmx);
            file.ReadBytes(&mat.flags, 1);
            file.Read(mat.edgeColor);
            file.Read(mat.edgeSize);
            mat.doubleSided = (mat.flags & 0x10) != 0;
            readTexture(mat.texturePath);
            readTexture(mat.spherePath);
            file.ReadBytes(&mat.sphereMode, 1);
            std::uint8_t sharedToon = 0;
            file.ReadBytes(&sharedToon, 1);
            if (sharedToon)
                file.ReadBytes(&mat.toonReference, 1);
            else
                mat.toonReference = readTexture(mat.toonPath) ? 0xFE : 0xFF;
            file.Skip(TextLength(file));
            model_load::ReadMaterialFaces(file, mat, remaining);
        }
    }
    if (vertCount > 0) {
        std::vector<float> edgeKey(vertCount, 999.79999f);
        std::vector<std::int32_t> vertMat(vertCount);
        std::uint32_t faceCursor = 0;
        for (std::int32_t mi = 0; mi < matCount; ++mi) {
            const mdl::ModelMaterialRecord& mat = materials[mi];
            const std::int32_t faces = mat.faceVertexCount;
            for (std::int32_t f = 0; f < faces; ++f) {
                const std::int32_t vi = model.indices[faceCursor++];
                if (mat.edgeSize < edgeKey[vi]) {
                    edgeKey[vi] = mat.edgeSize;
                    vertMat[vi] = mi;
                }
            }
        }
        for (std::int32_t v = 0; v < vertCount; ++v)
            model.pmxVertices[v].materialIndex = vertMat[v];
    }

    TracePmxOffset(file, "materials-end", matCount, static_cast<int>(texCount));
}

int ReadMorphTarget(ModelFile& file, const mdl::ModelRecord& model, const mdl::MorphRecord& morph,
                    unsigned width, unsigned limit) {
    int index = file.ReadIndex(width);
    if (index < 0) {
        const bool english = model.englishUI != 0;
        const auto name =
            english ? mdl::PmxTextBufferSlot::englishName : mdl::PmxTextBufferSlot::japaneseName;
        wchar_t message[256];
        _snwprintf_s(message, _TRUNCATE,
                     english ? L"%s include wrong data in morph %s" : kFmtPmxWrongMorphDataJp,
                     model.pmxTextBuffers[static_cast<std::size_t>(name)],
                     english ? morph.enText : morph.jpText);
        MessageBoxW(static_cast<HWND>(model.hwnd), message, L"load pmx model", MB_OK);
        index = 0;
    }
    if (static_cast<unsigned>(index) >= limit)
        throw model_load::InvalidModel{};
    return index;
}

int ReadMorphVertex(ModelFile& file, const mdl::ModelRecord& model) {
    const int vertex = file.ReadVertexIndex(model.pmxVertexIndexSize);
    if (static_cast<unsigned>(vertex) >= model.vertexCount)
        throw model_load::InvalidModel{};
    return vertex;
}

void ReadMorphOffsets(ModelFile& file, const mdl::ModelRecord& model, mdl::MorphRecord& morph,
                      std::vector<std::uint8_t>& vertices) {
    const int count = morph.offsetCount;
    if (!count)
        return;
    morph.offsetCount = 0;
    switch (morph.type) {
    case mdl::PmxMorphType::group:
        file.Require(count, model.pmxMorphIndexSize + 4);
        morph.groupCount = count;
        morph.groupEntries = AllocateArray<mdl::PmxGroupMorphEntry>(count);
        for (int i = 0; i < count; ++i) {
            auto& entry = morph.groupEntries[i];
            entry.morphIndex =
                ReadMorphTarget(file, model, morph, model.pmxMorphIndexSize, model.morphCount);
            file.Read(entry.weight);
        }
        break;
    case mdl::PmxMorphType::vertex:
        file.Require(count, model.pmxVertexIndexSize + 12);
        morph.offsetCount = count;
        morph.vertexEntries = AllocateArray<mdl::PmdVertexMorphEntry>(count);
        for (int i = 0; i < count; ++i) {
            auto& entry = morph.vertexEntries[i];
            entry.vertexIndex = ReadMorphVertex(file, model);
            file.Read(entry.offset);
            vertices[entry.vertexIndex] = 1;
        }
        break;
    case mdl::PmxMorphType::bone:
        file.Require(count, model.pmxBoneIndexSize + 28);
        morph.boneCount = count;
        morph.boneEntries = AllocateArray<mdl::PmxBoneMorphEntry>(count);
        for (int i = 0; i < count; ++i) {
            auto& entry = morph.boneEntries[i];
            entry.boneIndex =
                ReadMorphTarget(file, model, morph, model.pmxBoneIndexSize, model.boneCount);
            file.Read(entry.translation);
            file.Read(entry.rotation);
        }
        break;
    case mdl::PmxMorphType::uv:
    case mdl::PmxMorphType::additionalUv1:
    case mdl::PmxMorphType::additionalUv2:
    case mdl::PmxMorphType::additionalUv3:
    case mdl::PmxMorphType::additionalUv4: {
        file.Require(count, model.pmxVertexIndexSize + 16);
        const int family = mdl::UvMorphFamily(morph.type);
        morph.uvCounts[family] = count;
        morph.uvEntries[family] = AllocateArray<mdl::PmxUvMorphEntry>(count);
        for (int i = 0; i < count; ++i) {
            auto& entry = morph.uvEntries[family][i];
            entry.vertexIndex = ReadMorphVertex(file, model);
            file.Read(entry.offset);
        }
        break;
    }
    case mdl::PmxMorphType::material:
        file.Require(count, model.pmxMaterialIndexSize + 113);
        morph.materialCount = count;
        morph.materialEntries = AllocateArray<mdl::PmxMaterialMorphEntry>(count);
        for (int i = 0; i < count; ++i) {
            auto& entry = morph.materialEntries[i];
            entry.materialIndex = file.ReadIndex(model.pmxMaterialIndexSize);
            if (entry.materialIndex < -1 ||
                entry.materialIndex >= static_cast<int>(model.materialCount))
                throw model_load::InvalidModel{};
            file.Read(entry.operation);
            file.Read(entry.channels.diffuse);
            file.Read(entry.channels.specular);
            file.Read(entry.channels.specularPower);
            file.Read(entry.channels.ambient);
            file.Read(entry.channels.edgeColor);
            file.Read(entry.channels.edgeSize);
            file.Read(entry.channels.textureTint);
            file.Read(entry.channels.sphereTint);

            file.Read(entry.channels.toonTint);
        }
        break;
    default:
        throw model_load::InvalidModel{};
    }
}

void BuildVertexMorphTable(mdl::ModelRecord& model, const std::vector<std::uint8_t>& vertices) {
    model.morph0Count = static_cast<std::uint32_t>(std::count(vertices.begin(), vertices.end(), 1));
    if (!model.morph0Count)
        return;
    model.morph0Table = AllocateArray<mdl::PmdVertexMorphEntry>(model.morph0Count);
    auto* out = model.morph0Table;
    for (std::uint32_t v = 0; v < model.vertexCount; ++v) {
        if (!vertices[v])
            continue;
        out->vertexIndex = v;
        std::copy_n(model.pmxVertices[v].position, 3, out->offset);
        ++out;
    }
}

// MMD keeps repetitions within the first morph that mentions a target.
// Subsequent morphs reuse the first slot of that target.
class MorphTargets {
    struct Target {
        int owner = -1;
        int slot = -1;
    };
    std::vector<Target> lookup;
    std::vector<int> indices;

public:
    explicit MorphTargets(unsigned count) : lookup(count) {}
    int Add(int index, int morph) {
        auto& target = lookup[index];
        if (target.owner < 0)
            target = {morph, Count()};
        if (target.owner == morph)
            indices.push_back(index);
        return target.slot;
    }
    int Count() const { return static_cast<int>(indices.size()); }
    int operator[](int slot) const { return indices[slot]; }
};

void BuildBoneMorphTable(mdl::ModelRecord& model) {
    MorphTargets targets(model.boneCount);
    for (unsigned i = 0; i < model.morphCount; ++i) {
        auto& morph = model.morphs[i];
        for (int j = 0; j < morph.boneCount; ++j) {
            auto& index = morph.boneEntries[j].boneIndex;
            index = targets.Add(index, i);
        }
    }
    if (!targets.Count())
        return;
    model.boneMorphCount = targets.Count();
    model.boneMorphTable = AllocateArray<mdl::BoneMorphOffsetRecord>(targets.Count());
    for (int i = 0; i < targets.Count(); ++i) {
        auto& entry = model.boneMorphTable[i];
        entry.boneIndex = targets[i];
        entry.rotation[3] = 1.0f;
    }
}

void BuildUvMorphTable(mdl::ModelRecord& model, int family) {
    auto* end = model.morphs + model.morphCount;
    const auto* first = std::find_if(
        model.morphs, end, [family](const auto& morph) { return morph.uvCounts[family] > 0; });
    if (first == end)
        return;
    MorphTargets targets(model.vertexCount);
    for (auto* morph = first; morph != end; ++morph)
        for (int i = 0; i < morph->uvCounts[family]; ++i)
            targets.Add(morph->uvEntries[family][i].vertexIndex,
                        static_cast<int>(morph - model.morphs));
    model.uvMorphCounts.byFamily[family] = targets.Count();
    auto* records = model.uvMorphTables.byFamily[family] =
        AllocateArray<mdl::PmxUvMorphEntry>(targets.Count());
    for (int i = 0; i < targets.Count(); ++i) {
        auto& entry = records[i];
        entry.vertexIndex = targets[i];
        const auto& vertex = model.pmxVertices[entry.vertexIndex];
        if (family == 0) {
            std::copy_n(vertex.uv, 2, entry.offset);
            std::copy_n(vertex.uvMorphBaseZW, 2, entry.offset + 2);
        } else {
            for (int c = 0; c < 4; ++c)
                entry.offset[c] = vertex.additionalUvByComponent[c][family - 1];
        }
    }
}

void BuildMaterialMorphPools(mdl::ModelRecord& model) {
    const auto matCount = static_cast<int>(model.materialCount);
    const auto* materials = model.materials;
    if (matCount > 0) {
        model.materialMorphCount = model.materialCount;
        auto& pools = model.materialMorphPools;
        pools.base = AllocateArray<mdl::MaterialMorphPool>(matCount);
        pools.additive = AllocateArray<mdl::MaterialMorphPool>(matCount);
        pools.multiplicative = AllocateArray<mdl::MaterialMorphPool>(matCount);
        for (std::int32_t i = 0; i < matCount; ++i) {
            const mdl::ModelMaterialRecord& mat = materials[i];
            mdl::MaterialMorphChannels& channels = model.materialMorphPools.base[i].channels;
            std::memcpy(channels.ambient, mat.ambient, sizeof(channels.ambient));
            std::memcpy(channels.diffuse, mat.diffuseMirror, sizeof(channels.diffuse));
            channels.diffuse[3] = mat.diffuse[3];
            std::memcpy(channels.edgeColor, mat.edgeColor, sizeof(channels.edgeColor));
            channels.edgeSize = mat.edgeSize;
            std::memcpy(channels.specular, mat.specular, sizeof(channels.specular));
            channels.specularPower = mat.specularPower;
            for (float& value : channels.textureTint)
                value = 1.0f;
            for (float& value : channels.sphereTint)
                value = 1.0f;
            for (float& value : channels.toonTint)
                value = 1.0f;
        }
    }
}

void ReadPmxMorphs(ModelFile& file, mdl::ModelRecord& model, D3DRenderer* renderer, int& nullIdx) {
    file.Read(model.morphCount);
    file.Require(model.morphCount, 14);
    TracePmxOffset(file, "morphs-begin", model.morphCount, 0);
    if (model.morphCount) {
        model_load::AllocateMorphs(model);
        std::vector<std::uint8_t> vertices(model.vertexCount);
        for (unsigned i = 0; i < model.morphCount; ++i) {
            TracePmxOffset(file, "morph-record-begin", i, 0);
            auto& morph = model.morphs[i];
            morph.jpText = ReadText(file, nullIdx).release();
            WideToSjis(renderer, morph.name, morph.jpText, sizeof morph.name);
            morph.enText = ReadText(file, nullIdx).release();
            WideToSjis(renderer, morph.nameEn, morph.enText, sizeof morph.nameEn);
            file.Read(morph.panel);
            file.Read(morph.type);
            file.Read(morph.offsetCount);
            const int description =
                (static_cast<int>(morph.type) << 24) | (morph.offsetCount & 0xffffff);
            TracePmxOffset(file, "morph-header", i, description);
            ReadMorphOffsets(file, model, morph, vertices);
            TracePmxOffset(file, "morph-record-end", i, description);
        }
        BuildVertexMorphTable(model, vertices);
        BuildBoneMorphTable(model);
        for (int family = 0; family < 5; ++family)
            BuildUvMorphTable(model, family);
    }
    BuildMaterialMorphPools(model);
}

void ReadPmxDisplay(ModelFile& file, mdl::ModelRecord& model, D3DRenderer* renderer, int& nullIdx) {
    const auto frameCount = file.Read<std::uint32_t>();
    file.Require(frameCount, 13);
    if (frameCount > UINT8_MAX)
        throw model_load::InvalidModel{};
    struct DisplayFrame {
        std::uint8_t special;
        std::int32_t count;
        std::unique_ptr<mdl::PmxDisplayFrameEntry[]> entries;
        PmxText name;
        PmxText nameEn;
    };
    auto frames = std::make_unique<DisplayFrame[]>(frameCount);
    std::int32_t boneEntryTotal = 0, morphEntryTotal = 0;
    for (std::uint32_t f = 0; f < frameCount; ++f) {
        frames[f].name = ReadText(file, nullIdx);
        frames[f].nameEn = ReadText(file, nullIdx);
        file.Read(frames[f].special);
        file.Read(frames[f].count);
        auto& frame = frames[f];
        file.Require(frame.count, 2);
        frame.entries = std::make_unique<mdl::PmxDisplayFrameEntry[]>(frame.count);
        for (int e = 0; e < frame.count; ++e) {
            auto& entry = frame.entries[e];
            file.Read(entry.type);
            if (entry.type == 1) {
                entry.index = file.ReadIndex(model.pmxMorphIndexSize);
                if (static_cast<unsigned>(entry.index) >= model.morphCount)
                    throw model_load::InvalidModel{};
                ++morphEntryTotal;
            } else if (entry.type == 0) {
                entry.index = file.ReadIndex(model.pmxBoneIndexSize);
                if (static_cast<unsigned>(entry.index) >= model.boneCount)
                    throw model_load::InvalidModel{};
                ++boneEntryTotal;
            } else
                throw model_load::InvalidModel{};
        }
    }
    const int morphGroupCount = static_cast<unsigned char>(morphEntryTotal);
    model.facialFrameCount = static_cast<std::uint8_t>(morphGroupCount);
    if (morphGroupCount != 0) {
        model.displayFrames = AllocateArray<mdl::FrameGroup>(morphGroupCount);
        int w = 0;
        for (std::uint32_t f = 0; f < frameCount; ++f) {
            for (int e = 0; e < frames[f].count; ++e) {
                if (w >= morphGroupCount)
                    break;
                const mdl::PmxDisplayFrameEntry& entry = frames[f].entries[e];
                if (entry.type != 1)
                    continue;
                mdl::FrameGroup& rec = model.displayFrames[w];
                rec.groupIndex = 1;
                rec.targetIndex = static_cast<std::uint16_t>(entry.index);
                const mdl::MorphRecord& morph = model.morphs[entry.index];
                strcpy_s(rec.name, morph.name);
                strcpy_s(rec.nameEn, morph.nameEn);
                ++w;
            }
        }
    }
    if (frameCount > 0 && frames[0].count > 0 && frames[0].entries[0].type == 0) {
        model.displayRootBone = frames[0].entries[0].index;
    }
    const unsigned count = frameCount + (model.facialFrameCount ? 1 : 0);
    if (count > UINT8_MAX)
        throw model_load::InvalidModel{};
    model.groupCount = static_cast<std::uint8_t>(count);
    {
        const int groups = model.groupCount;
        auto*& displayGroups = model.displayGroups;
        displayGroups =
            AllocateArray<mdl::DisplayGroup>(std::max(groups, model.facialFrameCount ? 3 : 2));
        const mdl::BoneRecord& rootBone = model.boneTable[model.displayRootBone];
        strcpy_s(displayGroups[0].name, sizeof(displayGroups[0].name), rootBone.name);
        strcpy_s(displayGroups[1].name, sizeof(displayGroups[1].name), "Root");
        strcpy_s(displayGroups[0].nameEn, sizeof(displayGroups[0].nameEn), rootBone.nameEn);
        strcpy_s(displayGroups[1].nameEn, sizeof(displayGroups[1].nameEn), "Disp/IK/OP");
        int start = 2;
        if (model.facialFrameCount) {
            strcpy_s(displayGroups[2].name, sizeof(displayGroups[2].name), kLblFacialJp);
            strcpy_s(displayGroups[2].nameEn, sizeof(displayGroups[2].nameEn), "Facial");
            start = 3;
        }
        for (int g = start; g < groups; ++g) {
            const int frameIndex = model.facialFrameCount ? g - 1 : g;
            WideToSjis(renderer, displayGroups[g].name, frames[frameIndex].name.get(),
                       sizeof(displayGroups[g].name));
            WideToSjis(renderer, displayGroups[g].nameEn, frames[frameIndex].nameEn.get(),
                       sizeof(displayGroups[g].nameEn));
        }
    }
    model.displayBoneCount = boneEntryTotal;
    if (boneEntryTotal > 0) {
        model.displayBones = AllocateArray<mdl::FrameGroup>(boneEntryTotal);
        auto* boneFrames = model.displayBones;
        int w = 0;
        int groupIdx = 2;
        for (std::uint32_t f = 2; f < frameCount; ++f) {
            for (int e = 0; e < frames[f].count; ++e) {
                const mdl::PmxDisplayFrameEntry& entry = frames[f].entries[e];
                if (entry.type)
                    continue;
                mdl::FrameGroup& rec = boneFrames[w];
                rec.groupIndex =
                    static_cast<std::uint16_t>(model.facialFrameCount ? groupIdx + 1 : groupIdx);
                rec.targetIndex = static_cast<std::uint16_t>(entry.index);
                const mdl::BoneRecord& bone = model.boneTable[rec.targetIndex];
                strcpy_s(rec.name, bone.name);
                strcpy_s(rec.nameEn, bone.nameEn);
                ++w;
            }
            ++groupIdx;
        }
    }
}

void ReadPmxPhysics(ModelFile& file, mdl::ModelRecord& model, D3DRenderer* renderer, int& nullIdx) {
    file.Read(model.rigidCount);
    if (!model.rigidCount)
        return;
    file.Require(model.rigidCount, 69 + model.pmxBoneIndexSize);
    model_load::BeginRigidBodies(model);
    for (unsigned i = 0; i < model.rigidCount; ++i) {
        TracePmxOffset(file, "rigid-record-begin", i, model.rigidCount);
        auto& rigid = model.rigidTable[i];
        rigid.jpText = ReadText(file, nullIdx).release();
        WideToSjis(renderer, rigid.name, rigid.jpText, sizeof rigid.name);
        rigid.enText = ReadText(file, nullIdx).release();
        rigid.boneIndex = file.ReadIndex(model.pmxBoneIndexSize);
        model_load::ReadRigidBody(file, model, rigid, model_load::RigidSpace::model);
        TracePmxOffset(file, "rigid-record-end", i, model.rigidCount);
    }
    file.Read(model.jointCount);
    TracePmxOffset(file, "joints-begin", model.jointCount, model.rigidCount);
    if (!model.jointCount)
        return;
    file.Require(model.jointCount, 105 + 2 * model.pmxRigidIndexSize);
    model_load::AllocateJoints(model);
    for (unsigned i = 0; i < model.jointCount; ++i) {
        TracePmxOffset(file, "joint-record-begin", i, model.jointCount);
        auto& joint = model.jointTable[i];
        joint.jpText = ReadText(file, nullIdx).release();
        WideToSjis(renderer, joint.name, joint.jpText, sizeof joint.name);
        joint.enText = ReadText(file, nullIdx).release();
        file.Skip(1); // PMX 2.0 only defines spring 6DOF joints.
        joint.rigidA = file.ReadIndex(model.pmxRigidIndexSize);
        joint.rigidB = file.ReadIndex(model.pmxRigidIndexSize);
        model_load::ReadJoint(file, model, joint);
        TracePmxOffset(file, "joint-record-end", i, model.jointCount);
    }
}

} // namespace

bool LoadPMX(mdl::ModelRecord* modelRecord, D3DRenderer* renderer, std::uint8_t showLoadMessages,
             int fileHandle) try {
    model_load::ModelFile file(fileHandle);
    mdl::ModelRecord& model = *modelRecord;
    const bool enData = model.englishUI != 0;
    HWND hwnd = static_cast<HWND>(model.hwnd);
    int nullIdx = 0;
    file.Skip(1); // trailing space after the PMX signature
    if (file.Read<float>() != 2.0f) {
        MessageBoxA(hwnd, enData ? "PMX files version is different from 2.0." : kMsgPmxVersionJp,
                    enData ? "open file" : kTitleOpenFailJp, MB_OK);
        return false;
    }
    model.physicsMode = 2;
    file.Skip(1); // global settings size
    file.Read(model.pmxTextEncoding);
    file.Read(model.pmxAdditionalUvCount);
    file.Read(model.pmxVertexIndexSize);
    file.Read(model.pmxTextureIndexSize);
    file.Read(model.pmxMaterialIndexSize);
    file.Read(model.pmxBoneIndexSize);
    file.Read(model.pmxMorphIndexSize);
    file.Read(model.pmxRigidIndexSize);
    if (model.pmxTextEncoding != 0) {
        MessageBoxA(hwnd,
                    enData ? "MMD can't read UTF8 encorded PMX.\nPlease exchange it to UTF16."
                           : kMsgPmxUtf8Jp,
                    enData ? "open file" : kTitleOpenFailJp, MB_OK);
        return false;
    }

    if (model.pmxAdditionalUvCount > 4)
        throw model_load::InvalidModel{};
    for (auto width :
         {model.pmxVertexIndexSize, model.pmxTextureIndexSize, model.pmxMaterialIndexSize,
          model.pmxBoneIndexSize, model.pmxMorphIndexSize, model.pmxRigidIndexSize})
        if (width != 1 && width != 2 && width != 4)
            throw model_load::InvalidModel{};
    using TextSlot = mdl::PmxTextBufferSlot;
    const auto readModelText = [&](TextSlot slot, auto& mirror, const wchar_t* fallback = nullptr) {
        auto& textBuffer = model.pmxTextBuffers[static_cast<std::size_t>(slot)];
        textBuffer = ReadText(file, nullIdx, fallback).release();
        WideToSjis(renderer, mirror, textBuffer, sizeof mirror);
    };
    readModelText(TextSlot::japaneseName, model.name);
    readModelText(TextSlot::englishName, model.nameEn);
    readModelText(TextSlot::japaneseComment, model.comment, L"\x60C5\x5831\x306A\x3057");
    readModelText(TextSlot::englishComment, model.commentEn, L"NoInfo");
    if (showLoadMessages) {
        const int r = MessageBoxW(hwnd,
                                  model.pmxTextBuffers[static_cast<std::size_t>(
                                      enData ? mdl::PmxTextBufferSlot::englishComment
                                             : mdl::PmxTextBufferSlot::japaneseComment)],
                                  enData ? L"model infomation\u60c5\u5831"
                                         : L"\u30e2\u30c7\u30eb\u60c5\u5831",
                                  MB_TOPMOST | MB_OKCANCEL);
        if (r != IDOK) {
            return false;
        }
    }

    if (!ReadPmxGeometry(file, model, renderer))
        return false;
    ReadPmxMaterials(file, model, renderer);
    ReadPmxSkeleton(file, model, renderer, nullIdx);
    ReadPmxMorphs(file, model, renderer, nullIdx);
    ReadPmxDisplay(file, model, renderer, nullIdx);
    ReadPmxPhysics(file, model, renderer, nullIdx);
    file.Close();
    model_load::InitializeAnimation(model);
    model.loadComplete = 1;
    PostLoadInit(modelRecord);
    return true;
} catch (const model_load::InvalidModel&) {
    return false;
} catch (const std::bad_alloc&) {
    return false;
}

} // namespace mikudancestudio
