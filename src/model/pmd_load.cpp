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
#include "model_geometry.hpp"
#include "model_skeleton.hpp"
#include "model_load_storage.hpp"
#include "model_physics_load.hpp"
#include "material_texture.hpp"

namespace mikudancestudio {
using model_load::AllocateArray;
using model_load::AllocateUninitialized;
namespace {

#include "model_labels.inc"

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

void ReadPmdSkeleton(model_load::ModelFile& file, mdl::ModelRecord& model) {
    model.boneCount = file.Read<std::uint16_t>();
    if (!model.boneCount)
        throw model_load::InvalidModel{};
    file.Require(model.boneCount, 39);
    model_load::AllocateBones(model);
    for (std::uint32_t i = 0; i < model.boneCount; ++i) {
        auto& bone = model.boneTable[i];
        file.Read(bone.name);
        bone.name[sizeof bone.name - 1] = 0;
        bone.parent = file.Read<std::int16_t>();
        bone.tailBone = file.Read<std::int16_t>();
        file.Read(bone.type);
        bone.tailIdx = file.Read<std::int16_t>();
        file.Read(bone.position);
        bone.flags |= mdl::kBoneFlagVisible;
    }
    model.ikChainCount = file.Read<std::uint16_t>();
    if (model.ikChainCount) {
        file.Require(model.ikChainCount, 11);
        model.ikChains = AllocateArray<mdl::IkChain>(model.ikChainCount);
        for (std::uint32_t i = 0; i < model.ikChainCount; ++i) {
            auto& chain = model.ikChains[i];
            chain.boneIndex = file.Read<std::uint16_t>();
            chain.targetBone = file.Read<std::uint16_t>();
            if (static_cast<unsigned>(chain.boneIndex) >= model.boneCount ||
                static_cast<unsigned>(chain.targetBone) >= model.boneCount)
                throw model_load::InvalidModel{};
            file.Read(chain.linkCount);
            file.Read(chain.iterations);
            file.Read(chain.maxAngle);
            chain.enabled = 1;
            chain.links = AllocateUninitialized<std::uint16_t>(chain.linkCount);
            for (unsigned link = 0; link < chain.linkCount; ++link) {
                file.Read(chain.links[link]);
                if (chain.links[link] >= model.boneCount)
                    throw model_load::InvalidModel{};
            }
        }
    }
    model_load::FinishSkeleton(model);
}

using model_load::ModelFile;

template <std::size_t N> void ReadPmdName(ModelFile& file, char (&name)[N]) {
    file.Read(name);
    name[N - 1] = 0;
}

void ReadPmdMorphs(ModelFile& file, mdl::ModelRecord& model) {
    model.morphCount = file.Read<std::uint16_t>();
    if (!model.morphCount)
        return;
    file.Require(model.morphCount, 25);
    model_load::AllocateMorphs(model);
    for (std::uint32_t i = 0; i < model.morphCount; ++i) {
        auto& morph = model.morphs[i];
        ReadPmdName(file, morph.name);
        file.Read(morph.offsetCount);
        file.Read(morph.panel);
        file.Require(morph.offsetCount, 16);
        morph.vertexEntries = AllocateArray<mdl::PmdVertexMorphEntry>(morph.offsetCount);
        for (int k = 0; k < morph.offsetCount; ++k) {
            auto& entry = morph.vertexEntries[k];
            file.Read(entry.vertexIndex);
            file.Read(entry.offset);
            if (entry.vertexIndex >= (i == 0 ? model.vertexCount : model.morph0Count))
                throw model_load::InvalidModel{};
            if (i)
                entry.vertexIndex = model.morph0Table[entry.vertexIndex].vertexIndex;
        }
        if (i == 0) {
            model.morph0Count = morph.offsetCount;
            model.morph0Table = AllocateArray<mdl::PmdVertexMorphEntry>(model.morph0Count);
            std::copy_n(morph.vertexEntries, model.morph0Count, model.morph0Table);
        }
    }
}

void ReadPmdDisplay(ModelFile& file, mdl::ModelRecord& model) {
    file.Read(model.facialFrameCount);
    if (model.facialFrameCount) {
        model.displayFrames = AllocateArray<mdl::FrameGroup>(model.facialFrameCount);
        for (unsigned i = 0; i < model.facialFrameCount; ++i) {
            auto& row = model.displayFrames[i];
            file.Read(row.targetIndex);
            if (row.targetIndex >= model.morphCount)
                throw model_load::InvalidModel{};
            row.groupIndex = 1;
            strcpy_s(row.name, model.morphs[row.targetIndex].name);
        }
    }
    const unsigned firstGroup = model.facialFrameCount ? 3 : 2;
    const unsigned count = firstGroup + file.Read<std::uint8_t>();
    if (count > UINT8_MAX)
        throw model_load::InvalidModel{};
    model.groupCount = static_cast<std::uint8_t>(count);
    auto* groups = model.displayGroups = AllocateArray<mdl::DisplayGroup>(count);
    strcpy_s(groups[0].name, model.boneTable[0].name);
    strcpy_s(groups[1].name, kLblDispIkOpJp);
    strcpy_s(groups[0].nameEn, model.boneTable[0].nameEn);
    strcpy_s(groups[1].nameEn, "Disp/IK/OP");
    if (model.facialFrameCount) {
        strcpy_s(groups[2].name, kLblFacialJp);
        strcpy_s(groups[2].nameEn, "Facial");
    }
    for (unsigned i = firstGroup; i < count; ++i)
        ReadPmdName(file, groups[i].name);
    file.Read(model.displayBoneCount);
    file.Require(model.displayBoneCount, 3);
    model.displayBones =
        AllocateArray<mdl::FrameGroup>(model.displayBoneCount ? model.displayBoneCount : 1);
    for (std::uint32_t i = 0; i < model.displayBoneCount; ++i) {
        auto& row = model.displayBones[i];
        file.Read(row.targetIndex);
        row.groupIndex = static_cast<std::uint16_t>(file.Read<std::uint8_t>() + firstGroup - 1);
        if (row.targetIndex >= model.boneCount || row.groupIndex >= count)
            throw model_load::InvalidModel{};
        strcpy_s(row.name, model.boneTable[row.targetIndex].name);
    }
}

bool ReadPmdEnglish(ModelFile& file, mdl::ModelRecord& model, std::uint8_t showLoadMessages) {
    const HWND hwnd = static_cast<HWND>(model.hwnd);
    std::uint8_t hasEnglish = 0;
    file.ReadOptional(hasEnglish);
    const unsigned firstGroup = model.facialFrameCount ? 3 : 2;
    if (!hasEnglish) {
        if ((showLoadMessages & model.englishUI) != 0)
            MessageBoxA(hwnd,
                        "For this model, there is no English data.\n"
                        "\n"
                        "The model name is expressed in Japanese.\n"
                        "If Japanese Font is not installed in your PC, "
                        "the name display will become abnormal.",
                        "warning!", 0);

        strcpy_s(model.nameEn, model.name);
        strcpy_s(model.commentEn, model.comment);
        for (std::uint32_t i = 0; i < model.boneCount; ++i)
            strcpy_s(model.boneTable[i].nameEn, model.boneTable[i].name);
        for (std::uint32_t i = 0; i < model.morphCount; ++i)
            strcpy_s(model.morphs[i].nameEn, model.morphs[i].name);
        for (unsigned i = firstGroup; i < model.groupCount; ++i)
            strcpy_s(model.displayGroups[i].nameEn, model.displayGroups[i].name);
    } else {
        file.ReadBytes(model.nameEn, mdl::kPmdModelNameBytes);
        model.nameEn[mdl::kPmdModelNameBytes - 1] = 0;
        ReadPmdName(file, model.commentEn);
        if (model.englishUI && showLoadMessages &&
            MessageBoxA(hwnd, model.commentEn, "model infomation", MB_TOPMOST | MB_OKCANCEL) !=
                IDOK)
            return false;
        for (std::uint32_t i = 0; i < model.boneCount; ++i)
            ReadPmdName(file, model.boneTable[i].nameEn);
        for (std::uint32_t i = 1; i < model.morphCount; ++i)
            ReadPmdName(file, model.morphs[i].nameEn);
        for (unsigned i = firstGroup; i < model.groupCount; ++i)
            ReadPmdName(file, model.displayGroups[i].nameEn);
    }
    for (unsigned i = 0; i < model.facialFrameCount; ++i) {
        auto& row = model.displayFrames[i];
        strcpy_s(row.nameEn, model.morphs[row.targetIndex].nameEn);
    }
    for (std::uint32_t i = 0; i < model.displayBoneCount; ++i) {
        auto& row = model.displayBones[i];
        strcpy_s(row.nameEn, model.boneTable[row.targetIndex].nameEn);
    }
    return true;
}

void ReadPmdToon(ModelFile& file, mdl::ModelRecord& model, D3DRenderer* renderer) {
    for (int i = 0; i < 10; ++i) {
        auto& name = model.pmdToonFileNames[i];
        if (file.AtEnd()) {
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
}

void ReadPmdPhysics(ModelFile& file, mdl::ModelRecord& model, const wchar_t* path) {
    file.ReadOptional(model.rigidCount);
    file.Require(model.rigidCount, 83);
    model_load::BeginRigidBodies(model);
    for (std::uint32_t i = 0; i < model.rigidCount; ++i) {
        auto& rigid = model.rigidTable[i];
        ReadPmdName(file, rigid.name);
        rigid.boneIndex = file.Read<std::int16_t>();
        LogPmdRigid(path, i, rigid.boneIndex, model.boneCount, model.boneTable);
        model_load::ReadRigidBody(file, model, rigid, model_load::RigidSpace::bone);
    }
    if (model.rigidCount)
        file.Read(model.jointCount);
    else
        file.ReadOptional(model.jointCount);
    file.Require(model.jointCount, 124);
    model_load::AllocateJoints(model);
    for (std::uint32_t i = 0; i < model.jointCount; ++i) {
        auto& joint = model.jointTable[i];
        ReadPmdName(file, joint.name);
        file.Read(joint.rigidA);
        file.Read(joint.rigidB);
        model_load::ReadJoint(file, model, joint);
    }
}

} // namespace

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
    model.comment[sizeof model.comment - 1] = 0;
    if (!enData && showLoadMessages &&
        MessageBoxA(hwnd, model.comment, kTitleModelInfoJp, 0x40001u) != IDOK) {
        return false;
    }

    file.Read(model.vertexCount);
    const auto vertCount = model.vertexCount;
    if (vertCount) {
        constexpr auto vertexBytes = offsetof(mdl::PmdVertex, edgeDisabled) + 1;
        file.Require(vertCount, vertexBytes);
        if (!model_load::CreateVertexBuffers(model, renderer->device, 0))
            return false;
        model.rawVertices = AllocateArray<mdl::PmdVertex>(vertCount);
        auto* recs = model.rawVertices;
        for (std::uint32_t i = 0; i < vertCount; ++i)
            file.ReadBytes(&recs[i], vertexBytes);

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

    if (!model_load::ReadIndices(file, model, renderer->device, 2))
        return false;
    auto remaining = model.indexCount;
    file.Read(model.materialCount);
    const std::uint32_t matCount = model.materialCount;
    file.Require(matCount, 70);
    if (matCount != 0) {
        mdl::ModelMaterialRecord*& materials = model.materials;
        materials = AllocateArray<mdl::ModelMaterialRecord>(matCount);
        for (std::uint32_t i = 0; i < matCount; ++i) {
            mdl::ModelMaterialRecord& mat = materials[i];
            model_load::ReadMaterialColors(file, mat, model_load::MaterialFormat::pmd);
            file.Read(mat.toonReference);
            std::uint8_t sphereFlag = 0;
            file.ReadBytes(&sphereFlag, 1);
            mat.doubleSided = sphereFlag ? 1 : 0;
            model_load::ReadMaterialFaces(file, mat, remaining);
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

    ReadPmdSkeleton(file, model);
    ReadPmdMorphs(file, model);
    ReadPmdDisplay(file, model);
    if (!ReadPmdEnglish(file, model, showLoadMessages))
        return false;
    ReadPmdToon(file, model, renderer);
    ReadPmdPhysics(file, model, path);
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
