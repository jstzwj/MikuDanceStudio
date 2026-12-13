#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "mikudancestudio/bone_axis.hpp"
#include "mikudancestudio/globals.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "../model/bone_edit_history.hpp"
#include "../window/edit_history.hpp"
#include "mikudancestudio/ported_funcs.hpp"

namespace mikudancestudio {
namespace {

const char kHeader[] = "Vocaloid Pose Data file\n\n";
const char kModelFormat[] = "%s.osm;\t\t// \x90\x65\x83\x74\x83\x40\x83\x43\x83\x8b\x96\xbc\n";
const char kCountFormat[] = "%d;\t\t\t\t// \x91\x8d\x83\x7c\x81\x5b\x83\x59\x83\x7b\x81\x5b\x83"
                            "\x93\x90\x94\n\n";
const char kBoneFormat[] = "Bone%d{%.*s\n";
const char kPositionFormat[] = "  %f,%f,%f;\t\t\t\t// trans x,y,z\n";
const char kRotationFormat[] = "  %f,%f,%f,%f;\t\t// Quaternion x,y,z,w\n";

// The CRT used by MMD rounds exact halfway cases away from zero at six decimals.
double PoseValue(float value) {
    constexpr double scale = 1'000'000.0;
    return std::round(static_cast<double>(value) * scale) / scale;
}

using File = std::unique_ptr<FILE, decltype(&std::fclose)>;

File OpenPoseFile(const wchar_t* path, const wchar_t* mode) {
    FILE* file = nullptr;
    _wfopen_s(&file, path, mode);
    return File(file, std::fclose);
}

struct BonePose {
    std::string name;
    float position[3];
    float rotation[4];
};

bool ReadPose(FILE* file, std::vector<BonePose>& pose) {
    char line[256];
    // The first three lines identify the format and parent model. Matching is by bone name.
    for (int i = 0; i < 3; ++i)
        if (!std::fgets(line, sizeof line, file))
            return false;
    if (!std::fgets(line, sizeof line, file))
        return false;
    char* end;
    errno = 0;
    const long count = std::strtol(line, &end, 10);
    if (end == line || errno == ERANGE || count < 0)
        return false;
    if (!std::fgets(line, sizeof line, file) && count)
        return false;

    for (long i = 0; i < count; ++i) {
        if (!std::fgets(line, sizeof line, file))
            return false;
        const char* brace = std::strchr(line, '{');
        if (!brace)
            return false;
        BonePose bone{};
        bone.name.assign(brace + 1, std::strcspn(brace + 1, "\r\n"));
        auto& p = bone.position;
        auto& q = bone.rotation;
        if (std::fscanf(file, " %f,%f,%f;", &p[0], &p[1], &p[2]) != 3 ||
            !std::fgets(line, sizeof line, file) ||
            std::fscanf(file, " %f,%f,%f,%f;", &q[0], &q[1], &q[2], &q[3]) != 4 ||
            !std::fgets(line, sizeof line, file) || !std::fgets(line, sizeof line, file))
            return false;
        if (!std::fgets(line, sizeof line, file) && i + 1 < count)
            return false;
        pose.push_back(std::move(bone));
    }
    return true;
}

void ApplyPose(mdl::ModelRecord& model, BonePose& pose, mdl::BonePoseSnapshot& previous) {
    // Duplicate names all receive the pose. The last match owns this file record's undo slot.
    for (std::uint32_t i = 0; i < model.boneCount; ++i) {
        auto& bone = model.boneTable[i];
        if (pose.name != std::string_view(bone.name, strnlen(bone.name, sizeof bone.name)))
            continue;

        CaptureBonePose(previous, model, static_cast<int>(i));

        mdl::ConstrainBoneRotation(model, bone, pose.rotation);
        model.boneSelection[i] = 1;
        model.bonePhysicsState[i] = 1;
        std::memcpy(bone.trans, pose.position, sizeof pose.position);
        std::memcpy(bone.rotQuat, pose.rotation, sizeof pose.rotation);
    }
}
} // namespace

void SaveVpdFile(const wchar_t* path) {
    if (!g_Block || !g_Block->SelectedModel() || !path)
        return;
    const auto& model = *g_Block->SelectedModel();
    auto file = OpenPoseFile(path, L"wt");
    if (!file)
        return;

    int selected = 0;
    for (std::uint32_t i = 0; i < model.boneCount; ++i)
        selected += model.boneSelection[i] != 0;
    std::fputs(kHeader, file.get());
    std::fprintf(file.get(), kModelFormat, model.name);
    std::fprintf(file.get(), kCountFormat, selected);

    const bool physics = g_Block->PlaybackPhysicsMode() >= 2;
    int index = 0;
    for (std::uint32_t i = 0; i < model.boneCount; ++i) {
        if (!model.boneSelection[i])
            continue;
        const auto& bone = model.boneTable[i];
        const bool useBackup = physics && (bone.hasRigidBody & 1) && !bone.physicsDisabled;
        const float* p = useBackup ? bone.ikBackup : bone.trans;
        const float* q = useBackup ? bone.ikBackup + 3 : bone.rotQuat;
        std::fprintf(file.get(), kBoneFormat, index++, static_cast<int>(sizeof bone.name),
                     bone.name);
        std::fprintf(file.get(), kPositionFormat, PoseValue(p[0]), PoseValue(p[1]),
                     PoseValue(p[2]));
        std::fprintf(file.get(), kRotationFormat, PoseValue(q[0]), PoseValue(q[1]), PoseValue(q[2]),
                     PoseValue(q[3]));
        std::fputs("}\n\n", file.get());
    }
}

void LoadVpdFile(const wchar_t* path) {
    if (!g_Block || !g_Block->SelectedModel() || !path)
        return;
    auto file = OpenPoseFile(path, L"rt");
    if (!file)
        return;

    auto& model = *g_Block->SelectedModel();
    std::vector<BonePose> pose;
    mdl::BonePoseSnapshot* snapshots;
    try {
        if (!ReadPose(file.get(), pose))
            return;
        snapshots = BeginBonePoseUndo(model, static_cast<int>(pose.size()));
    } catch (const std::bad_alloc&) {
        return;
    }
    editor::EnableUndo(g_Block->state.hwnd);
    for (std::size_t i = 0; i < pose.size(); ++i)
        ApplyPose(model, pose[i], snapshots[i]);
}

} // namespace mikudancestudio
