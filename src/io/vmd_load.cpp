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
#include <optional>
#include <type_traits>
#include <vector>

#include "mikudancestudio/clipboard_layout.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/motion_files.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "../model/selected_keys.hpp"
#include "../window/edit_history.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "vmd_format.hpp"

#include "file_error.hpp"

namespace mikudancestudio {
namespace {

const char kJpTitleMotionLoad[] = "\x83\x82\x81\x5b\x83\x56\x83\x87\x83\x93\x83\x66\x81\x5b\x83\x5e"
                                  "\x93\xc7\x8d\x9e";
const char kJpNotVmd[] = "\x82\xb1\x82\xcc\x83\x74\x83\x40\x83\x43\x83\x8b\x82\xcd\x20Vocaloid "
                         "Motion Data file \x82\xc5\x82\xcd\x82\xa0\x82\xe8\x82\xdc\x82\xb9"
                         "\x82\xf1";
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

template <class Frame, class Register>
void RegisterTrack(MMDApp& app, const std::vector<Frame>& frames, Register registerKey) {
    // A full track stops accepting records, including later overwrites.
    // The next track has its own capacity and still loads.
    for (const auto& frame : frames)
        if (!registerKey(&app, frame.ToKey()))
            break;
}

template <class Camera> bool LoadSceneTracks(MMDApp& app, MotionReader& file) {
    // Validate the complete input before changing the timeline. Keep V1 records
    // in their original format until the individual key is registered.
    std::vector<Camera> cameras;
    std::vector<vmd::LightFrame> lights;
    std::vector<vmd::ShadowFrame> shadows;
    if (!file.ReadTrack(cameras) || (!file.AtEnd() && !file.ReadTrack(lights)))
        return false;
    if constexpr (std::is_same_v<Camera, vmd::CameraFrame>) {
        if (!file.AtEnd() && !file.ReadTrack(shadows))
            return false;
    }

    RegisterTrack(app, cameras, RegisterCameraKey);
    RegisterTrack(app, lights, RegisterLightKey);
    RegisterTrack(app, shadows, RegisterSelfShadowKey);
    return true;
}

struct DisplayKey {
    vmd::DisplayFrame frame;
    std::vector<mdl::IkClipboardState> states;
};

struct ModelMotion {
    std::vector<vmd::BoneFrame> bones;
    std::vector<vmd::MorphFrame> morphs;
    // Only a present display track resets the display-key search cursor.
    std::optional<std::vector<DisplayKey>> displays;

