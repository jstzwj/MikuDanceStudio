#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <new>
#include <vector>

#include "mikudancestudio/clipboard_layout.hpp"
#include "mikudancestudio/globals.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "../model/selected_keys.hpp"
#include "../window/edit_history.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "vmd_format.hpp"

namespace mikudancestudio {
namespace {

const char kJpTitleMotionLoad[] = "\x83\x82\x81\x5b\x83\x56\x83\x87\x83\x93\x83\x66\x81\x5b\x83\x5e"
                                  "\x93\xc7\x8d\x9e";
const char kJpNotVmd[] = "\x82\xb1\x82\xcc\x83\x74\x83\x40\x83\x43\x83\x8b\x82\xcd\x20Vocaloid "
                         "Motion Data file \x82\xc5\x82\xcd\x82\xa0\x82\xe8\x82\xdc\x82\xb9"
                         "\x82\xf1";
const char kJpCannotOpen[] = "\x83\x74\x83\x40\x83\x43\x83\x8b\x82\xaa\x93\xc7\x82\xdd\x8d\x9e"
                             "\x82\xdf\x82\xdc\x82\xb9\x82\xf1:%d";
const char kJpNoCamLight[] = "\x82\xb1\x82\xcc\x83\x82\x81\x5b\x83\x56\x83\x87\x83\x93\x83\x66"
                             "\x81\x5b\x83\x5e\x82\xc9\x82\xcd\x83\x4a\x83\x81\x83\x89\x81\x45"
                             "\x8f\xc6\x96\xbe\x82\xcc\x83\x66\x81\x5b\x83\x5e\x82\xcd\x82\xa0"
                             "\x82\xe8\x82\xdc\x82\xb9\x82\xf1";
const char kJpIsCamLight[] = "\x82\xb1\x82\xcc\x83\x82\x81\x5b\x83\x56\x83\x87\x83\x93\x83\x66"
                             "\x81\x5b\x83\x5e\x82\xcd\x83\x4a\x83\x81\x83\x89\x81\x45\x8f\xc6"
                             "\x96\xbe\x97p\x82\xcc\x83\x66\x81\x5b\x83\x5e\x82\xc5\x82\xb7\n\n"
                             "\x83\x4a\x83\x81\x83\x89\x95\xd2\x8f\x57\x83\x82\x81\x5b\x83\x68"
                             "\x82\xc5\x93\xc7\x82\xdd\x8d\x9e\x82\xf1\x82\xc5\x89\xba\x82\xb3"
                             "\x82\xa2";
const char kJpNoCamLightShadow[] =
    "\x82\xb1\x82\xcc\x83\x82\x81\x5b\x83\x56\x83\x87\x83\x93\x83\x66"
    "\x81\x5b\x83\x5e\x82\xc9\x82\xcd\x81\x41\x83\x4a\x83\x81\x83\x89"
    "\x81\x45\x8f\xc6\x96\xbe\x81\x45\x83\x5a\x83\x8b\x83\x74\x89\x65"
    "\x82\xcc\x83\x66\x81\x5b\x83\x5e\x82\xcd\x8a\xdc\x82\xdc\x82\xea"
    "\x82\xdc\x82\xb9\x82\xf1";
const char kJpModelMismatch[] = "\x82\xb1\x82\xcc\x83\x74\x83\x40\x83\x43\x83\x8b\x82\xcd\x20%s\x97"
                                "p\x82\xcc\x83\x82\x81\x5b\x83\x56\x83\x87\x83\x93\x83\x66\x81\x5b"
                                "\x83\x5e\x82\xc5\x82\xb7\n\x93\xaf\x82\xb6\x83\x7b\x81\x5b\x83\x93"
                                "\x96\xbc\x82\xcc\x83\x82\x81\x5b\x83\x56\x83\x87\x83\x93\x82\xcc"
                                "\x82\xdd\x82\xf0\x8e\xe6\x82\xe8\x8d\x9e\x82\xde\x8e\x96\x82\xc9"
                                "\x82\xc8\x82\xe8\x82\xdc\x82\xb7\n\x91\xb1\x8d\x73\x82\xb5\x82\xdc"
                                "\x82\xb7\x82\xa9\x81\x48";

class MotionReader {
public:
    explicit MotionReader(const wchar_t* path) : file(path, std::ios::binary | std::ios::ate) {
        if (file) {
            const std::streamoff length = file.tellg();
            if (length < 0) {
                file.setstate(std::ios::failbit);
                return;
            }
            remaining = static_cast<std::uint64_t>(length);
            file.seekg(0);
        }
    }

