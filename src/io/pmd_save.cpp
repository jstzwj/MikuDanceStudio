#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "binary_output.hpp"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace mikudancestudio {
namespace {
using binary::Write;
using mdl::ModelRecord;

constexpr int kNameBytes = 20;

int SaveError(const ModelRecord& model, int error) {
    const char jp[] = "\x83\x74\x83\x40\x83\x43\x83\x8b\x82\xaa\x95\xdb\x91\xb6"
                      "\x82\xc5\x82\xab\x82\xdc\x82\xb9\x82\xf1:%d";
    char message[256];
    sprintf_s(message, model.englishUI ? "Cannot save file:%d" : jp, error);
    return MessageBoxA(static_cast<HWND>(model.hwnd), message, "", MB_OK);
}

// PMD encodes the base morph with mesh indices and all later morphs with
// indices into that base. The first occurrence wins for duplicate vertices.
bool IndexMorphs(const ModelRecord& model, std::vector<int>& indices) {
    if (!model.morphs)
        return model.morphCount == 0;
    if (model.morph0Count && !model.morph0Table)
        return false;
    for (std::uint32_t i = 0; i < model.morph0Count; ++i)
        if (model.morph0Table[i].vertexIndex >= model.vertexCount)
            return false;

    if (!model.morphCount)
        return true;
    if (model.vertexCount > indices.max_size())
        return false;
    indices.assign(model.vertexCount, -1);
    for (std::uint32_t i = 0; i < model.morphCount; ++i) {
        const auto& morph = model.morphs[i];
        if (morph.offsetCount < 0 || (morph.offsetCount && !morph.vertexEntries))
            return false;
        for (int j = 0; j < morph.offsetCount; ++j) {
            const auto vertex = morph.vertexEntries[j].vertexIndex;
            if (vertex >= indices.size())
                return false;
            if (indices[vertex] < 0) {
                if (i != 0)
                    return false;
                indices[vertex] = j;
            }
        }
    }
    return true;
}

void WriteGeometry(std::ostream& file, ModelRecord& model) {
    // Saving restores the live PMD mesh to the base pose as well.
    if (model.morphs) {
        for (std::uint32_t i = 0; i < model.morph0Count; ++i) {
            const auto& entry = model.morph0Table[i];
            auto& vertex = model.rawVertices[entry.vertexIndex];
            std::memcpy(vertex.position, entry.offset, sizeof entry.offset);
        }
    }

    Write(file, model.vertexCount);
    for (std::uint32_t i = 0; i < model.vertexCount; ++i) {
        const auto& vertex = model.rawVertices[i];
        Write(file, vertex.position, vertex.normal, vertex.uv, vertex.bone, vertex.weightPercent,
              static_cast<std::uint8_t>(vertex.edgeDisabled != 0));
    }
    Write(file, model.indexCount);
    for (std::uint32_t i = 0; i < model.indexCount; ++i)
        Write(file, static_cast<std::uint16_t>(model.indices[i]));
}

void WriteMaterials(std::ostream& file, const ModelRecord& model, D3DRenderer* renderer) {
    const auto directory = std::wcslen(model.modelDirectory);
    const auto relative = [directory](const wchar_t* path) {
        return std::wcslen(path) >= directory ? path + directory : path;
    };

    Write(file, model.materialCount);
    for (std::uint32_t i = 0; i < model.materialCount; ++i) {
        const auto& mat = model.materials[i];
        Write(file, mat.diffuse, mat.specularPower, mat.specular, mat.ambient, mat.toonReference,
              static_cast<std::uint8_t>(mat.doubleSided != 0), mat.faceVertexCount);

        std::wstring texture = relative(mat.texturePath);
        if (*mat.spherePath) {
            texture += L'*';
            texture += relative(mat.spherePath);
        }
        char sjis[256]{};
        WideToSjis(renderer, sjis, texture.c_str(), sizeof sjis);
        file.write(sjis, kNameBytes);
    }
}

void WriteSkeleton(std::ostream& file, const ModelRecord& model) {
    Write(file, static_cast<std::uint16_t>(model.boneCount));
    for (std::uint32_t i = 0; i < model.boneCount; ++i) {
        const auto& bone = model.boneTable[i];
        Write(file, bone.name, static_cast<std::uint16_t>(bone.parent),
              static_cast<std::uint16_t>(bone.tailBone), bone.type,
              static_cast<std::uint16_t>(bone.tailIdx), bone.position);
    }

    Write(file, static_cast<std::uint16_t>(model.ikChainCount));
    for (std::uint32_t i = 0; i < model.ikChainCount; ++i) {
        const auto& ik = model.ikChains[i];
        Write(file, static_cast<std::uint16_t>(ik.boneIndex),
              static_cast<std::uint16_t>(ik.targetBone), ik.linkCount, ik.iterations, ik.maxAngle);
        for (int j = 0; j < ik.linkCount; ++j)
            Write(file, ik.links[j]);
    }
}

void WriteMorphs(std::ostream& file, const ModelRecord& model, const std::vector<int>& indices) {
    Write(file, static_cast<std::uint16_t>(model.morphCount));
    for (std::uint32_t i = 0; i < model.morphCount; ++i) {
        const auto& morph = model.morphs[i];
        Write(file, morph.name, morph.offsetCount, morph.panel);
        for (int j = 0; j < morph.offsetCount; ++j) {
            const auto& entry = morph.vertexEntries[j];
            const auto index =
                i == 0 ? entry.vertexIndex : static_cast<std::uint32_t>(indices[entry.vertexIndex]);
            Write(file, index, entry.offset);
        }
    }
}

void WriteDisplay(std::ostream& file, const ModelRecord& model) {
    Write(file, model.facialFrameCount);
    for (int i = 0; i < model.facialFrameCount; ++i)
        Write(file, model.displayFrames[i].targetIndex);

    // The file omits built-in groups and numbers the custom groups from one.
    const int first = model.facialFrameCount ? 3 : 2;
    Write(file, static_cast<std::uint8_t>(model.groupCount - first));
    for (int i = first; i < model.groupCount; ++i)
        Write(file, model.displayGroups[i].name);
    Write(file, model.displayBoneCount);
    for (std::uint32_t i = 0; i < model.displayBoneCount; ++i) {
        const auto& bone = model.displayBones[i];
        Write(file, bone.targetIndex, static_cast<std::uint8_t>(bone.groupIndex - first + 1));
    }

    constexpr std::uint8_t englishNames = 1;
    Write(file, englishNames);
    file.write(model.nameEn, kNameBytes);
    Write(file, model.commentEn);
    for (std::uint32_t i = 0; i < model.boneCount; ++i)
        Write(file, model.boneTable[i].nameEn);
    for (std::uint32_t i = 1; i < model.morphCount; ++i)
        Write(file, model.morphs[i].nameEn);
    for (int i = first; i < model.groupCount; ++i)
        Write(file, model.displayGroups[i].nameEn);
    Write(file, model.pmdToonFileNames);
}

void WritePhysics(std::ostream& file, const ModelRecord& model) {
    Write(file, model.rigidCount);
    for (std::uint32_t i = 0; i < model.rigidCount; ++i) {
        const auto& body = model.rigidTable[i];
        Write(file, body.name, static_cast<std::uint16_t>(body.boneIndex), body.group,
              body.noCollapse, body.shape, body.size, body.position, body.rotation, body.mass,
              body.linearDamping, body.angularDamping, body.restitution, body.friction, body.mode);
    }
    Write(file, model.jointCount);
    for (std::uint32_t i = 0; i < model.jointCount; ++i) {
        const auto& joint = model.jointTable[i];
        Write(file, joint.name, joint.rigidA, joint.rigidB, joint.position, joint.rotation);
        // PMD stores lower limits before upper limits for each of position and rotation.
        for (int axis : {3, 0, 9, 6})
            Write(file, joint.limits[axis], joint.limits[axis + 1], joint.limits[axis + 2]);
        Write(file, joint.springs);
    }
}
} // namespace

int SavePmdFile(mdl::ModelRecord& model, const wchar_t* path, D3DRenderer* renderer) {
    if (!path || !*path || std::wcslen(path) >= std::size(model.path))
        return SaveError(model, EINVAL);
    try {
        std::vector<int> indices;
        if ((model.vertexCount && !model.rawVertices) || !IndexMorphs(model, indices))
            return SaveError(model, EINVAL);

        std::ofstream file(path, std::ios::binary);
        if (!file)
            return SaveError(model, errno);
        file.exceptions(std::ios::badbit | std::ios::failbit);
        file.write("Pmd", 3);
        Write(file, 1.0f);
        file.write(model.name, kNameBytes);
        Write(file, model.comment);
        WriteGeometry(file, model);
        WriteMaterials(file, model, renderer);
        WriteSkeleton(file, model);
        WriteMorphs(file, model, indices);
        WriteDisplay(file, model);
        WritePhysics(file, model);
        file.close();
    } catch (const std::ios_base::failure&) {
        return SaveError(model, errno ? errno : EIO);
    } catch (const std::bad_alloc&) {
        return SaveError(model, ENOMEM);
    }
    return path == model.path ? 0 : wcscpy_s(model.path, path);
}

} // namespace mikudancestudio
