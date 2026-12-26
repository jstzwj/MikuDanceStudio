#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikudancestudio/menu_commands.h"
#include <Windows.h>

#include <cstdarg>
#include <cstdint>
#include <new>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "mikudancestudio/accessory_layout.hpp"
#include "mikudancestudio/global_key_layout.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/panel_controls.hpp"

#include "frame_clipboard.hpp"
#include "edit_history.hpp"
#include "frame_key_selection.hpp"
#include "model_frame_records.hpp"

namespace mikudancestudio {
namespace {
using editor::ClipboardBuffer;

#ifdef MIKUDANCESTUDIO_DIAG
static void TraceModelPaste(const char* format, ...) {
    char directory[MAX_PATH]{};
    const DWORD length =
        GetEnvironmentVariableA("MIKUDANCESTUDIO_STATE_DUMP_DIR", directory, MAX_PATH);
    if (length == 0 || length >= MAX_PATH)
        return;
    char path[MAX_PATH]{};
    std::snprintf(path, sizeof(path), "%s\\model_paste_trace.log", directory);
    std::FILE* stream = nullptr;
    if (fopen_s(&stream, path, "ab") != 0 || stream == nullptr)
        return;
    va_list args;
    va_start(args, format);
    std::vfprintf(stream, format, args);
    va_end(args);
    std::fputc('\n', stream);
    std::fclose(stream);
}
#else
static inline void TraceModelPaste(const char*, ...) {
}
#endif

bool HasModelFrames(const mdl::ClipboardSelectionCounts& counts) {
    return counts.bones || counts.morphs || counts.displays;
}

bool HasGlobalFrames(const mdl::ClipboardSelectionCounts& counts) {
    return counts.cameras || counts.lights || counts.shadows || counts.gravity ||
           counts.accessories;
}

template <class Key, class Record>
bool CopyModelTrack(const mdl::ModelRecord& model, const Key* keys, const mdl::KeySlots& slots,
                    std::uint32_t start, ClipboardBuffer<Record>& records) {
    for (std::size_t i = 0; i < slots.size(); ++i) {
        const auto slot = slots[i];
        if (!editor::CopyFrame(records[i], model, slot, keys[slot].frame - start))
            return false;
    }
    return true;
}

bool CopyModelFrames(MMDApp& app, const mdl::ModelRecord& model) {
    const auto [start, boneSlots, morphSlots, displaySlots] = mdl::ModelKeySelection(model);
    ClipboardBuffer<mdl::BoneClipboardRecord> bones(boneSlots.size());
    ClipboardBuffer<mdl::MorphClipboardRecord> morphs(morphSlots.size());
    ClipboardBuffer<mdl::DisplayClipboardRecord> displays(displaySlots.size());
    if (!CopyModelTrack(model, model.boneKeys, boneSlots, start, bones) ||
        !CopyModelTrack(model, model.morphKeys, morphSlots, start, morphs) ||
        !CopyModelTrack(model, model.displayKeys, displaySlots, start, displays))
        return false;
    auto& counts = app.ClipboardCounts();
    bones.Replace(app.BoneClipboard(), counts.bones);
    morphs.Replace(app.MorphClipboard(), counts.morphs);
    displays.Replace(app.DisplayClipboard(), counts.displays);
    return true;
}

template <class Key, class Record, class Copy>
void CopyTrack(const Key* keys, ClipboardBuffer<Record>& records, const mdl::KeySlots& slots,
               std::uint32_t start, Copy copy) {
    for (std::size_t i = 0; i < slots.size(); ++i) {
        const auto& key = keys[slots[i]];
        records[i].frame = key.frame - start;
        copy(records[i], key);
    }
}

void CopyGlobalFrames(MMDApp& app) {
    const auto [start, cameraSlots, lightSlots, shadowSlots, gravitySlots, selected] =
        editor::GlobalKeySelection(app);
    ClipboardBuffer<mdl::CameraClipboardRecord> cameras(cameraSlots.size());
    ClipboardBuffer<mdl::LightClipboardRecord> lights(lightSlots.size());
    ClipboardBuffer<mdl::ShadowClipboardRecord> shadows(shadowSlots.size());
    ClipboardBuffer<mdl::GravityClipboardRecord> gravity(gravitySlots.size());
    ClipboardBuffer<mdl::AccessoryClipboardKey> accessories(selected.size());

    CopyTrack(app.CameraKeys(), cameras, cameraSlots, start,
              [](mdl::CameraClipboardRecord& rec, const mdl::CameraKey& key) {
                  std::memcpy(rec.eye, key.eye, sizeof rec.eye);
                  std::memcpy(rec.target, key.target, sizeof rec.target);
                  rec.fov = key.fov;
                  rec.perspective = key.perspective;
                  std::memcpy(rec.interpolation, key.interpolation, sizeof rec.interpolation);
                  rec.distance = key.distance;
                  rec.parentModel = key.parentModel;
                  rec.parentBone = key.parentBone;
              });
    CopyTrack(app.LightKeys(), lights, lightSlots, start,
              [](mdl::LightClipboardRecord& rec, const mdl::LightKey& key) {
                  std::memcpy(rec.direction, key.direction, sizeof rec.direction);
                  std::memcpy(rec.color, key.color, sizeof rec.color);
              });
    CopyTrack(app.ShadowKeys(), shadows, shadowSlots, start,
              [](mdl::ShadowClipboardRecord& rec, const mdl::SelfShadowKey& key) {
                  rec.mode = key.mode;
                  rec.distance = key.distance;
              });
    CopyTrack(app.GravityKeys(), gravity, gravitySlots, start,
              [](mdl::GravityClipboardRecord& rec, const mdl::GravityKey& key) {
                  rec.acceleration = key.acceleration;
                  std::memcpy(rec.direction, key.direction, sizeof rec.direction);
                  rec.noise = key.noise;
                  rec.noiseEnabled = key.noiseEnabled;
              });
    for (std::size_t i = 0; i < selected.size(); ++i) {
        const auto& key = app.AccessoryKeys(selected[i].accessory)[selected[i].index];
        auto& rec = accessories[i];
        rec.frameOffset = key.frame - start;
        rec.slot = static_cast<std::uint8_t>(selected[i].accessory);
        rec.visible = key.visible;
        rec.shadowEnabled = key.shadowEnabled;
        rec.parentModel = key.parentModel;
        rec.parentBone = key.parentBone;
        std::memcpy(rec.position, key.position, sizeof rec.position);
        std::memcpy(rec.rotation, key.rotation, sizeof rec.rotation);
        rec.scale = key.scale;
        rec.opacity = key.opacity;
    }
    auto& counts = app.ClipboardCounts();
    cameras.Replace(app.CameraClipboard(), counts.cameras);
    lights.Replace(app.LightClipboard(), counts.lights);
    shadows.Replace(app.ShadowClipboard(), counts.shadows);
    gravity.Replace(app.GravityClipboard(), counts.gravity);
    accessories.Replace(app.AccessoryClipboard(), counts.accessories);
}

void RepairParentReferences(MMDApp& app, mdl::DisplayClipboardRecord& key) {
    for (int i = 0; i < key.selectorCount; ++i) {
        auto& parent = key.selectorStates[i];
        if (parent.modelIndex < 0)
            continue;
        auto* target =
            parent.modelIndex < kModelSlotCount ? app.ModelSlot(parent.modelIndex) : nullptr;
        if (!target) {
            parent.modelIndex = -1;
            parent.boneIndex = 0;
        } else if (parent.boneIndex > static_cast<int>(target->boneCount)) {
            parent.boneIndex = 0;
        }
    }
}

enum class PasteMode {
    Normal,
    Mirror,
    SelectedTarget
};

void PasteModelFrames(MMDApp& app, HWND hwnd, PasteMode mode) {
    const auto counts = app.ClipboardCounts();
    if (!app.SelectedModel() ||
        (mode == PasteMode::Normal ? !HasModelFrames(counts) : !counts.bones))
        return;
    auto& model = *app.SelectedModel();
    const int frame = app.CurrentFrame();
    TraceModelPaste("enter bone=%u morph=%u display=%u", counts.bones, counts.morphs,
                    counts.displays);
    app.SceneModified() = 1;
    mdl::ClearModelKeySelection(model);
    if (counts.bones) {
        editor::EnableUndo(hwnd);
        BeginBoneKeyInsertionUndo(model, frame, counts.bones);
    } else {
        std::memset(model.keyVisitMap, 0, sizeof model.keyVisitMap);
    }
    ResetBoneKeyCursor(&model);
    for (std::uint32_t i = 0; i < counts.bones; ++i) {
        // Fixed-axis correction may change the input quaternion. Keep the clipboard reusable.
        auto key = app.BoneClipboard()[i];
        const bool ok =
            mode == PasteMode::Mirror
                ? RegisterMirroredBoneKey(&model, key, frame)
                : RegisterBoneKey(&model, key, frame, mode == PasteMode::SelectedTarget);
        if (!ok)
            break;
    }
    if (mode == PasteMode::Normal) {
        ResetMorphKeyCursor(&model);
        for (std::uint32_t i = 0; i < counts.morphs; ++i)
            if (!RegisterMorphKeyFromRecord(&model, app.MorphClipboard()[i], frame))
                break;
        ResetDisplayKeyCursor(&model);
        for (std::uint32_t i = 0; i < counts.displays; ++i) {
            auto& key = app.DisplayClipboard()[i];
            RepairParentReferences(app, key);
            if (!editor::RegisterFrame(model, key, frame))
                break;
        }
        app.PhysicsResetPending() = 1;
    }
    PanelPaint(&app);
    SelectionReeval(&app);
    SeekModelFrame(model, frame, app.PlaybackPhysicsMode());
    if (mode != PasteMode::Normal)
        app.PhysicsResetPending() = 1;
    TraceModelPaste("model-paste loops done");
}

template <typename Record, typename Register>
static void PasteTrack(MMDApp* app, const Record* records, std::uint32_t count,
                       Register registerKey) {
    for (std::uint32_t i = 0; i < count; ++i) {
        if (!registerKey(app, records[i]))
            break;
    }
}

void PasteGlobalFrames(MMDApp& app, bool selectedAccessory) {
    const auto counts = app.ClipboardCounts();
    if (selectedAccessory ? !counts.accessories : !HasGlobalFrames(counts))
        return;
    app.SceneModified() = 1;
    editor::ClearGlobalKeySelection(app);
    if (!selectedAccessory) {
        PasteTrack(&app, app.CameraClipboard(), counts.cameras, RegisterCameraKey);
        PasteTrack(&app, app.LightClipboard(), counts.lights, RegisterLightKey);
        PasteTrack(&app, app.ShadowClipboard(), counts.shadows, RegisterSelfShadowKey);
        PasteTrack(&app, app.GravityClipboard(), counts.gravity, RegisterGravityKey);
    }
    for (std::uint32_t i = 0; i < counts.accessories; ++i)
        if (!PasteAccessoryKeyRecord(&app, app.AccessoryClipboard()[i], selectedAccessory))
            break;
    PanelPaint(&app);
    SelectionReeval(&app);
    if (!selectedAccessory && app.SelectedModel())
        SeekModelFrame(*app.SelectedModel(), app.CurrentFrame(), app.PlaybackPhysicsMode());
    RefreshGlobalTracks(&app);
}
} // namespace

bool RefreshPasteButtons(MMDApp& app, HWND hwnd) {
    const auto& counts = app.ClipboardCounts();
    const bool any = app.CameraMode() ? HasGlobalFrames(counts) : HasModelFrames(counts);
    EnableWindow(GetDlgItem(hwnd, panel::kPasteButton), any);
    EnableWindow(GetDlgItem(hwnd, panel::kReversePasteButton), !app.CameraMode() && counts.bones);
    return any;
}

void CopySelectedKeyframes(MMDApp* app, HWND hwnd) {
    try {
        if (app->CameraMode())
            CopyGlobalFrames(*app);
        else if (!app->SelectedModel() || !CopyModelFrames(*app, *app->SelectedModel()))
            return;
    } catch (const std::bad_alloc&) {
        return;
    }
    const bool any = RefreshPasteButtons(*app, hwnd);
    EnableMenuItem(GetMenu(hwnd), MDS_CMD_PASTE_AT_DIFFERENT_FRAME, any ? MF_ENABLED : MF_GRAYED);
}

void PasteSelectedKeyframes(MMDApp* app, HWND hwnd) {
    if (app->CameraMode())
        PasteGlobalFrames(*app, false);
    else
        PasteModelFrames(*app, hwnd, PasteMode::Normal);
}

void PasteMirroredBoneKeyframes(MMDApp* app, HWND hwnd) {
    if (!app->CameraMode())
        PasteModelFrames(*app, hwnd, PasteMode::Mirror);
}

void PasteKeyframesToSelectedTarget(MMDApp* app, HWND hwnd) {
    if (app->CameraMode())
        PasteGlobalFrames(*app, true);
    else
        PasteModelFrames(*app, hwnd, PasteMode::SelectedTarget);
}

} // namespace mikudancestudio
