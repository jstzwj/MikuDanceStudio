#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>

#include "mikudancestudio/global_key_layout.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/motion_files.hpp"
#include "mikudancestudio/model.hpp"
#include "../model/selected_keys.hpp"
#include "binary_output.hpp"
#include "file_error.hpp"
#include "vmd_format.hpp"

namespace mikudancestudio {
namespace {

using binary::Write;
using mdl::SelectedSlots;
using mdl::TrackRoot;

void WriteModel(std::ostream& file, const mdl::ModelRecord& model) {
    const auto [start, bones, morphs, displays] = mdl::ModelKeySelection(model);

    Write(file, static_cast<std::uint32_t>(bones.size()));
    for (auto slot : bones) {
        const auto& key = model.boneKeys[slot];
        const auto root = TrackRoot(model.boneKeys, slot, model.boneCount, mdl::kBoneKeyCapacity);
        if (root == model.boneCount) {
            file.setstate(std::ios::failbit);
            return;
        }
        vmd::BoneFrame frame{};
        std::memcpy(frame.name, model.boneTable[root].name, sizeof frame.name);
        frame.frame = key.frame - start;
        std::memcpy(frame.position, key.position, sizeof frame.position);
        std::memcpy(frame.rotation, key.rotation, sizeof frame.rotation);

        frame.EncodeControls(key.interpolation, key.physicsDisabled != 0);
        Write(file, frame);
    }

    Write(file, static_cast<std::uint32_t>(morphs.size()));
    for (auto slot : morphs) {
        const auto& key = model.morphKeys[slot];
        const auto root =
            TrackRoot(model.morphKeys, slot, model.morphCount, mdl::kMorphKeyCapacity);
        if (root == model.morphCount) {
            file.setstate(std::ios::failbit);
            return;
        }
        vmd::MorphFrame frame{};
        std::memcpy(frame.name, model.morphs[root].name, sizeof frame.name);
        frame.frame = key.frame - start;
        frame.value = key.value;
        Write(file, frame);
    }

    Write(file, std::uint32_t{0}); // camera
    Write(file, std::uint32_t{0}); // light
    Write(file, std::uint32_t{0}); // self-shadow
    Write(file, static_cast<std::uint32_t>(displays.size()));
    for (auto slot : displays) {
        const auto& key = model.displayKeys[slot];
        Write(file, vmd::DisplayFrame{key.frame - start, key.visible != 0, model.ikChainCount});
        for (std::uint32_t i = 0; i < model.ikChainCount; ++i) {
            const auto& bone = model.boneTable[model.ikChains[i].boneIndex];
            file.write(bone.name, 20);
            Write(file, static_cast<std::uint8_t>(mdl::IkStates(key)[i] != 0));
        }
    }
}

template <class Frame, class Key>
void WriteSceneTrack(std::ostream& file, const Key* keys, const mdl::KeySlots& slots,
                     std::uint32_t start) {
    Write(file, static_cast<std::uint32_t>(slots.size()));
    for (const auto slot : slots)
        Write(file, Frame::FromKey(keys[slot], start));
}

void WriteSceneMotion(std::ostream& file, MMDApp& app) {
    // Only these three tracks contribute to the VMD time origin.
    std::uint32_t start = std::numeric_limits<std::uint32_t>::max();
    const auto cameras = SelectedSlots(app.CameraKeys(), mdl::kTimelineKeyCapacity,
                                       &mdl::CameraKey::selected, start);
    const auto lights =
        SelectedSlots(app.LightKeys(), mdl::kTimelineKeyCapacity, &mdl::LightKey::selected, start);
    const auto shadows = SelectedSlots(app.ShadowKeys(), mdl::kTimelineKeyCapacity,
                                       &mdl::SelfShadowKey::selected, start);

    Write(file, std::uint32_t{0}, std::uint32_t{0}); // bones and morphs
    WriteSceneTrack<vmd::CameraFrame>(file, app.CameraKeys(), cameras, start);
    WriteSceneTrack<vmd::LightFrame>(file, app.LightKeys(), lights, start);
    WriteSceneTrack<vmd::ShadowFrame>(file, app.ShadowKeys(), shadows, start);
    Write(file, std::uint32_t{0}); // display and IK
}
} // namespace

void SaveVmdFile(MMDApp& app, const wchar_t* path) {
    if (!path || !*path || (!app.CameraMode() && !app.SelectedModel()))
        return;

    try {
        std::ofstream file(path, std::ios::binary);
        file.exceptions(std::ios::badbit | std::ios::failbit);
        Write(file, vmd::kVersion2);
        if (app.CameraMode()) {
            const auto header = vmd::Header::CameraTarget();
            file.write(header.text, vmd::kTargetNameLength);
            WriteSceneMotion(file, app);
        } else {
            const auto& model = *app.SelectedModel();
            file.write(model.name, vmd::kTargetNameLength);
            WriteModel(file, model);
        }
        file.close();
    } catch (const std::ios_base::failure&) {
        files::ReportFileError(app.MainWindow(), app.EnglishUI(), files::Operation::Save,
                               errno ? errno : EIO);
    } catch (const std::bad_alloc&) {
        files::ReportFileError(app.MainWindow(), app.EnglishUI(), files::Operation::Save, ENOMEM);
    }
}

} // namespace mikudancestudio
