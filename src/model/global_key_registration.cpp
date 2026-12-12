// Global and accessory keyframe registration.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <cstdint>
#include <cstring>

#include "mikudancestudio/accessory_layout.hpp"
#include "mikudancestudio/frame_registration_message.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "global_key_track.hpp"

namespace mikudancestudio {

namespace {

enum class KeyEdit {
    Overwrite,
    Insert,
    Append
};

template <typename Key, typename Write>
int RegisterFrame(MMDApp& app, Key* keys, std::uint32_t frame, Write write,
                  int displayedLimit = mdl::kTimelineKeyCapacity) {
    if (!keys)
        return 0;

    const auto index = mdl::FindKeyAtOrAfter(keys, frame);
    Key& current = keys[index];
    if (current.frame == frame) {
        write(current, KeyEdit::Overwrite);
        current.selected = 1;
        return 1;
    }

    // Slot zero is the permanent key at frame zero.
    std::uint32_t slot = 1;
    while (slot < mdl::kTimelineKeyCapacity && keys[slot].frame != 0)
        ++slot;
    if (slot == mdl::kTimelineKeyCapacity) {
        ShowFrameRegistrationLimit(app, displayedLimit);
        return 0;
    }

    Key& added = keys[slot];
    const bool append = current.frame < frame;
    if (append) {
        current.next = slot;
        added.previous = index;
    } else {
        keys[current.previous].next = slot;
        added.previous = current.previous;
        current.previous = slot;
        added.next = index;
    }
    added.frame = frame;
    write(added, append ? KeyEdit::Append : KeyEdit::Insert);
    added.selected = 1;
    if (frame > app.LastRegisteredFrame())
        app.LastRegisteredFrame() = frame;
    return 1;
}

template <typename Source> void SetAccessoryKey(mdl::AccessoryKey& key, const Source& source) {
    key.visible = source.visible;
    key.shadowEnabled = source.shadowEnabled;
    key.parentModel = source.parentModel;
    key.parentBone = source.parentBone;
    std::memcpy(key.position, source.position, sizeof key.position);
    std::memcpy(key.rotation, source.rotation, sizeof key.rotation);
    key.scale = source.scale;
    key.opacity = source.opacity;
}

} // namespace

void RegisterCameraState(MMDApp* app, int frame) {
    const HWND checkbox = GetDlgItem(app->MainWindow(), panel::kAutoInterpolationCheckbox);
    const bool reset = SendMessageA(checkbox, BM_GETCHECK, 0, 0) == BST_CHECKED;
    const auto write = [&](mdl::CameraKey& key, KeyEdit edit) {
        key.distance = app->CameraDistance();
        std::memcpy(key.eye, app->CameraPosition(), sizeof key.eye);
        std::memcpy(key.target, app->CameraRotation(), sizeof key.target);
        if (edit != KeyEdit::Overwrite || reset)
            mdl::ResetCameraInterpolation(key);
        key.perspective = app->CameraPerspective();
        key.fov = static_cast<std::int32_t>(app->CameraFov());
        key.parentModel = app->CameraParentModel();
        key.parentBone = app->CameraParentBone();
    };
    // The camera button reports the bone limit even though the track holds 10,000 keys.
    RegisterFrame(*app, app->CameraKeys(), frame, write, mdl::kBoneKeyCapacity);
}

void RegisterLightState(MMDApp* app, int frame) {
    RegisterFrame(*app, app->LightKeys(), frame, [&](mdl::LightKey& key, KeyEdit) {
        std::memcpy(key.direction, app->LightDirection(), sizeof key.direction);
        std::memcpy(key.color, app->LightColor(), sizeof key.color);
    });
}

void RegisterSelfShadowState(MMDApp* app, int frame) {
    RegisterFrame(*app, app->ShadowKeys(), frame, [&](mdl::SelfShadowKey& key, KeyEdit) {
        key.mode = static_cast<std::uint8_t>(app->SelfShadowMode());
        key.distance = app->ShadowDistance();
    });
}

void RegisterGravityKeyCurrent(MMDApp* app, std::int32_t frame) {
    RegisterFrame(*app, app->GravityKeys(), frame, [&](mdl::GravityKey& key, KeyEdit) {
        key.acceleration = app->GravityMagnitude();
        std::memcpy(key.direction, app->GravityDirection(), sizeof key.direction);
        key.noise = app->GravityNoise();
        key.noiseEnabled = app->GravityNoiseEnabled();
    });
}

void RegisterAccessoryKey(MMDApp* app, int frame, int slot) {
    if (!app || slot < 0 || slot >= mdl::kAccessorySlotCount)
        return;
    const auto* accessory = app->AccessorySlot(slot);
    if (accessory) {
        RegisterFrame(*app, app->AccessoryKeys(slot), frame,
                      [&](mdl::AccessoryKey& key, KeyEdit) { SetAccessoryKey(key, *accessory); });
    }
}

int RegisterCameraKey(MMDApp* app, const mdl::CameraClipboardRecord& source) {
    const auto frame = app->CurrentFrame() + source.frame;
    return RegisterFrame(*app, app->CameraKeys(), frame, [&](mdl::CameraKey& key, KeyEdit) {
        key.distance = source.distance;
        std::memcpy(key.eye, source.eye, sizeof key.eye);
        std::memcpy(key.target, source.target, sizeof key.target);
        std::memcpy(key.interpolation, source.interpolation, sizeof key.interpolation);
        key.perspective = source.perspective;
        key.fov = source.fov;
        key.parentModel = source.parentModel;
        key.parentBone = source.parentBone;
    });
}

int RegisterLightKey(MMDApp* app, const mdl::LightClipboardRecord& source) {
    const auto frame = app->CurrentFrame() + source.frame;
    return RegisterFrame(*app, app->LightKeys(), frame, [&](mdl::LightKey& key, KeyEdit) {
        std::memcpy(key.direction, source.direction, sizeof key.direction);
        std::memcpy(key.color, source.color, sizeof key.color);
    });
}

int RegisterSelfShadowKey(MMDApp* app, const mdl::ShadowClipboardRecord& source) {
    const auto frame = app->CurrentFrame() + source.frame;
    return RegisterFrame(*app, app->ShadowKeys(), frame,
                         [&](mdl::SelfShadowKey& key, KeyEdit edit) {
                             if (edit == KeyEdit::Append)
                                 key.next = 0;
                             key.mode = source.mode;
                             key.distance = source.distance;
                         });
}

int RegisterGravityKey(MMDApp* app, const mdl::GravityClipboardRecord& source) {
    const auto frame = app->CurrentFrame() + source.frame;
    return RegisterFrame(*app, app->GravityKeys(), frame, [&](mdl::GravityKey& key, KeyEdit edit) {
        if (edit == KeyEdit::Append)
            key.next = 0;
        key.acceleration = source.acceleration;
        std::memcpy(key.direction, source.direction, sizeof key.direction);
        key.noise = source.noise;
        key.noiseEnabled = source.noiseEnabled;
    });
}

int PasteAccessoryKeyRecord(MMDApp* app, const mdl::AccessoryClipboardKey& source,
                            int useSelectedSlot) {
    const auto slot = useSelectedSlot ? app->SelectedAccessorySlot() : source.slot;
    if (slot >= mdl::kAccessorySlotCount || !app->AccessorySlot(slot))
        return 1;

    const auto frame = app->CurrentFrame() + source.frameOffset;
    return RegisterFrame(*app, app->AccessoryKeys(slot), frame,
                         [&](mdl::AccessoryKey& key, KeyEdit) { SetAccessoryKey(key, source); });
}

} // namespace mikudancestudio
