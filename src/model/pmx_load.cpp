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
#include "model_file.hpp"
#include "model_load_storage.hpp"
#include "model_physics.hpp"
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

IDirect3DDevice9* DevOf(D3DRenderer* renderer) {
    return renderer->device;
}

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

}

bool LoadPMX(mdl::ModelRecord* modelRecord, D3DRenderer* renderer, std::uint8_t showLoadMessages,
             std::uint8_t englishUI, PathResolutionWorkspace& paths, int fileHandle) try {
    (void)englishUI;
    (void)paths;
    model_load::ModelFile file(fileHandle);
    mdl::ModelRecord& model = *modelRecord;
    const bool enData = model.englishUI != 0;
    HWND hwnd = static_cast<HWND>(model.hwnd);
    char text[256];
    int nullIdx = 0;

    file.ReadBytes(text, 1);
    float version = 0.0f;
    file.ReadBytes(&version, 4);
    if (version != 2.0f) {
        if (enData)
            sprintf_s(text, 0x100, "PMX files version is different from 2.0.");
        else
            sprintf_s(text, 0x100, kMsgPmxVersionJp);
        MessageBoxA(hwnd, text, enData ? "open file" : kTitleOpenFailJp, 0);
        return false;
    }
    model.physicsMode = 2;
    file.ReadBytes(text, 1);
    file.ReadBytes(&model.pmxTextEncoding, 1);
    file.ReadBytes(&model.pmxAdditionalUvCount, 1);
    file.ReadBytes(&model.pmxVertexIndexSize, 1);
    file.ReadBytes(&model.pmxTextureIndexSize, 1);
    file.ReadBytes(&model.pmxMaterialIndexSize, 1);
    file.ReadBytes(&model.pmxBoneIndexSize, 1);
    file.ReadBytes(&model.pmxMorphIndexSize, 1);
    file.ReadBytes(&model.pmxRigidIndexSize, 1);
    if (model.pmxTextEncoding != 0) {
        sprintf_s(text, 0x100,
                  enData ? "MMD can't read UTF8 encorded PMX.\nPlease exchange it to "
                           "UTF16."
                         : kMsgPmxUtf8Jp);
        MessageBoxA(hwnd, text, enData ? "open file" : kTitleOpenFailJp, 0);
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
        const int r =
            MessageBoxW(hwnd,
                        model.pmxTextBuffers[static_cast<std::size_t>(
                            enData ? mdl::PmxTextBufferSlot::englishComment
                                   : mdl::PmxTextBufferSlot::japaneseComment)],
                        enData ? L"Model Infomation" : L"\x30E2\x30C7\x30EB\x60C5\x5831", 0x40001u);
        if (r != 1) {
            return false;
        }
    }

    file.Read(model.vertexCount);
    const std::int32_t vertCount = static_cast<std::int32_t>(model.vertexCount);
    if (vertCount != 0) {
        IDirect3DDevice9* dev = DevOf(renderer);
        if (!dev)
            return false;
        const auto format = mdl::ModelVertexFormat(model.pmxAdditionalUvCount);
        auto*& vb = model.vertexBuffer;
        if (dev->CreateVertexBuffer(format.stride * vertCount, D3DUSAGE_WRITEONLY, format.fvf,
                                    D3DPOOL_MANAGED, &vb, nullptr) != D3D_OK) {
            sprintf_s(text, 0x100,
                      enData ? "The performance of the graphics card doesn't suffice."
                             : kMsgNoPerfJp);
            MessageBoxA(hwnd, text, enData ? "open file" : kTitleOpenFailJp, 0);
            return false;
        }
        auto*& vb2 = model.vertexBuffer2;
        if (dev->CreateVertexBuffer(mdl::kEdgeFormat.stride * vertCount, D3DUSAGE_WRITEONLY,
                                    mdl::kEdgeFormat.fvf, D3DPOOL_MANAGED, &vb2,
                                    nullptr) != D3D_OK) {
            sprintf_s(text, 0x100,
                      enData ? "The performance of the graphics card doesn't suffice."
                             : kMsgNoPerfJp);
            MessageBoxA(hwnd, text, enData ? "open file" : kTitleLoad2Jp, 0);
            return false;
        }

        model.pmxVertices = AllocateUninitialized<mdl::PmxVertex>(vertCount);
        auto* verts = model.pmxVertices;
        std::memset(verts, 0, 40 * vertCount);

        const std::uint8_t boneIdxSize = model.pmxBoneIndexSize;

        for (std::int32_t i = 0; i < vertCount; ++i) {
            mdl::PmxVertex& rec = verts[i];
            file.ReadBytes(&rec, 0x20);
            const int addl = model.pmxAdditionalUvCount;
            for (int j = 0; j < addl; ++j)
                for (int c = 0; c < 4; ++c)
                    file.ReadBytes(&rec.additionalUvByComponent[c][j], 4);
            file.ReadBytes(&rec.weightType, 1);
            switch (rec.weightType) {
            case mdl::PmxWeightType::bdef2:
                rec.bone[0] = file.ReadIndex(boneIdxSize);
                rec.bone[1] = file.ReadIndex(boneIdxSize);
                file.ReadBytes(rec.weight, 4);
                break;
            case mdl::PmxWeightType::bdef4:
                for (int b = 0; b < 4; ++b)
                    rec.bone[b] = file.ReadIndex(boneIdxSize);
                file.ReadBytes(rec.weight, 0x10);
                break;
            case mdl::PmxWeightType::sdef: {
                rec.bone[0] = file.ReadIndex(boneIdxSize);
                rec.bone[1] = file.ReadIndex(boneIdxSize);
                file.ReadBytes(rec.weight, 4);
                file.ReadBytes(rec.sdef.center, 0xC);
                file.ReadBytes(rec.sdef.r0Offset, 0xC);
                file.ReadBytes(rec.sdef.r1Offset, 0xC);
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
                break;
            }
            file.ReadBytes(&rec.edgeScale, 4);
            rec.hasPmxEdgeData = 1;
        }

        void* data = nullptr;
        if (model.pmxAdditionalUvCount <= mdl::kMaxAdditionalUvs &&
            SUCCEEDED(vb->Lock(0, 0, &data, 0))) {
            mdl::WritePmxVertices(model.pmxAdditionalUvCount, data, [&](auto* output) {
                InitializePmxMainVertices(verts, vertCount, output);
            });
            vb->Unlock();
        }

        mdl::EdgeVertex* edgeVertices = nullptr;
        if (SUCCEEDED(vb2->Lock(0, 0, reinterpret_cast<void**>(&edgeVertices), 0))) {
            InitializePmxEdgeVertices(verts, vertCount, edgeVertices);
            vb2->Unlock();
        }
    }

    file.Read(model.indexCount);
    const std::int32_t faceCount = static_cast<std::int32_t>(model.indexCount);
    if (faceCount != 0) {
        IDirect3DDevice9* dev = DevOf(renderer);
        file.Require(faceCount, model.pmxVertexIndexSize);
        const bool wideIdx = model.pmxVertexIndexSize >= 4;
        IDirect3DIndexBuffer9*& ib = model.indexBuffer;
        if (dev->CreateIndexBuffer((wideIdx ? 4 : 2) * faceCount, 0,
                                   wideIdx ? D3DFMT_INDEX32 : D3DFMT_INDEX16, D3DPOOL_MANAGED, &ib,
                                   nullptr) != D3D_OK) {
            sprintf_s(text, 0x100,
                      enData ? "The performance of the graphics card doesn't suffice."
                             : kMsgNoPerfJp);
            MessageBoxA(hwnd, text, "CreateIndexBuffer", 0);
            return false;
        }
        model.indices = AllocateArray<std::int32_t>(faceCount);
        auto* indices = model.indices;
        const auto showIndexLockFailure = [&]() {
            sprintf_s(text, 0x100,
                      enData ? "The performance of the graphics card doesn't suffice."
                             : kMsgNoPerfJp);
            MessageBoxA(hwnd, text, "pIndBuf->Lock", 0);
        };
        if (wideIdx) {
            std::uint32_t* gpuIndices = nullptr;
            if (ib->Lock(0, 0, reinterpret_cast<void**>(&gpuIndices), 0) == D3D_OK) {
                for (std::int32_t i = 0; i < faceCount; ++i) {
                    const std::int32_t value = file.ReadVertexIndex(model.pmxVertexIndexSize);
                    indices[i] = value;
                    gpuIndices[i] = static_cast<std::uint32_t>(value);
                }
                ib->Unlock();
            } else {
                showIndexLockFailure();
                return false;
            }
        } else {
            std::uint16_t* gpuIndices = nullptr;
            if (ib->Lock(0, 0, reinterpret_cast<void**>(&gpuIndices), 0) == D3D_OK) {
                for (std::int32_t i = 0; i < faceCount; ++i) {
                    const std::int32_t value = file.ReadVertexIndex(model.pmxVertexIndexSize);
                    indices[i] = value;
                    gpuIndices[i] = static_cast<std::uint16_t>(value);
                }
                ib->Unlock();
            } else {
                showIndexLockFailure();
                return false;
            }
        }
    }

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
            file.Read(mat.diffuse);
            std::memcpy(mat.diffuseMirror, mat.diffuse, sizeof(mat.diffuseMirror));
            file.Read(mat.specular);
            file.Read(mat.specularPower);
            file.Read(mat.ambient);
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
            file.Read(mat.faceVertexCount);
        }
    }
    if (vertCount > 0) {
        std::vector<float> edgeKey(vertCount, 999.79999f);
        std::vector<std::int32_t> vertMat(vertCount);
        std::int32_t faceCursor = 0;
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
    texPaths.reset();

    TracePmxOffset(file, "materials-end", matCount, static_cast<int>(texCount));

    file.Read(model.boneCount);
    const std::int32_t boneCount = static_cast<std::int32_t>(model.boneCount);
    TracePmxOffset(file, "bones-begin", boneCount, 0);
    const std::uint8_t boneIdxSize = model.pmxBoneIndexSize;
    std::int32_t ikBoneCount = 0;
    std::int32_t centerBone = -1;
    bool centerFound = false;
    if (boneCount > 0) {
        model_load::AllocateBones(model);

        mikudancestudio::mdl::BoneRecord* bones = model.boneTable;
        for (std::int32_t i = 0; i < boneCount; ++i) {
            mikudancestudio::mdl::BoneRecord* bone = &bones[i];
            bone->jpText = ReadText(file, nullIdx).release();
            WideToSjis(renderer, bone->name, reinterpret_cast<const wchar_t*>(bone->jpText), 0x14);
            if (!std::memcmp(bone->name, kNameCenter2Jp, 9)) {
                model.centerBone = i;
                centerFound = true;
            } else if (!centerFound && !std::memcmp(bone->name, kNameCenterJp, 9)) {
                model.centerBone = i;
            }
            bone->enText = ReadText(file, nullIdx).release();
            WideToSjis(renderer, bone->nameEn, reinterpret_cast<const wchar_t*>(bone->enText),
                       0x14);
            file.ReadBytes(bone->position, 4);
            file.ReadBytes(&bone->position[1], 4);
            file.ReadBytes(&bone->position[2], 4);
            bone->parent = file.ReadIndex(boneIdxSize);
            file.ReadBytes(&bone->layer, 4);
            if (model.maxBoneLayer < bone->layer)
                model.maxBoneLayer = bone->layer;
            file.ReadBytes(&bone->flags, 2);
            if (bone->flags & mdl::kBoneFlagTailIsBone) {
                bone->tailBone = file.ReadIndex(boneIdxSize);
            } else {
                file.ReadBytes(bone->tailOffset, 4);
                file.ReadBytes(&bone->tailOffset[1], 4);
                file.ReadBytes(&bone->tailOffset[2], 4);
                bone->tailOffset[0] += bone->position[0];
                bone->tailOffset[1] += bone->position[1];
                bone->tailOffset[2] += bone->position[2];
            }
            if (bone->flags & mdl::kBoneFlagMovable)
                bone->type = mdl::BoneType::Move;
            if (bone->flags & mdl::kBoneFlagInheritMask) {
                bone->tailIdx = file.ReadIndex(boneIdxSize);
                file.ReadBytes(&bone->inheritRatio, 4);
            }
            if (bone->flags & mdl::kBoneFlagFixedAxis) {
                bone->type = mdl::BoneType::FixedAxis;
                file.ReadBytes(bone->axis, 4);
                file.ReadBytes(&bone->axis[1], 4);
                file.ReadBytes(&bone->axis[2], 4);
                float axis[3] = {bone->axis[0], bone->axis[1], bone->axis[2]};
                d3dx::Api::vec3Normalize(axis, axis);
                bone->axis[0] = axis[0];
                bone->axis[1] = axis[1];
                bone->axis[2] = axis[2];
            }
            if (bone->flags & mdl::kBoneFlagLocalAxes) {
                for (int f = 0; f < 6; ++f)
                    file.ReadBytes(bone->localAxes + f, 4);
            }
            if (bone->flags & mdl::kBoneFlagExternalParent)
                file.ReadBytes(&bone->extParent, 4);
            if (bone->flags & mdl::kBoneFlagIk) {
                ++ikBoneCount;
                bone->ikTarget = file.ReadIndex(boneIdxSize);
                file.ReadBytes(&bone->ikLoop, 4);
                file.ReadBytes(&bone->ikAngle, 4);
                file.ReadBytes(&bone->ikLinkCount, 4);
                if (bone->ikLinkCount > 0) {
                    bone->ikLinks = AllocateArray<mdl::PmxIkLinkRecord>(bone->ikLinkCount);
                    for (int l = 0; l < bone->ikLinkCount; ++l) {
                        mdl::PmxIkLinkRecord& link = bone->ikLinks[l];
                        link.boneIndex = file.ReadIndex(boneIdxSize);
                        file.ReadBytes(&link.hasLimits, 1);
                        if (link.hasLimits == 1) {
                            file.Read(link.minimum);
                            file.Read(link.maximum);
                        }
                    }
                }
            }
            if (!(bone->flags & mdl::kBoneFlagVisible))
                bone->type = mdl::BoneType::InertTip;
            bone->rotQuat[3] = 1.0f;
            bone->rotQuat2[3] = 1.0f;
            bone->matWorld[14] = 0.0f;
            for (int f = 0; f < 16; ++f)
                bone->matWorld[f] = (f % 5 == 0) ? 1.0f : 0.0f;
            bone->slotIndex = -1;
            bone->rigidIdx = -296;
            TracePmxOffset(file, "bone-end", i, bone->flags);
        }

        model.ikChainCount = ikBoneCount;
        if (ikBoneCount > 0) {
            model.ikChains = AllocateArray<mdl::IkChain>(ikBoneCount);
            int chain = 0;
            for (std::int32_t i = 0; i < boneCount; ++i) {
                mikudancestudio::mdl::BoneRecord* bone = &bones[i];
                if (!(bone->flags & mdl::kBoneFlagIk))
                    continue;
                bone->type = mdl::BoneType::Ik;
                bones[bone->ikTarget].type = mdl::BoneType::Effector;
                mdl::IkChain& ch = model.ikChains[chain];
                ch.boneIndex = i;
                ch.targetBone = bone->ikTarget;
                ch.linkCount = static_cast<std::uint8_t>(bone->ikLinkCount);
                ch.iterations = static_cast<std::uint16_t>(bone->ikLoop);
                ch.maxAngle = bone->ikAngle * 0.25f;
                if (ch.maxAngle != 0.0f) {
                    float lim = 3.141592025756836f / ch.maxAngle;
                    if (lim > 360.0f)
                        lim = 360.0f;
                    if (ch.iterations < static_cast<int>(lim))
                        ch.iterations = static_cast<std::uint16_t>(static_cast<int>(lim));
                }
                ch.enabled = 1;
                const int linkCount = ch.linkCount;
                if (linkCount != 0) {
                    ch.links = AllocateUninitialized<std::uint16_t>(linkCount);
                    for (int l = 0; l < linkCount; ++l) {
                        const mdl::PmxIkLinkRecord& link = bone->ikLinks[l];
                        bones[link.boneIndex].type = mdl::BoneType::UnderIk;
                        ch.links[l] = static_cast<std::uint16_t>(link.boneIndex);
                        if (link.hasLimits == 1) {
                            mikudancestudio::mdl::BoneRecord* lb = &bones[link.boneIndex];
                            lb->ikLimitsEnabled = 1;
                            std::memcpy(lb->ikLimitMin, link.minimum, sizeof(lb->ikLimitMin));
                            std::memcpy(lb->ikLimitMax, link.maximum, sizeof(lb->ikLimitMax));
                        }
                    }
                }
                ++chain;
            }
        }

        for (std::int32_t i = 0; i < boneCount; ++i) {
            auto* bone = &bones[i];
            const int parent = bone->parent;
            const bool inherits =
                bone->type == mdl::BoneType::RotateGrant ||
                (model.physicsMode == 2 && (bone->flags & mdl::kBoneFlagInheritMask));
            bone->recomputeAfterIk =
                (parent >= 0 && bones[parent].recomputeAfterIk) ||
                (inherits && bones[bone->tailIdx].type == mdl::BoneType::UnderIk);
            if (bone->recomputeAfterIk)
                continue;
            if (parent >= 0) {
                const std::int32_t pl = bones[parent].layer;
                if (bone->layer < pl)
                    bone->layer = pl;
                const mdl::BoneType pt = bones[parent].type;
                const bool parentIk =
                    (pt == mdl::BoneType::UnderIk || pt == mdl::BoneType::Effector);
                if (bone->type != mdl::BoneType::UnderIk && bone->type != mdl::BoneType::Effector &&
                    model.physicsMode == 2 && parentIk) {
                    ++bone->layer;
                    if (model.maxBoneLayer < bone->layer)
                        model.maxBoneLayer = bone->layer;
                }
            }
        }
    }
    InitBoneSortOrder(modelRecord);

    auto vmap = std::make_unique<std::uint8_t[]>(vertCount);
    file.Read(model.morphCount);
    const std::int32_t morphCount = static_cast<std::int32_t>(model.morphCount);
    TracePmxOffset(file, "morphs-begin", morphCount, 0);
    std::int32_t boneMorphTotal = 0, uvMorphTotal = 0, uv2Total = 0, uv3Total = 0, uv4Total = 0,
                 uv5Total = 0;
    const std::uint8_t vertIdxSize = model.pmxVertexIndexSize;
    const std::uint8_t morphIdxSize = model.pmxMorphIndexSize;
    const std::uint8_t matIdxSize = model.pmxMaterialIndexSize;
    if (morphCount > 0) {
        model_load::AllocateMorphs(model);
        for (std::int32_t i = 0; i < morphCount; ++i) {
            TracePmxOffset(file, "morph-record-begin", i, 0);
            mdl::MorphRecord& morph = model.morphs[i];
            morph.jpText = ReadText(file, nullIdx).release();
            WideToSjis(renderer, morph.name, morph.jpText, 0x14);
            morph.enText = ReadText(file, nullIdx).release();
            WideToSjis(renderer, morph.nameEn, morph.enText, 0x14);
            file.ReadBytes(&morph.panel, 1);
            file.ReadBytes(&morph.type, 1);
            file.ReadBytes(&morph.offsetCount, 4);
            const std::int32_t cnt = morph.offsetCount;
            const std::uint8_t type = morph.type;
            TracePmxOffset(file, "morph-header", i,
                           (static_cast<int>(type) << 24) | (cnt & 0x00FFFFFF));
            if (cnt == 0) {
                TracePmxOffset(file, "morph-record-end", i, 0);
                continue;
            }
            switch (type) {
            case 0: {
                morph.groupCount = cnt;
                morph.groupEntries = AllocateArray<mdl::PmxGroupMorphEntry>(cnt);
                for (int o = 0; o < cnt; ++o) {
                    mdl::PmxGroupMorphEntry& entry = morph.groupEntries[o];
                    entry.morphIndex = file.ReadIndex(morphIdxSize);
                    if (entry.morphIndex < 0) {
                        wchar_t wbuf[256];
                        if (enData)
                            swprintf_s(wbuf, 0x100, L"%s include wrong data in morph %s",
                                       model.pmxTextBuffers[static_cast<std::size_t>(
                                           mdl::PmxTextBufferSlot::englishName)],
                                       reinterpret_cast<LPCWSTR>(morph.enText));
                        else
                            swprintf_s(wbuf, 0x100, kFmtPmxWrongMorphDataJp,
                                       model.pmxTextBuffers[static_cast<std::size_t>(
                                           mdl::PmxTextBufferSlot::japaneseName)],
                                       reinterpret_cast<LPCWSTR>(morph.jpText));
                        MessageBoxW(hwnd, wbuf, L"load pmx model", 0);
                        entry.morphIndex = 0;
                    }
                    file.ReadBytes(&entry.weight, 4);
                }
                morph.offsetCount = 0;
                break;
            }
            case 1: {
                morph.vertexEntries = AllocateArray<mdl::PmdVertexMorphEntry>(cnt);
                for (int o = 0; o < cnt; ++o) {
                    mdl::PmdVertexMorphEntry& entry = morph.vertexEntries[o];
                    entry.vertexIndex = file.ReadVertexIndex(vertIdxSize);
                    file.Read(entry.offset);
                    vmap[entry.vertexIndex] = 1;
                }
                break;
            }
            case 2: {
                morph.boneCount = cnt;
                morph.boneEntries = AllocateArray<mdl::PmxBoneMorphEntry>(cnt);
                for (int o = 0; o < cnt; ++o) {
                    mdl::PmxBoneMorphEntry& entry = morph.boneEntries[o];
                    entry.boneIndex = file.ReadIndex(boneIdxSize);
                    if (entry.boneIndex < 0) {
                        wchar_t wbuf[256];
                        if (enData)
                            swprintf_s(wbuf, 0x100, L"%s include wrong data in morph %s",
                                       model.pmxTextBuffers[static_cast<std::size_t>(
                                           mdl::PmxTextBufferSlot::englishName)],
                                       reinterpret_cast<LPCWSTR>(morph.enText));
                        else
                            swprintf_s(wbuf, 0x100, kFmtPmxWrongMorphDataJp,
                                       model.pmxTextBuffers[static_cast<std::size_t>(
                                           mdl::PmxTextBufferSlot::japaneseName)],
                                       reinterpret_cast<LPCWSTR>(morph.jpText));
                        MessageBoxW(hwnd, wbuf, L"load pmx model", 0);
                        entry.boneIndex = 0;
                    }
                    file.Read(entry.translation);
                    file.Read(entry.rotation);
                    bool seen = false;
                    for (std::int32_t j = 0; j < i && !seen; ++j) {
                        const mdl::MorphRecord& prev = model.morphs[j];
                        if (prev.type != 2)
                            continue;
                        for (int p = 0; p < prev.boneCount; ++p) {
                            if (prev.boneEntries[p].boneIndex == entry.boneIndex) {
                                seen = true;
                                break;
                            }
                        }
                    }
                    if (!seen)
                        ++boneMorphTotal;
                }
                morph.offsetCount = 0;
                break;
            }
            case 3:
            case 4:
            case 5:
            case 6:
            case 7: {
                const int family = type - 3;
                morph.uvCounts[family] = cnt;
                morph.uvEntries[family] = AllocateArray<mdl::PmxUvMorphEntry>(cnt);
                for (int o = 0; o < cnt; ++o) {
                    mdl::PmxUvMorphEntry& entry = morph.uvEntries[family][o];
                    entry.vertexIndex = file.ReadVertexIndex(vertIdxSize);
                    file.Read(entry.offset);
                    bool seen = false;
                    for (std::int32_t j = 0; j < i && !seen; ++j) {
                        const mdl::MorphRecord& prev = model.morphs[j];
                        if (prev.type != type)
                            continue;
                        for (int p = 0; p < prev.uvCounts[family]; ++p) {
                            if (prev.uvEntries[family][p].vertexIndex == entry.vertexIndex) {
                                seen = true;
                                break;
                            }
                        }
                    }
                    if (seen)
                        continue;
                    switch (type) {
                    case 3:
                        ++uvMorphTotal;
                        break;
                    case 4:
                        ++uv2Total;
                        break;
                    case 5:
                        ++uv3Total;
                        break;
                    case 6:
                        ++uv4Total;
                        break;
                    case 7:
                        ++uv5Total;
                        break;
                    }
                }
                morph.offsetCount = 0;
                break;
            }
            case 8: {
                morph.materialCount = cnt;
                morph.materialEntries = AllocateArray<mdl::PmxMaterialMorphEntry>(cnt);
                for (int o = 0; o < cnt; ++o) {
                    mdl::PmxMaterialMorphEntry& entry = morph.materialEntries[o];
                    entry.materialIndex = file.ReadIndex(matIdxSize);
                    file.ReadBytes(&entry.operation, 1);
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
                morph.offsetCount = 0;
                break;
            }
            default:
                break;
            }
            TracePmxOffset(file, "morph-record-end", i,
                           (static_cast<int>(type) << 24) | (cnt & 0x00FFFFFF));
        }
    }

    std::int32_t vertMorphCount = 0;
    for (std::int32_t v = 0; v < vertCount; ++v)
        if (vmap[v])
            ++vertMorphCount;
    if (vertMorphCount > 0) {
        model.morph0Count = vertMorphCount;
        model.morph0Table = AllocateArray<mdl::PmdVertexMorphEntry>(vertMorphCount);
        int w = 0;
        for (std::int32_t v = 0; v < vertCount; ++v) {
            if (!vmap[v])
                continue;
            mdl::PmdVertexMorphEntry& rec = model.morph0Table[w];
            rec.vertexIndex = v;
            std::memcpy(rec.offset, model.pmxVertices[v].position, sizeof(rec.offset));
            ++w;
        }
    }
    vmap.reset();

    if (boneMorphTotal > 0) {
        model.boneMorphCount = boneMorphTotal;
        model.boneMorphTable = AllocateArray<mdl::BoneMorphOffsetRecord>(boneMorphTotal);
        int w = 0;
        for (std::int32_t i = 0; i < morphCount; ++i) {
            const mdl::MorphRecord& morph = model.morphs[i];
            if (morph.type != 2)
                continue;
            for (int o = 0; o < morph.boneCount; ++o) {
                bool seen = false;
                for (std::int32_t j = 0; j < i && !seen; ++j) {
                    const mdl::MorphRecord& prev = model.morphs[j];
                    if (prev.type != 2)
                        continue;
                    for (int p = 0; p < prev.boneCount; ++p) {
                        if (prev.boneEntries[p].boneIndex == morph.boneEntries[o].boneIndex) {
                            seen = true;
                            break;
                        }
                    }
                }
                if (seen)
                    continue;
                mdl::BoneMorphOffsetRecord& rec = model.boneMorphTable[w];
                rec.boneIndex = morph.boneEntries[o].boneIndex;
                ++w;
            }
        }
        for (std::int32_t i = 0; i < morphCount; ++i) {
            mdl::MorphRecord& morph = model.morphs[i];
            if (morph.type != 2)
                continue;
            for (int o = 0; o < morph.boneCount; ++o) {
                mdl::PmxBoneMorphEntry& entry = morph.boneEntries[o];
                for (int r = 0; r < boneMorphTotal; ++r) {
                    if (model.boneMorphTable[r].boneIndex == entry.boneIndex) {
                        entry.boneIndex = r;
                        break;
                    }
                }
            }
        }
        for (int r = 0; r < boneMorphTotal; ++r) {
            mdl::BoneMorphOffsetRecord& rec = model.boneMorphTable[r];
            rec.translation[0] = rec.translation[1] = rec.translation[2] = 0.0f;
            rec.rotation[0] = rec.rotation[1] = rec.rotation[2] = 0.0f;
            rec.rotation[3] = 1.0f;
        }
    }

    struct UvFamily {
        std::size_t type, morphFamily;
    };
    static const UvFamily kUvFamilies[5] = {{3, 0}, {4, 1}, {5, 2}, {6, 3}, {7, 4}};
    const int uvTotals[5] = {uvMorphTotal, uv2Total, uv3Total, uv4Total, uv5Total};
    for (int fam = 0; fam < 5; ++fam) {
        if (uvTotals[fam] <= 0)
            continue;
        auto* records = AllocateArray<mdl::PmxUvMorphEntry>(uvTotals[fam]);
        model.uvMorphCounts.byFamily[fam] = uvTotals[fam];
        model.uvMorphTables.byFamily[fam] = records;
        int w = 0;
        for (std::int32_t i = 0; i < morphCount; ++i) {
            const mdl::MorphRecord& morph = model.morphs[i];
            if (morph.type != kUvFamilies[fam].type)
                continue;
            const int cnt = morph.uvCounts[kUvFamilies[fam].morphFamily];
            for (int o = 0; o < cnt; ++o) {
                const std::int32_t vi =
                    morph.uvEntries[kUvFamilies[fam].morphFamily][o].vertexIndex;
                bool seen = false;
                for (std::int32_t j = 0; j < i && !seen; ++j) {
                    const mdl::MorphRecord& prev = model.morphs[j];
                    if (prev.type != kUvFamilies[fam].type)
                        continue;
                    const int pcnt = prev.uvCounts[kUvFamilies[fam].morphFamily];
                    for (int p = 0; p < pcnt; ++p) {
                        if (prev.uvEntries[kUvFamilies[fam].morphFamily][p].vertexIndex == vi) {
                            seen = true;
                            break;
                        }
                    }
                }
                if (seen)
                    continue;
                mdl::PmxUvMorphEntry& rec = records[w];
                rec.vertexIndex = vi;
                const mdl::PmxVertex& vertex = model.pmxVertices[vi];
                if (fam == 0) {
                    rec.offset[0] = vertex.uv[0];
                    rec.offset[1] = vertex.uv[1];
                    rec.offset[2] = vertex.uvMorphBaseZW[0];
                    rec.offset[3] = vertex.uvMorphBaseZW[1];
                } else {
                    for (int c = 0; c < 4; ++c)
                        rec.offset[c] = vertex.additionalUvByComponent[c][fam - 1];
                }
                ++w;
            }
        }
    }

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

    std::uint32_t frameCount = 0;
    file.ReadBytes(&frameCount, 4);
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
        file.ReadBytes(&frames[f].special, 1);
        file.ReadBytes(&frames[f].count, 4);
        if (frames[f].count > 0) {
            frames[f].entries = std::make_unique<mdl::PmxDisplayFrameEntry[]>(frames[f].count);
            for (int e = 0; e < frames[f].count; ++e) {
                mdl::PmxDisplayFrameEntry& entry = frames[f].entries[e];
                file.ReadBytes(&entry.type, 1);
                if (entry.type)
                    entry.index = file.ReadIndex(morphIdxSize);
                else
                    entry.index = file.ReadIndex(boneIdxSize);
            }
            for (int e = 0; e < frames[f].count; ++e)
                if (frames[f].entries[e].type)
                    ++morphEntryTotal;
                else
                    ++boneEntryTotal;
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
                strcpy_s(rec.name, 0x14, morph.name);
                strcpy_s(rec.nameEn, 0x14, morph.nameEn);
                ++w;
            }
        }
    }
    if (frameCount > 0 && frames[0].count > 0 && frames[0].entries[0].type == 0) {
        model.displayRootBone = frames[0].entries[0].index;
    }
    model.groupCount = static_cast<std::uint8_t>(frameCount);
    if (model.facialFrameCount)
        model.groupCount = static_cast<std::uint8_t>(frameCount + 1);
    {
        const int groups = model.groupCount;
        mdl::DisplayGroup*& displayGroups = model.displayGroups;
        displayGroups = AllocateArray<mdl::DisplayGroup>(groups ? groups : 1);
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
                strcpy_s(rec.name, 0x14, bone.name);
                strcpy_s(rec.nameEn, 0x14, bone.nameEn);
                ++w;
            }
            ++groupIdx;
        }
    }
    frames.reset();

    file.Read(model.rigidCount);
    if (model.rigidCount > 0) {
        PhysicsScene* physScene = model.scenePtr;
        SetPhysicsMode(modelRecord, 0, nullptr, 0);
        SetPhysicsMode(modelRecord, 1, nullptr, 0);
        const std::uint8_t rigidIdxSize = model.pmxRigidIndexSize;
        const std::int32_t rcount = static_cast<std::int32_t>(model.rigidCount);
        model.rigidTable = AllocateArray<mdl::RigidRecord>(rcount);
        mikudancestudio::mdl::BoneRecord* bones = model.boneTable;
        for (std::int32_t i = 0; i < rcount; ++i) {
            TracePmxOffset(file, "rigid-record-begin", i, rcount);
            mdl::RigidRecord& rb = model.rigidTable[i];
            rb.jpText = ReadText(file, nullIdx).release();
            WideToSjis(renderer, rb.name, rb.jpText, 0x14);
            rb.enText = ReadText(file, nullIdx).release();
            rb.boneIndex = file.ReadIndex(boneIdxSize);
            file.ReadBytes(&rb.group, 1);
            file.ReadBytes(&rb.noCollapse, 2);
            file.ReadBytes(&rb.shape, 1);
            file.Read(rb.size);
            file.Read(rb.position);
            file.Read(rb.rotation);
            file.ReadBytes(&rb.mass, 4);
            file.ReadBytes(&rb.linearDamping, 4);
            file.ReadBytes(&rb.angularDamping, 4);
            file.ReadBytes(&rb.restitution, 4);
            file.ReadBytes(&rb.friction, 4);
            file.ReadBytes(&rb.mode, 1);
            if (rb.mode == 2)
                rb.kinematicFlag = 1;
            if (rb.mode == 0)
                rb.staticFlag = 1;
            const std::int32_t bi = rb.boneIndex;
            const float* bp = bones[bi >= 0 ? bi : 0].position;
            rb.position[0] -= bp[0];
            rb.position[1] -= bp[1];
            rb.position[2] -= bp[2];
            CreateModelRigidBody(physScene, rb, bones[bi < 0 ? 0 : bi]);
            TracePmxOffset(file, "rigid-record-end", i, rcount);
        }

        file.Read(model.jointCount);
        TracePmxOffset(file, "joints-begin", model.jointCount, rcount);
        if (model.jointCount > 0) {
            const std::int32_t jcount = static_cast<std::int32_t>(model.jointCount);
            model.jointTable = AllocateArray<mdl::JointRecord>(jcount);
            for (std::int32_t i = 0; i < jcount; ++i) {
                TracePmxOffset(file, "joint-record-begin", i, jcount);
                mdl::JointRecord& jt = model.jointTable[i];
                jt.jpText = ReadText(file, nullIdx).release();
                WideToSjis(renderer, jt.name, jt.jpText, 0x14);
                jt.enText = ReadText(file, nullIdx).release();
                std::uint8_t jointType = 0;
                file.ReadBytes(&jointType, 1);
                jt.rigidA = file.ReadIndex(rigidIdxSize);
                jt.rigidB = file.ReadIndex(rigidIdxSize);
                file.Read(jt.position);
                file.Read(jt.rotation);
                file.ReadBytes(&jt.limits[3], 3 * sizeof(float));
                file.ReadBytes(&jt.limits[0], 3 * sizeof(float));
                file.ReadBytes(&jt.limits[9], 3 * sizeof(float));
                file.ReadBytes(&jt.limits[6], 3 * sizeof(float));
                file.Read(jt.springs);
                CreatePhysJoint(physScene, model, jt);
                TracePmxOffset(file, "joint-record-end", i, jcount);
            }
        }
    }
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