    bool IsOpen() const { return file.good(); }
    bool AtEnd() const { return remaining == 0; }

    bool ReadBytes(void* data, std::size_t bytes) {
        if (bytes > remaining || !file.read(static_cast<char*>(data), bytes))
            return false;
        remaining -= bytes;
        return true;
    }

    template <class T> bool Read(T& value) { return ReadBytes(&value, sizeof value); }

    template <class T> bool ReadArray(std::vector<T>& records, std::uint32_t count) {
        if (count > remaining / sizeof(T) || count > records.max_size())
            return false;
        records.resize(count);
        return count == 0 || ReadBytes(records.data(), count * sizeof(T));
    }

    template <class T> bool ReadTrack(std::vector<T>& records) {
        std::uint32_t count;
        return Read(count) && ReadArray(records, count);
    }

    template <class T> bool SkipTrack() {
        std::uint32_t count;
        if (!Read(count) || count > remaining / sizeof(T))
            return false;
        const auto bytes = static_cast<std::uint64_t>(count) * sizeof(T);
        remaining -= bytes;
        return static_cast<bool>(file.seekg(bytes, std::ios::cur));
    }

private:
    std::ifstream file;
    std::uint64_t remaining = 0;
};

bool ReadCameras(MotionReader& file, bool legacy, std::vector<vmd::CameraFrame>& cameras) {
    if (!legacy)
        return file.ReadTrack(cameras);

    std::vector<vmd::CameraFrameV1> frames;
    if (!file.ReadTrack(frames))
        return false;
    cameras.resize(frames.size());
    for (std::size_t i = 0; i < frames.size(); ++i) {
        auto& camera = cameras[i];
        camera.pose = frames[i].pose;
        camera.fov = 45;
        camera.perspective = 0;
        for (auto& curve : camera.interpolation)
            std::memcpy(curve, frames[i].interpolation, sizeof curve);
    }
    return true;
}

void LoadCameraAndLight(MMDApp& app, MotionReader& file, bool legacy) {
    if (!file.SkipTrack<vmd::BoneFrame>() || !file.SkipTrack<vmd::MorphFrame>())
        return;
    if (file.AtEnd()) {
        MessageBoxA(app.state.hwnd,
                    app.EnglishUI() ? "This motion data has not camera/light data !!"
                                    : kJpNoCamLight,
                    app.EnglishUI() ? "load motion data" : kJpTitleMotionLoad, MB_OK);
        return;
    }

    std::vector<vmd::CameraFrame> cameras;
    std::vector<vmd::LightFrame> lights;
    std::vector<vmd::ShadowFrame> shadows;
    if (!ReadCameras(file, legacy, cameras) || (!file.AtEnd() && !file.ReadTrack(lights)) ||
        (!legacy && !file.AtEnd() && !file.ReadTrack(shadows)))
        return;

    for (const auto& frame : cameras) {
        mdl::CameraClipboardRecord key{};
        key.frame = frame.pose.frame;
        key.parentModel = -1;
        key.distance = frame.pose.distance;
        std::memcpy(key.eye, frame.pose.eye, sizeof key.eye);
        std::memcpy(key.target, frame.pose.target, sizeof key.target);
        for (int channel = 0; channel < 6; ++channel)
            for (int point = 0; point < 4; ++point)
                key.interpolation[6 * vmd::kCameraControlOrder[point] + channel] =
                    frame.interpolation[channel][point];
        key.fov = frame.fov;
        key.perspective = frame.perspective != 0;
        if (!RegisterCameraKey(&app, key))
            break;
    }
    for (const auto& frame : lights) {
        mdl::LightClipboardRecord key{};
        key.frame = frame.frame;
        std::memcpy(key.color, frame.color, sizeof key.color);
        std::memcpy(key.direction, frame.direction, sizeof key.direction);
        if (!RegisterLightKey(&app, key))
            break;
    }
    for (const auto& frame : shadows) {
        mdl::ShadowClipboardRecord key{};
        key.frame = frame.frame;
        key.mode = frame.mode;
        key.distance = frame.distance;
        if (!RegisterSelfShadowKey(&app, key))
            break;
    }
    PanelPaint(&app);
    SelectionReeval(&app);
    ReloadModels(&app);
    RefreshLightPanel(&app);
    RefreshSelfShadowPanel(&app);
    ApplyGravityTrack(&app);
}

struct DisplayKey {
    vmd::DisplayFrame frame;
    std::vector<mdl::IkClipboardState> states;
};

bool ReadDisplays(MotionReader& file, std::vector<DisplayKey>& displays, bool& present) {
    // The model importer consumes only the three counts here, even for mixed files.
    std::uint32_t count;
    for (int i = 0; i < 3; ++i) {
        if (file.AtEnd())
            return true;
        if (!file.Read(count))
            return false;
    }
    if (file.AtEnd())
        return true;
    if (!file.Read(count))
        return false;
    present = true;
    for (std::uint32_t i = 0; i < count; ++i) {
        DisplayKey key;
        if (!file.Read(key.frame))
            return false;
        if (key.frame.ikCount > 10000)
            break;
        if (!file.ReadArray(key.states, key.frame.ikCount))
            return false;
        for (auto& state : key.states)
            state.enabled = state.enabled != 0;
        displays.push_back(std::move(key));
    }
    return true;
}

void CopyTrackName(char (&name)[30], const char (&field)[15]) {
    std::memcpy(name, field, sizeof field);
    name[sizeof name - 1] = '\0';
    name[std::strcspn(name, "\n")] = '\0';
}

int LoadModelMotion(MMDApp& app, mdl::ModelRecord& model, MotionReader& file,
                    const char (&target)[30]) {
    std::vector<vmd::BoneFrame> bones;
    std::vector<vmd::MorphFrame> morphs;
    std::vector<DisplayKey> displays;
    bool hasDisplayTrack = false;
    if (!file.ReadTrack(bones) || !file.ReadTrack(morphs) ||
        !ReadDisplays(file, displays, hasDisplayTrack))
        return 0;

    const int offset = app.CurrentFrame();
    BeginBoneKeyInsertionUndo(model, offset, bones.size());
    mdl::ClearModelKeySelection(model);
    editor::EnableUndo(app.state.hwnd);

    ResetBoneKeyCursor(&model);
    for (const auto& frame : bones) {
        mdl::BoneClipboardRecord key{};
        // MMD reuses the header buffer for model and bone names. A full bone
        // field inherits the suffix at byte 15. Morph names start with a clean buffer.
        std::memcpy(key.name, target, sizeof key.name);
        CopyTrackName(key.name, frame.name);
        key.frame = frame.frame;
        std::memcpy(key.position, frame.position, sizeof key.position);
        std::memcpy(key.rotation, frame.rotation, sizeof key.rotation);
        key.physicsDisabled = frame.PhysicsDisabled();
        for (int channel = 0; channel < 4; ++channel)
            for (int point = 0; point < 4; ++point)
                key.interpolation[4 * point + channel] = frame.interpolation[channel][4 * point];
        if (!RegisterBoneKey(&model, key, offset, 0))
            break;
    }

    ResetMorphKeyCursor(&model);
    for (const auto& frame : morphs) {
        mdl::MorphClipboardRecord key{};
        CopyTrackName(key.name, frame.name);
        key.frame = frame.frame;
        key.value = std::isfinite(frame.value) ? frame.value : 0.f;
        if (!RegisterMorphKeyFromRecord(&model, key, offset))
            break;
    }
    app.LastRegisteredFrame() = std::max(app.LastRegisteredFrame(), model.maxFrame);

    if (hasDisplayTrack) {
        ResetDisplayKeyCursor(&model);
        for (const auto& key : displays) {
            if (!RegisterDisplayKeyFromRecord(
                    &model, static_cast<int>(key.frame.frame), key.frame.visible != 0,
                    static_cast<int>(key.states.size()), key.states.data(), 0, nullptr, offset))
                break;
        }
        app.LastRegisteredFrame() = std::max(app.LastRegisteredFrame(), model.maxFrame);
    }
    PanelPaint(&app);
    SelectionReeval(&app);
    return SeekModelFrame(model, offset, app.PlaybackPhysicsMode());
}

bool ConfirmTarget(MMDApp& app, const char* target, bool legacy) {
    const bool english = app.EnglishUI() != 0;
    const char* title = english ? "load motion data" : kJpTitleMotionLoad;
    const bool camera = std::strcmp(target, vmd::kCameraLightName) == 0;
    if (app.CameraMode()) {
        if (legacy || camera)
            return true;
        MessageBoxA(app.state.hwnd,
                    english ? "This motion file has not cammera,light,shadow data."
                            : kJpNoCamLightShadow,
                    title, MB_OK);
        return false;
    }
    if (!app.SelectedModel())
        return false;
    if (std::strcmp(target, app.SelectedModel()->name) == 0)
        return true;
    if (camera) {
        MessageBoxA(app.state.hwnd,
                    english ? "This motion data if camera/light data !!" : kJpIsCamLight, title,
                    MB_OK);
        return false;
    }
    char message[256];
    sprintf_s(message,
              english ? "This motion file is the data for '%s'.\n"
                        "You can regist the motion only same bone name.\n"
                        "Are you OK?"
                      : kJpModelMismatch,
              target);
    return MessageBoxA(app.state.hwnd, message, title, MB_OKCANCEL) == IDOK;
}
} // namespace

int LoadVmdMotion(MMDApp* app, const wchar_t* path) {
    if (!app || !path)
        return 0;
    MotionReader file(path);
    if (!file.IsOpen()) {
        char message[256];
        sprintf_s(message, app->EnglishUI() ? "Cannot open file:%d" : kJpCannotOpen, errno);
        MessageBoxA(app->state.hwnd, message, "", MB_OK);
        return 0;
    }

    char header[30]{};
    if (!file.Read(header))
        return 0;
    const bool legacy = std::strncmp(header, vmd::kVersion1, sizeof header) == 0;
    if (!legacy && std::strncmp(header, vmd::kVersion2, sizeof header) != 0) {
        MessageBoxA(app->state.hwnd,
                    app->EnglishUI() ? "This is not Vocaloid Motion Data file !!" : kJpNotVmd,
                    app->EnglishUI() ? "load motion file" : kJpTitleMotionLoad, MB_OK);
        return 0;
    }

    if (!file.ReadBytes(header, legacy ? 10 : 20) || !ConfirmTarget(*app, header, legacy))
        return 0;
    try {
        if (!app->CameraMode())
            return LoadModelMotion(*app, *app->SelectedModel(), file, header);
        LoadCameraAndLight(*app, file, legacy);
    } catch (const std::bad_alloc&) {
        return 0;
    }
    return 0;
}

void LoadVmdFile(const wchar_t* path) {
    LoadVmdMotion(g_Block, path);
}

} // namespace mikudancestudio