    bool Read(MotionReader& file);
    void Apply(MMDApp& app, mdl::ModelRecord& model, const vmd::Header& header) const;
};

bool ModelMotion::Read(MotionReader& file) {
    if (!file.ReadTrack(bones) || !file.ReadTrack(morphs))
        return false;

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
    displays.emplace();
    for (std::uint32_t i = 0; i < count; ++i) {
        DisplayKey key;
        if (!file.Read(key.frame))
            return false;
        if (key.frame.ikCount > vmd::kMaxIkStates)
            break;
        if (!file.ReadArray(key.states, key.frame.ikCount))
            return false;
        for (auto& state : key.states)
            state.enabled = state.enabled != 0;
        displays->push_back(std::move(key));
    }
    return true;
}

void ModelMotion::Apply(MMDApp& app, mdl::ModelRecord& model, const vmd::Header& header) const {
    const int offset = app.CurrentFrame();
    BeginBoneKeyInsertionUndo(model, offset, bones.size());
    mdl::ClearModelKeySelection(model);
    editor::EnableUndo(app.MainWindow());

    ResetBoneKeyCursor(&model);
    for (const auto& frame : bones) {
        mdl::BoneClipboardRecord key{};
        header.CopyBoneName(key.name, frame.name);
        key.frame = frame.frame;
        std::memcpy(key.position, frame.position, sizeof key.position);
        std::memcpy(key.rotation, frame.rotation, sizeof key.rotation);
        key.physicsDisabled = frame.PhysicsDisabled();
        frame.DecodeControls(key.interpolation);
        if (!RegisterBoneKey(&model, key, offset, 0))
            break;
    }

    ResetMorphKeyCursor(&model);
    for (const auto& frame : morphs) {
        mdl::MorphClipboardRecord key{};
        vmd::Header::CopyName(key.name, frame.name);
        key.frame = frame.frame;
        key.value = std::isfinite(frame.value) ? frame.value : 0.f;
        if (!RegisterMorphKeyFromRecord(&model, key, offset))
            break;
    }
    app.LastRegisteredFrame() = std::max(app.LastRegisteredFrame(), model.maxFrame);

    if (displays) {
        ResetDisplayKeyCursor(&model);
        for (const auto& key : *displays) {
            if (!RegisterDisplayKeyFromRecord(
                    &model, static_cast<int>(key.frame.frame), key.frame.visible != 0,
                    static_cast<int>(key.states.size()), key.states.data(), 0, nullptr, offset))
                break;
        }
        app.LastRegisteredFrame() = std::max(app.LastRegisteredFrame(), model.maxFrame);
    }
}

bool ConfirmTarget(MMDApp& app, const char* target, bool legacy) {
    const bool english = app.EnglishUI() != 0;
    const char* title = english ? "load motion data" : kJpTitleMotionLoad;
    const bool camera = std::strcmp(target, vmd::kCameraLightName) == 0;
    if (app.CameraMode()) {
        if (legacy || camera)
            return true;
        MessageBoxA(app.MainWindow(),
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
        MessageBoxA(app.MainWindow(),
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
    return MessageBoxA(app.MainWindow(), message, title, MB_OKCANCEL) == IDOK;
}

bool ReadMotion(MMDApp& app, const wchar_t* path) {
    MotionReader file(path);
    if (!file.IsOpen()) {
        files::ReportFileError(app.MainWindow(), app.EnglishUI(), files::Operation::Open, errno);
        return false;
    }

    vmd::Header header;
    if (!file.Read(header.text))
        return false;
    const bool legacy = header.Legacy();
    if (!legacy && !header.Current()) {
        MessageBoxA(app.MainWindow(),
                    app.EnglishUI() ? "This is not Vocaloid Motion Data file !!" : kJpNotVmd,
                    app.EnglishUI() ? "load motion file" : kJpTitleMotionLoad, MB_OK);
        return false;
    }

    const auto length = legacy ? vmd::kLegacyTargetNameLength : vmd::kTargetNameLength;
    if (!file.ReadBytes(header.text, length) || !ConfirmTarget(app, header.text, legacy))
        return false;
    if (!app.CameraMode()) {
        ModelMotion motion;
        if (!motion.Read(file))
            return false;
        motion.Apply(app, *app.SelectedModel(), header);
        return true;
    }

    if (!file.SkipTrack<vmd::BoneFrame>() || !file.SkipTrack<vmd::MorphFrame>())
        return false;
    if (file.AtEnd()) {
        MessageBoxA(app.MainWindow(),
                    app.EnglishUI() ? "This motion data has not camera/light data !!" : kJpNoCamLight,
                    app.EnglishUI() ? "load motion data" : kJpTitleMotionLoad, MB_OK);
        return false;
    }
    return legacy ? LoadSceneTracks<vmd::CameraFrameV1>(app, file)
                  : LoadSceneTracks<vmd::CameraFrame>(app, file);
}
} // namespace

int LoadVmdMotion(MMDApp& app, const wchar_t* path) try {
    if (!path || !*path || !ReadMotion(app, path))
        return 0;

    // Release the input and temporary records before refreshing the editor.
    PanelPaint(&app);
    SelectionReeval(&app);
    if (!app.CameraMode())
        return SeekModelFrame(*app.SelectedModel(), app.CurrentFrame(), app.PlaybackPhysicsMode());

    ReloadModels(&app);
    RefreshLightPanel(&app);
    RefreshSelfShadowPanel(&app);
    ApplyGravityTrack(&app);
    return 0;
} catch (const std::bad_alloc&) {
    return 0;
}

} // namespace mikudancestudio
