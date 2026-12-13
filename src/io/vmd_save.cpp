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
#include "mikudancestudio/globals.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "../model/selected_keys.hpp"
#include "vmd_format.hpp"

namespace mikudancestudio {
namespace {

const char kJpCannotSave[] = "\x83\x74\x83\x40\x83\x43\x83\x8b\x82\xaa\x95\xdb\x91\xb6\x82\xc5\x82"
                             "\xab\x82\xdc\x82\xb9\x82\xf1:%d";

template <class T> void Write(std::ostream& file, const T& value) {
    file.write(reinterpret_cast<const char*>(&value), sizeof value);
}

using mdl::SelectedSlots;
using mdl::TrackRoot;

void WriteModel(std::ostream& file, const mdl::ModelRecord& model) {
    const auto [start, bones, morphs, displays] = mdl::ModelKeySelection(model);

    file.write(model.name, 20);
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

        // Each row is shifted by one byte. MMD fills the trailing copies with the
        // low bytes of position.x, even when those bytes are nonzero.
        std::uint8_t controls[19];
        std::memcpy(controls, key.interpolation, sizeof key.interpolation);
        std::memcpy(controls + sizeof key.interpolation, key.position, 3);
        for (int channel = 0; channel < 4; ++channel)
            std::memcpy(frame.interpolation[channel], controls + channel, sizeof key.interpolation);
        frame.SetPhysicsDisabled(key.physicsDisabled != 0);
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

void WriteCameraAndLight(std::ostream& file, MMDApp& app) {
    std::uint32_t start = std::numeric_limits<std::uint32_t>::max();
    const auto cameras = SelectedSlots(app.CameraKeys(), mdl::kTimelineKeyCapacity,
                                       &mdl::CameraKey::selected, start);
    const auto lights =
        SelectedSlots(app.LightKeys(), mdl::kTimelineKeyCapacity, &mdl::LightKey::selected, start);
    const auto shadows = SelectedSlots(app.ShadowKeys(), mdl::kTimelineKeyCapacity,
                                       &mdl::SelfShadowKey::selected, start);

    // The camera name overwrites the opening bytes of MMD's version string.
    char name[20];
    std::memcpy(name, vmd::kVersion2, sizeof name);
    std::memcpy(name, vmd::kCameraLightName, sizeof vmd::kCameraLightName);
    Write(file, name);
    Write(file, std::uint32_t{0}); // bones
    Write(file, std::uint32_t{0}); // morphs
    Write(file, static_cast<std::uint32_t>(cameras.size()));
    for (auto slot : cameras) {
        const auto& key = app.CameraKeys()[slot];
        vmd::CameraFrame frame{};
        frame.pose.frame = key.frame - start;
        frame.pose.distance = key.distance;
        std::memcpy(frame.pose.eye, key.eye, sizeof key.eye);
        std::memcpy(frame.pose.target, key.target, sizeof key.target);
        for (int channel = 0; channel < 6; ++channel)
            for (int point = 0; point < 4; ++point)
                frame.interpolation[channel][point] =
                    key.interpolation[vmd::kCameraControlOrder[point]][channel];
        frame.fov = key.fov;
        frame.perspective = key.perspective != 0;
        Write(file, frame);
    }

    Write(file, static_cast<std::uint32_t>(lights.size()));
    for (auto slot : lights) {
        const auto& key = app.LightKeys()[slot];
        vmd::LightFrame frame{};
        frame.frame = key.frame - start;
        std::memcpy(frame.color, key.color, sizeof key.color);
        std::memcpy(frame.direction, key.direction, sizeof key.direction);
        Write(file, frame);
    }

    Write(file, static_cast<std::uint32_t>(shadows.size()));
    for (auto slot : shadows) {
        const auto& key = app.ShadowKeys()[slot];
        Write(file, vmd::ShadowFrame{key.frame - start, key.mode, key.distance});
    }
    Write(file, std::uint32_t{0}); // display and IK
}
} // namespace

void SaveVmdFile(const wchar_t* path) {
    if (!g_Block || !path)
        return;
    auto& app = *g_Block;
    if (!app.CameraMode() && !app.SelectedModel())
        return;

    std::ofstream file(path, std::ios::binary);
    if (file) {
        Write(file, vmd::kVersion2);
        if (app.CameraMode())
            WriteCameraAndLight(file, app);
        else
            WriteModel(file, *app.SelectedModel());
        file.close();
        if (file)
            return;
    }
    char message[256];
    sprintf_s(message, app.EnglishUI() ? "Cannot save file:%d" : kJpCannotSave, errno);
    MessageBoxA(app.state.hwnd, message, "", MB_OK);
}

} // namespace mikudancestudio
