#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <d3d9.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <cmath>

#include <fcntl.h>
#include <io.h>
#include <share.h>
#include <sys/stat.h>

#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/d3d_wrapper.hpp"
#include "mikudancestudio/model.hpp"
#include "vertex_layout.hpp"
#include "mikudancestudio/path_workspace.hpp"
#include "mikudancestudio/physics_scene.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "model_file.hpp"
#include "model_load_storage.hpp"
#include "model_physics.hpp"
#include "material_texture.hpp"

namespace mikudancestudio {
using model_load::AllocateArray;
using model_load::AllocateUninitialized;
namespace {

#include "model_labels.inc"

IDirect3DDevice9* DevOf(D3DRenderer* renderer) {
    return renderer->device;
}

bool FailBox(HWND hwnd, bool en, bool enData, const char* enMsg, const char* jpMsg,
             const char* enTitle, const char* jpTitle) {
    char text[256];
    if (enData) {
        sprintf_s(text, 0x100, "%s", enMsg);
        MessageBoxA(hwnd, text, enTitle, 0);
    } else {
        sprintf_s(text, 0x100, "%s", jpMsg);
        MessageBoxA(hwnd, text, jpTitle, 0);
    }
    return false;
}

#ifdef MIKUDANCESTUDIO_DIAG
void LogPmdRigid(const wchar_t* path, std::uint32_t rigidIndex, std::int32_t boneIndex,
                 std::uint32_t boneCount, const void* bones) {
    const char* dir = std::getenv("MIKUDANCESTUDIO_PMM_TRACE_DIR");
    if (dir == nullptr || dir[0] == '\0')
        return;
    char logPath[MAX_PATH];
    sprintf_s(logPath, "%s\\pmm_model_load.log", dir);
    FILE* stream = nullptr;
    if (fopen_s(&stream, logPath, "ab") != 0 || stream == nullptr)
        return;
    fprintf(stream,
            "pmd-rigid path=%ls rigid=%lu bone=%ld bone_count=%lu "
            "bones=%p\r\n",
            path != nullptr ? path : L"", static_cast<unsigned long>(rigidIndex),
            static_cast<long>(boneIndex), static_cast<unsigned long>(boneCount), bones);
    fclose(stream);
}
#else
inline void LogPmdRigid(const wchar_t*, std::uint32_t, std::int32_t, std::uint32_t, const void*) {
}
#endif

}

bool ModelLoadPMD(mdl::ModelRecord* modelRecord, HWND hwnd, const wchar_t* path,
                  D3DRenderer* renderer, int legacyOption, std::uint8_t showLoadMessages,
                  std::uint8_t englishUI, PhysicsScene* physicsScene,
                  PathResolutionWorkspace& paths) try {
    const bool enData = englishUI != 0;
    mdl::ModelRecord& model = *modelRecord;
    char text[256];

    model.hwnd = hwnd;
    model.scenePtr = physicsScene;
    model.englishUI = englishUI;

    ResolveUserFilePath(paths, path);
    wcscpy_s(model.path, 0x100, paths.resolvedPath);

    int fh = -1;
    errno_t err = _wsopen_s(&fh, model.path, _O_BINARY, _SH_DENYNO, _S_IREAD);
    if (err != 0) {
        if (showLoadMessages) {
            if (enData)
                sprintf_s(text, 0x100,
                          "Cannot open file:%d\n"
                          "\n"
                          "If Japanese font is included in the filename"
                          "(*.pmd),please rewrite it in English font.",
                          err),
                    MessageBoxA(hwnd, text, "open file", 0);
            else
                sprintf_s(text, 0x100, "%s:%d", kMsgOpenFailJp, err),
                    MessageBoxA(hwnd, text, kTitleOpenFailJp, 0);
        }
        return false;
    }
    model_load::ModelFile file(fh);
    wcscpy_s(model.modelDirectory, 0x100, model.path);
    {
        wchar_t* p = model.modelDirectory;
        while (*p)
            ++p;
        if (*p != L'\\')
            do {
                --p;
            } while (p != model.modelDirectory && *p != L'\\');
        p[1] = L'\0';
        SetCurrentDirectoryW(model.modelDirectory);
    }

    file.ReadBytes(text, 3);
    if (text[0] != 'P' || text[1] != 'm' || text[2] != 'd') {
        if (text[0] == 'P' && text[1] == 'M' && text[2] == 'X')
            return LoadPMX(modelRecord, renderer, showLoadMessages, englishUI, paths,
                           file.Release());
        file.Close();
        if (enData) {
            sprintf_s(text, 0x100, "This file is not for Ploygon Movie Maker !!");
            MessageBoxA(hwnd, text, "open file", 0);
        } else {
            sprintf_s(text, 0x100, "%s", kMsgNotPmdJp);
            MessageBoxA(hwnd, text, kTitleOpenFailJp, 0);
        }
        return false;
    }
    file.ReadBytes(text, 4);
    file.ReadBytes(model.name, mdl::kPmdModelNameBytes);
    file.Read(model.comment);
    if (!enData && showLoadMessages &&
        MessageBoxA(hwnd, model.comment, kTitleModelInfoJp, 0x40001u) != IDOK) {
        return false;
    }

    IDirect3DDevice9* dev = DevOf(renderer);

    file.Read(model.vertexCount);
    const std::uint32_t vertCount = model.vertexCount;
    if (vertCount != 0) {
        if (dev == nullptr) {
            return false;
        }
        constexpr auto format = mdl::ModelVertexFormat(0);
        if (dev->CreateVertexBuffer(format.stride * vertCount, D3DUSAGE_WRITEONLY, format.fvf,
                                    D3DPOOL_MANAGED, &model.vertexBuffer, nullptr) != D3D_OK) {
            FailBox(hwnd, true, enData, "The performance of the graphics card doesn't suffice.",
                    kMsgNoPerfJp, "open file", kTitleOpenFailJp);
            return false;
        }
        if (dev->CreateVertexBuffer(mdl::kEdgeFormat.stride * vertCount, D3DUSAGE_WRITEONLY,
                                    mdl::kEdgeFormat.fvf, D3DPOOL_MANAGED, &model.vertexBuffer2,
                                    nullptr) != D3D_OK) {
            FailBox(hwnd, true, enData, "The performance of the graphics card doesn't suffice.",
                    kMsgNoPerfJp, "open file", kTitleLoad2Jp);
            return false;
        }
        model.rawVertices = AllocateArray<mdl::PmdVertex>(vertCount);
        auto* recs = model.rawVertices;
        for (std::uint32_t i = 0; i < vertCount; ++i)
            file.ReadBytes(&recs[i], 0x26);

        mdl::SkinnedVertexBase* mainVertices = nullptr;
        if (SUCCEEDED(model.vertexBuffer->Lock(0, sizeof(*mainVertices) * vertCount,
                                               reinterpret_cast<void**>(&mainVertices), 0))) {
            for (std::uint32_t i = 0; i < vertCount; ++i)
                std::memcpy(&mainVertices[i], &recs[i], sizeof(*mainVertices));
            model.vertexBuffer->Unlock();
        }
        mdl::EdgeVertex* edgeVertices = nullptr;
        if (SUCCEEDED(model.vertexBuffer2->Lock(0, sizeof(*edgeVertices) * vertCount,
                                                reinterpret_cast<void**>(&edgeVertices), 0))) {
            for (std::uint32_t i = 0; i < vertCount; ++i) {
                std::memcpy(edgeVertices[i].position, recs[i].position,
                            sizeof(edgeVertices[i].position));
                edgeVertices[i].diffuse = 0xFF000000u;
            }
            model.vertexBuffer2->Unlock();
        }
    }

    file.Read(model.indexCount);
    const std::uint32_t idxCount = model.indexCount;
    file.Require(idxCount, 2);
    if (idxCount != 0) {
        if (dev == nullptr)
            return false;
        if (dev->CreateIndexBuffer(2 * idxCount, 0, static_cast<D3DFORMAT>(101), D3DPOOL_MANAGED,
                                   &model.indexBuffer, nullptr) != D3D_OK) {
            FailBox(hwnd, true, enData, "The performance of the graphics card doesn't suffice.",
                    kMsgNoPerfJp, "CreateIndexBuffer", "CreateIndexBuffer");
            return false;
        }
        std::int32_t*& idx = model.indices;
        idx = AllocateArray<std::int32_t>(idxCount);
        std::uint16_t* gpuIndices = nullptr;
        if (model.indexBuffer->Lock(0, 0, reinterpret_cast<void**>(&gpuIndices), 0) != D3D_OK) {
            FailBox(hwnd, true, enData, "The performance of the graphics card doesn't suffice.",
                    kMsgNoPerfJp, "pIndBuf->Lock", "pIndBuf->Lock");
            return false;
        }
        for (std::uint32_t j = 0; j < idxCount; ++j) {
            std::uint16_t index = 0;
            file.ReadBytes(&index, 2);
            idx[j] = index;
            gpuIndices[j] = index;
        }
        model.indexBuffer->Unlock();
    }

    file.Read(model.materialCount);
    const std::uint32_t matCount = model.materialCount;
    if (matCount != 0) {
        mdl::ModelMaterialRecord*& materials = model.materials;
        materials = AllocateArray<mdl::ModelMaterialRecord>(matCount);
        for (std::uint32_t i = 0; i < matCount; ++i) {
            mdl::ModelMaterialRecord& mat = materials[i];
            file.Read(mat.diffuse);
            std::memcpy(mat.diffuseMirror, mat.diffuse, sizeof(mat.diffuseMirror));
            file.Read(mat.specularPower);
            file.Read(mat.specular);
            file.Read(mat.ambient);
            file.Read(mat.toonReference);
            std::uint8_t sphereFlag = 0;
            file.ReadBytes(&sphereFlag, 1);
            mat.doubleSided = sphereFlag ? 1 : 0;
            file.Read(mat.faceVertexCount);
            char texture[21]{};
            file.ReadBytes(texture, 20);
            if (!texture[0])
                continue;

            char* sphere = strchr(texture, '*');
            if (sphere)
                *sphere++ = '\0';
            LoadMaterialTexture(renderer, model.modelDirectory, texture, mat.texturePath);
            if (sphere &&
                !LoadMaterialTexture(renderer, model.modelDirectory, sphere, mat.spherePath))
                mat.spherePath[0] = L'\0';
        }
    }

    file.ReadBytes(&model.boneCount, 2);
    const std::uint32_t boneCount = model.boneCount;
    model_load::AllocateBones(model);
    auto* bones = model.boneTable;
    std::uint8_t centerSeen = 0;
    for (std::uint32_t i = 0; i < boneCount; ++i) {
        mikudancestudio::mdl::BoneRecord* bone = &bones[i];
        file.Read(bone->name);
        if (!std::memcmp(bone->name, kNameCenter2Jp, 9)) {
            model.centerBone = static_cast<std::int32_t>(i);
            centerSeen = 1;
        }
        if (!std::memcmp(bone->name, kNameCenterJp, 9) && !centerSeen)
            model.centerBone = static_cast<std::int32_t>(i);
        std::int16_t parent = 0;
        file.ReadBytes(&parent, 2);
        bone->parent = parent;
        std::int16_t tail = 0;
        file.ReadBytes(&tail, 2);
        bone->tailBone = tail;
        file.ReadBytes(&bone->type, 1);
        std::int16_t tailIdx = 0;
        file.ReadBytes(&tailIdx, 2);
        bone->tailIdx = tailIdx;
        file.Read(bone->position);
        bone->rotQuat[3] = 1.0f;
        bone->rotQuat2[3] = 1.0f;
        for (int f = 0; f < 16; ++f)
            bone->matWorld[f] = (f % 5 == 0) ? 1.0f : 0.0f;
        bone->slotIndex = -1;
        bone->rigidIdx = -296;
        bone->flags |= mikudancestudio::mdl::kBoneFlagVisible;
    }

    file.ReadBytes(&model.ikChainCount, 2);
    const std::uint32_t ikCount = model.ikChainCount;
    if (ikCount > 0) {
        model.ikChains = AllocateArray<mdl::IkChain>(ikCount);
        for (std::uint32_t i = 0; i < ikCount; ++i) {
            mdl::IkChain& ik = model.ikChains[i];
            file.ReadBytes(&ik.boneIndex, 2);
            file.ReadBytes(&ik.targetBone, 2);
            file.ReadBytes(&ik.linkCount, 1);
            file.ReadBytes(&ik.iterations, 2);
            file.ReadBytes(&ik.maxAngle, 4);
            ik.enabled = 1;
            const std::uint8_t len = ik.linkCount;
            ik.links = AllocateUninitialized<std::uint16_t>(len);
            for (std::uint8_t k = 0; k < len; ++k)
                file.Read(ik.links[k]);
        }
    }

    for (std::uint32_t i = 0; i < boneCount; ++i) {
        auto& bone = bones[i];
        const bool parentUpdated = bone.parent >= 0 && bones[bone.parent].recomputeAfterIk;
        const bool inherits = bone.type == mdl::BoneType::RotateGrant ||
                              (model.physicsMode == 2 && (bone.flags & mdl::kBoneFlagInheritMask));
        bone.recomputeAfterIk = parentUpdated;
        if (inherits) {
            const auto source = bones[bone.tailIdx].type;
            if (source == mdl::BoneType::Ik || source == mdl::BoneType::UnderIk)
                bone.recomputeAfterIk = 1;
        }
    }
    InitBoneSortOrder(modelRecord);

    file.ReadBytes(&model.morphCount, 2);
    const std::uint32_t morphCount = model.morphCount;
    if (morphCount > 0) {
        model_load::AllocateMorphs(model);
        auto* morphs = model.morphs;
        for (std::uint32_t i = 0; i < morphCount; ++i) {
            mdl::MorphRecord& morph = morphs[i];
            file.Read(morph.name);
            file.Read(morph.offsetCount);
            file.Read(morph.panel);
            const std::uint32_t n = morph.offsetCount;
            morph.vertexEntries = AllocateArray<mdl::PmdVertexMorphEntry>(n);
            for (std::uint32_t k = 0; k < n; ++k) {
                file.ReadBytes(&morph.vertexEntries[k].vertexIndex, 4);
                file.ReadBytes(morph.vertexEntries[k].offset, 12);
            }
        }
    }
    {
        mdl::MorphRecord* morphs = model.morphs;
        if (morphs != nullptr) {
            const std::uint32_t n = morphs[0].offsetCount;
            model.morph0Count = n;
            model.morph0Table = AllocateArray<mdl::PmdVertexMorphEntry>(n);
            std::memcpy(model.morph0Table, morphs[0].vertexEntries,
                        sizeof(mdl::PmdVertexMorphEntry) * n);
            for (std::uint32_t i = 1; i < morphCount; ++i) {
                mdl::MorphRecord& morph = morphs[i];
                for (std::uint32_t k = 0; k < static_cast<std::uint32_t>(morph.offsetCount); ++k) {
                    mdl::PmdVertexMorphEntry& entry = morph.vertexEntries[k];
                    entry.vertexIndex = model.morph0Table[entry.vertexIndex].vertexIndex;
                }
            }
        }
    }

    file.Read(model.facialFrameCount);
    if (model.facialFrameCount != 0) {
        model.displayFrames = AllocateArray<mdl::FrameGroup>(model.facialFrameCount);
        for (std::uint8_t i = 0; i < model.facialFrameCount; ++i) {
            mdl::FrameGroup& frame = model.displayFrames[i];
            file.Read(frame.targetIndex);
            frame.groupIndex = 1;
            strcpy_s(frame.name, sizeof(frame.name), model.morphs[frame.targetIndex].name);
        }
    }
    file.Read(model.groupCount);
    model.groupCount += 2;
    if (model.facialFrameCount != 0)
        ++model.groupCount;
    const std::uint8_t grpCount = model.groupCount;
    mdl::DisplayGroup*& groups = model.displayGroups;
    groups = AllocateArray<mdl::DisplayGroup>(grpCount ? grpCount : 1);
    strcpy_s(groups[0].name, sizeof(groups[0].name), bones[0].name);
    strcpy_s(groups[1].name, sizeof(groups[1].name), kLblDispIkOpJp);
    strcpy_s(groups[0].nameEn, sizeof(groups[0].nameEn), bones[0].nameEn);
    strcpy_s(groups[1].nameEn, sizeof(groups[1].nameEn), "Disp/IK/OP");
    if (model.facialFrameCount != 0) {
        strcpy_s(groups[2].name, sizeof(groups[2].name), kLblFacialJp);
        strcpy_s(groups[2].nameEn, sizeof(groups[2].nameEn), "Facial");
        for (std::uint8_t i = 3; i < grpCount; ++i)
            file.Read(groups[i].name);
    } else {
        for (std::uint8_t i = 2; i < grpCount; ++i)
            file.Read(groups[i].name);
    }

    file.Read(model.displayBoneCount);
    const std::uint32_t rbGroupCount = model.displayBoneCount;
    mdl::FrameGroup*& displayBones = model.displayBones;
    displayBones = AllocateArray<mdl::FrameGroup>(rbGroupCount ? rbGroupCount : 1);
    for (std::uint32_t i = 0; i < rbGroupCount; ++i) {
        mdl::FrameGroup& rb = displayBones[i];
        file.Read(rb.targetIndex);
        file.ReadBytes(&rb.groupIndex, 1);
        ++rb.groupIndex;
        if (model.facialFrameCount != 0)
            ++rb.groupIndex;
        strcpy_s(rb.name, sizeof(rb.name), bones[rb.targetIndex].name);
    }

    std::int8_t hasEn = 0;
    const bool hasExtension = file.ReadOptional(hasEn);
    if (hasEn == 0) {
        if ((showLoadMessages & model.englishUI) != 0)
            MessageBoxA(hwnd,
                        "For this model, there is no English data.\n"
                        "\n"
                        "The model name is expressed in Japanese.\n"
                        "If Japanese Font is not installed in your PC, "
                        "the name display will become abnormal.",
                        "warning!", 0);
        strcpy_s(model.nameEn, 0x32, model.name);
        strcpy_s(model.commentEn, sizeof(model.commentEn), model.comment);
        for (std::uint32_t i = 0; i < boneCount; ++i)
            strcpy_s(bones[i].nameEn, 0x14, bones[i].name);
        mdl::MorphRecord* morphs = model.morphs;
        for (std::uint32_t i = 0; i < morphCount; ++i)
            strcpy_s(morphs[i].nameEn, sizeof(morphs[i].nameEn), morphs[i].name);
        if (model.facialFrameCount != 0)
            for (std::uint8_t i = 3; i < grpCount; ++i)
                strcpy_s(groups[i].nameEn, sizeof(groups[i].nameEn), groups[i].name);
        else
            for (std::uint8_t i = 2; i < grpCount; ++i)
                strcpy_s(groups[i].nameEn, sizeof(groups[i].nameEn), groups[i].name);
    } else {
        file.ReadBytes(model.nameEn, mdl::kPmdModelNameBytes);
        model.nameEn[19] = 0;
        file.Read(model.commentEn);
        model.commentEn[255] = 0;
        if (model.englishUI != 0 && showLoadMessages &&
            MessageBoxA(hwnd, model.commentEn, "model infomation", 0x40001u) != IDOK) {
            return false;
        }
        for (std::uint32_t i = 0; i < boneCount; ++i) {
            file.ReadBytes(&bones[i].nameEn[0], 0x14);
            bones[i].nameEn[19] = 0;
        }
        mdl::MorphRecord* morphs = model.morphs;
        for (std::uint32_t i = 1; i < morphCount; ++i) {
            file.Read(morphs[i].nameEn);
            morphs[i].nameEn[sizeof(morphs[i].nameEn) - 1] = 0;
        }
        if (model.facialFrameCount != 0)
            for (std::uint8_t i = 3; i < grpCount; ++i) {
                file.Read(groups[i].nameEn);
                groups[i].nameEn[sizeof(groups[i].nameEn) - 1] = 0;
            }
        else
            for (std::uint8_t i = 2; i < grpCount; ++i) {
                file.Read(groups[i].nameEn);
                groups[i].nameEn[sizeof(groups[i].nameEn) - 1] = 0;
            }
    }
    for (std::uint8_t i = 0; i < model.facialFrameCount; ++i) {
        mdl::FrameGroup& frame = model.displayFrames[i];
        strcpy_s(frame.nameEn, sizeof(frame.nameEn), model.morphs[frame.targetIndex].nameEn);
    }
    for (std::uint32_t i = 0; i < rbGroupCount; ++i)
        strcpy_s(displayBones[i].nameEn, sizeof(displayBones[i].nameEn),
                 bones[displayBones[i].targetIndex].nameEn);

    for (int i = 0; i < 10; ++i) {
        auto& name = model.pmdToonFileNames[i];
        if (!hasExtension || file.AtEnd()) {
            strcpy_s(name, kSharedToonNames[i]);
            continue;
        }
        file.Read(name);
        name[sizeof(name) - 1] = '\0';
        if (SharedToonSlot(name))
            continue;
        wchar_t converted[256]{};
        wchar_t path[384];
        ConvertAnsiToWide(renderer, name, converted, 256);
        if (!LoadMaterialTexture(renderer, model.modelDirectory, converted, path))
            strcpy_s(name, "toon10.bmp");
    }

    file.ReadOptional(model.rigidCount);
    const std::uint32_t rigidCount = model.rigidCount;
    {
        PhysicsScene* physScene = model.scenePtr;
        SetPhysicsMode(modelRecord, 0, nullptr, 0);
        SetPhysicsMode(modelRecord, 1, nullptr, 0);
        model.rigidTable = AllocateArray<mdl::RigidRecord>(rigidCount ? rigidCount : 1);
        auto* rigids = model.rigidTable;
        for (std::uint32_t i = 0; i < rigidCount; ++i) {
            mdl::RigidRecord& rigid = rigids[i];
            file.Read(rigid.name);
            std::int16_t boneIndex = -1;
            file.Read(boneIndex);
            rigid.boneIndex = boneIndex;
            file.Read(rigid.group);
            file.Read(rigid.noCollapse);
            file.Read(rigid.shape);
            file.Read(rigid.size);
            file.Read(rigid.position);
            file.Read(rigid.rotation);
            file.Read(rigid.mass);
            file.Read(rigid.linearDamping);
            file.Read(rigid.angularDamping);
            file.Read(rigid.restitution);
            file.Read(rigid.friction);
            file.Read(rigid.mode);
            rigid.kinematicFlag = rigid.mode == 2 ? 1 : 0;
            rigid.staticFlag = rigid.mode == 0 ? 1 : 0;

            LogPmdRigid(path, i, rigid.boneIndex, boneCount, bones);
            CreateModelRigidBody(physScene, rigid,
                                 bones[rigid.boneIndex < 0 ? 0 : rigid.boneIndex]);
        }
        if (rigidCount)
            file.Read(model.jointCount);
        else
            file.ReadOptional(model.jointCount);
        const std::uint32_t jointCount = model.jointCount;
        model.jointTable = AllocateArray<mdl::JointRecord>(jointCount ? jointCount : 1);
        auto* joints = model.jointTable;
        for (std::uint32_t i = 0; i < jointCount; ++i) {
            mdl::JointRecord& joint = joints[i];
            file.Read(joint.name);
            file.Read(joint.rigidA);
            file.Read(joint.rigidB);
            file.Read(joint.position);
            file.Read(joint.rotation);
            file.ReadBytes(&joint.limits[3], 3 * sizeof(float));
            file.ReadBytes(&joint.limits[0], 3 * sizeof(float));
            file.ReadBytes(&joint.limits[9], 3 * sizeof(float));
            file.ReadBytes(&joint.limits[6], 3 * sizeof(float));
            file.Read(joint.springs);
            CreatePhysJoint(physScene, model, joint);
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
