#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <io.h>

#include "mikudancestudio/charset_conv.hpp"
#include "mikudancestudio/accessory_layout.hpp"
#include "mikudancestudio/global_key_layout.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/panel_controls.hpp"

#include "pmm_io_common.hpp"
#include "pmm_model_save.hpp"

namespace mikudancestudio {

namespace {

void WriteBytes(int fd, const void* data, unsigned int size) {
    _write(fd, data, size);
}

void WriteFlag(int fd, bool enabled) {
    const unsigned char value = enabled;
    WriteBytes(fd, &value, 1);
}

void WriteName(int fd, const char* name) {
    const auto length = static_cast<unsigned char>(std::strlen(name));
    WriteBytes(fd, &length, 1);
    WriteBytes(fd, name, length);
}

template <class Key, class Writer>
void WriteKeyTrack(int fd, const Key* keys, int roots, int capacity, Writer writeKey) {
    for (int i = 0; i < roots; ++i)
        writeKey(fd, keys[i]);

    std::int32_t count = 0;
    for (int i = roots; i < capacity; ++i)
        if (keys[i].frame != 0)
            ++count;
    WriteBytes(fd, &count, sizeof count);
    for (std::int32_t slot = roots; slot < capacity; ++slot) {
        if (keys[slot].frame == 0)
            continue;
        WriteBytes(fd, &slot, sizeof slot);
        writeKey(fd, keys[slot]);
    }
}

void WritePmmBoneKey(int fd, const mdl::BoneKey& key) {
    WriteBytes(fd, &key.frame, 4);
    WriteBytes(fd, &key.previous, 4);
    WriteBytes(fd, &key.next, 4);
    for (int lane = 0; lane < 4; ++lane) {
        WriteBytes(fd, &key.interpolation[lane], 1);
        WriteBytes(fd, &key.interpolation[lane + 4], 1);
        WriteBytes(fd, &key.interpolation[lane + 8], 1);
        WriteBytes(fd, &key.interpolation[lane + 12], 1);
    }
    WriteBytes(fd, key.position, sizeof key.position);
    WriteBytes(fd, key.rotation, sizeof key.rotation);
    const unsigned char allocated = key.allocated != 0;
    const unsigned char physicsDisabled = key.physicsDisabled != 0;
    WriteBytes(fd, &allocated, 1);
    WriteBytes(fd, &physicsDisabled, 1);
}

void WritePmmMorphKey(int fd, const mdl::MorphKey& key) {
    WriteBytes(fd, &key.frame, 4);
    WriteBytes(fd, &key.previous, 4);
    WriteBytes(fd, &key.next, 4);
    WriteBytes(fd, &key.value, 4);
    const unsigned char allocated = key.allocated != 0;
    WriteBytes(fd, &allocated, 1);
}

void WritePmmDisplayKey(int fd, const mdl::DisplayKey& key, int ikCount, int selectorCount) {
    WriteBytes(fd, &key.frame, 4);
    WriteBytes(fd, &key.previous, 4);
    WriteBytes(fd, &key.next, 4);
    const unsigned char visible = key.visible != 0;
    WriteBytes(fd, &visible, 1);
    const auto* flags = mdl::IkStates(key);
    for (int i = 0; i < ikCount; ++i) {
        const unsigned char enabled = flags[i] != 0;
        WriteBytes(fd, &enabled, 1);
    }
    const auto* pairs = mdl::SelectorStates(key);
    for (int i = 0; i < selectorCount; ++i)
        WriteBytes(fd, &pairs[i], sizeof(pairs[i]));
    const unsigned char allocated = key.allocated != 0;
    WriteBytes(fd, &allocated, 1);
}

unsigned char PackAccessoryVisibility(float opacity, bool visible) {
    const int transparent = 100 - static_cast<int>(static_cast<double>(opacity) * 100.0);
    return static_cast<unsigned char>(transparent * 2 + visible);
}

void WritePmmAccessoryKey(int fd, const mdl::AccessoryKey& key) {
    WriteBytes(fd, &key.frame, 4);
    WriteBytes(fd, &key.previous, 4);
    WriteBytes(fd, &key.next, 4);
    const unsigned char visibleAndOpacity = PackAccessoryVisibility(key.opacity, key.visible);
    WriteBytes(fd, &visibleAndOpacity, 1);
    WriteBytes(fd, &key.parentModel, 4);
    WriteBytes(fd, &key.parentBone, 4);
    WriteBytes(fd, key.position, sizeof key.position);
    WriteBytes(fd, key.rotation, sizeof key.rotation);
    WriteBytes(fd, &key.scale, 4);
    const unsigned char shadowEnabled = key.shadowEnabled != 0;
    const unsigned char selected = key.selected != 0;
    WriteBytes(fd, &shadowEnabled, 1);
    WriteBytes(fd, &selected, 1);
}

void WritePmmCameraKey(int fd, const mdl::CameraKey& key) {
    WriteBytes(fd, &key.frame, 4);
    WriteBytes(fd, &key.previous, 4);
    WriteBytes(fd, &key.next, 4);
    WriteBytes(fd, &key.distance, 4);
    WriteBytes(fd, &key.eye[0], 4);
    WriteBytes(fd, &key.eye[1], 4);
    WriteBytes(fd, &key.eye[2], 4);
    WriteBytes(fd, &key.target[0], 4);
    WriteBytes(fd, &key.target[1], 4);
    WriteBytes(fd, &key.target[2], 4);
    WriteBytes(fd, &key.parentModel, 4);
    WriteBytes(fd, &key.parentBone, 4);
    for (int j = 0; j < 6; ++j) {
        WriteBytes(fd, &key.interpolation[0][j], 1);
        WriteBytes(fd, &key.interpolation[1][j], 1);
        WriteBytes(fd, &key.interpolation[2][j], 1);
        WriteBytes(fd, &key.interpolation[3][j], 1);
    }
    WriteFlag(fd, key.perspective != 0);
    WriteBytes(fd, &key.fov, 4);
    WriteFlag(fd, key.selected != 0);
}

void WritePmmLightKey(int fd, const mdl::LightKey& key) {
    WriteBytes(fd, &key.frame, 4);
    WriteBytes(fd, &key.previous, 4);
    WriteBytes(fd, &key.next, 4);
    WriteBytes(fd, &key.color[0], 4);
    WriteBytes(fd, &key.color[1], 4);
    WriteBytes(fd, &key.color[2], 4);
    WriteBytes(fd, &key.direction[0], 4);
    WriteBytes(fd, &key.direction[1], 4);
    WriteBytes(fd, &key.direction[2], 4);
    WriteFlag(fd, key.selected != 0);
}

void WritePmmGravityKey(int fd, const mdl::GravityKey& key) {
    WriteBytes(fd, &key.frame, 4);
    WriteBytes(fd, &key.previous, 4);
    WriteBytes(fd, &key.next, 4);
    WriteFlag(fd, key.noiseEnabled != 0);
    WriteBytes(fd, &key.noise, 4);
    WriteBytes(fd, &key.acceleration, 4);
    WriteBytes(fd, &key.direction[0], 4);
    WriteBytes(fd, &key.direction[1], 4);
    WriteBytes(fd, &key.direction[2], 4);
    WriteFlag(fd, key.selected != 0);
}

void WritePmmSelfShadowKey(int fd, const mdl::SelfShadowKey& key) {
    WriteBytes(fd, &key.frame, 4);
    WriteBytes(fd, &key.previous, 4);
    WriteBytes(fd, &key.next, 4);
    WriteBytes(fd, &key.mode, 1);
    WriteBytes(fd, &key.distance, 4);
    WriteFlag(fd, key.selected != 0);
}

void WritePmmFileHeader(int fd, MMDApp& app) {
    constexpr char header[pmm_io::kHeaderSize] = "Polygon Movie maker 0002";
    WriteBytes(fd, header, sizeof header);
    WriteBytes(fd, &app.state.renderW, 4);
    WriteBytes(fd, &app.state.renderH, 4);
    const auto& width =
        app.FloatingWindow() ? app.state.separateWindowSidebarWidth : app.state.sidebarWidth;
    WriteBytes(fd, &width, 4);
    WriteBytes(fd, &app.state.cameraFov, 4);

    for (int i = 0; i < 7; ++i) {
        const unsigned char enabled = app.UiOptionFlag(i) != 0;
        WriteBytes(fd, &enabled, 1);
    }
    WriteBytes(fd, &app.SelectedModelSlot(), 1);

    const auto combo = GetDlgItem(app.MainWindow(), panel::kMainComboModel);
    const auto modelCount = static_cast<unsigned char>(SendMessageA(combo, CB_GETCOUNT, 0, 0) - 1);
    WriteBytes(fd, &modelCount, 1);
}

} // namespace

void pmm_io::WritePmmModelBlocks(int fd, const D3DRenderer* renderer,
                                 mdl::ModelRecord* const* const slots, char* text) {
    for (unsigned char slot = 0; slot < kModelSlotCount; ++slot) {
        if (slots[slot] == nullptr)
            continue;
        WriteBytes(fd, &slot, 1);
        const mdl::ModelRecord* const model = slots[slot];

        WriteName(fd, model->name);
        WriteName(fd, model->nameEn);
        WideToSjis(renderer, text, model->path, 0x100);
        WriteBytes(fd, text, 0x100);

        const std::int32_t boneCount = static_cast<std::int32_t>(model->boneCount);
        const std::int32_t morphCount = static_cast<std::int32_t>(model->morphCount);
        const std::int32_t ikCount = static_cast<std::int32_t>(model->ikChainCount);
        const std::int32_t selectorCount = static_cast<std::int32_t>(model->boneOrderCount);
        const mdl::BoneRecord* const bones = model->boneTable;
        const mdl::MorphRecord* const morphs = model->morphs;
        const mdl::IkChain* const ikChains = model->ikChains;
        const mdl::BoneOrderEntry* const selectors = model->boneOrderTable;
        const mdl::BoneKey* const boneKeys = model->boneKeys;
        const mdl::MorphKey* const morphKeys = model->morphKeys;
        const mdl::DisplayKey* const displayKeys = model->displayKeys;

        WriteBytes(fd, &model->groupCount, 1);
        WriteBytes(fd, &model->boneCount, sizeof model->boneCount);
        for (int i = 0; i < boneCount; ++i)
            WriteName(fd, bones[i].name);
        WriteBytes(fd, &model->morphCount, sizeof model->morphCount);
        for (int i = 0; i < morphCount; ++i)
            WriteName(fd, morphs[i].name);
        WriteBytes(fd, &model->ikChainCount, sizeof model->ikChainCount);
        for (int i = 0; i < ikCount; ++i)
            WriteBytes(fd, &ikChains[i].boneIndex, sizeof ikChains[i].boneIndex);
        WriteBytes(fd, &model->boneOrderCount, sizeof model->boneOrderCount);
        for (int i = 0; i < selectorCount; ++i)
            WriteBytes(fd, &selectors[i].boneIndex, sizeof selectors[i].boneIndex);

        WriteBytes(fd, &model->comboSelIndex, 1);
        WriteFlag(fd, model->loadComplete != 0);
        WriteBytes(fd, &model->selectedBone, sizeof(model->selectedBone));
        for (const std::int32_t selectedMorph : model->selectedMorphs)
            WriteBytes(fd, &selectedMorph, sizeof(selectedMorph));

        WriteBytes(fd, &model->groupCount, 1);
        for (int i = 0; i < model->groupCount; ++i)
            WriteFlag(fd, model->displayGroups[i].flags != 0);
        WriteBytes(fd, &model->boneListPos, sizeof(model->boneListPos));
        WriteBytes(fd, &model->maxFrame, sizeof(model->maxFrame));
        WriteKeyTrack(fd, boneKeys, boneCount, mdl::kBoneKeyCapacity, WritePmmBoneKey);
        WriteKeyTrack(fd, morphKeys, morphCount, mdl::kMorphKeyCapacity, WritePmmMorphKey);
        WriteKeyTrack(fd, displayKeys, 1, mdl::kDisplayKeyCapacity,
                      [ikCount, selectorCount](int file, const mdl::DisplayKey& key) {
                          WritePmmDisplayKey(file, key, ikCount, selectorCount);
                      });

        const auto* physicsState = model->bonePhysicsState;
        const auto* selection = model->boneSelection;
        for (std::int32_t i = 0; i < boneCount; ++i) {
            WriteBytes(fd, &bones[i].trans[0], 4);
            WriteBytes(fd, &bones[i].trans[1], 4);
            WriteBytes(fd, &bones[i].trans[2], 4);
            WriteBytes(fd, &bones[i].rotQuat[0], 4);
            WriteBytes(fd, &bones[i].rotQuat[1], 4);
            WriteBytes(fd, &bones[i].rotQuat[2], 4);
            WriteBytes(fd, &bones[i].rotQuat[3], 4);
            WriteFlag(fd, bones[i].physicsDisabled != 0);
            WriteFlag(fd, physicsState[i] != 0);
            WriteFlag(fd, selection[i] != 0);
        }
        for (std::int32_t i = 0; i < morphCount; ++i)
            WriteBytes(fd, &morphs[i].value, sizeof(morphs[i].value));
        for (int i = 0; i < ikCount; ++i)
            WriteFlag(fd, ikChains[i].enabled != 0);
        for (std::int32_t i = 0; i < selectorCount; ++i) {
            WriteBytes(fd, &selectors[i].windowStart, 4);
            WriteBytes(fd, &selectors[i].windowEnd, 4);
            WriteBytes(fd, &selectors[i].linkedModel, 4);
            WriteBytes(fd, &selectors[i].linkedBone, 4);
        }
        WriteFlag(fd, model->additiveBlend != 0);
        WriteBytes(fd, &model->edgeScale, sizeof(model->edgeScale));
        WriteFlag(fd, model->shadowEnabled != 0);
        const unsigned char displayOrder = model->comboSelIndex2;
        WriteBytes(fd, &displayOrder, sizeof(displayOrder));
    }
}

namespace {

void WritePmmCameraSection(int fd, MMDApp* s) {
    WriteKeyTrack(fd, s->CameraKeys(), 1, mdl::kTimelineKeyCapacity, WritePmmCameraKey);
    WriteBytes(fd, &s->state.cameraPosition[0], 4);
    WriteBytes(fd, &s->state.cameraPosition[1], 4);
    WriteBytes(fd, &s->state.cameraPosition[2], 4);
    WriteBytes(fd, &s->state.viewOffsetX, 4);
    WriteBytes(fd, &s->state.viewOffsetY, 4);
    WriteBytes(fd, &s->state.cameraDistance, 4);
    WriteBytes(fd, &s->state.cameraPitch, 4);
    WriteBytes(fd, &s->state.cameraYaw, 4);
    WriteBytes(fd, &s->state.cameraRoll, 4);
    WriteFlag(fd, s->state.cameraPerspective != 0);
}

void WritePmmLightSection(int fd, MMDApp* s) {
    WriteKeyTrack(fd, s->LightKeys(), 1, mdl::kTimelineKeyCapacity, WritePmmLightKey);
    WriteBytes(fd, s->LightColor() + 0, sizeof(float));
    WriteBytes(fd, s->LightColor() + 1, sizeof(float));
    WriteBytes(fd, s->LightColor() + 2, sizeof(float));
    WriteBytes(fd, s->LightDirection() + 0, sizeof(float));
    WriteBytes(fd, s->LightDirection() + 1, sizeof(float));
    WriteBytes(fd, s->LightDirection() + 2, sizeof(float));
    WriteBytes(fd, &s->SelectedAccessorySlot(), 1);
    WriteBytes(fd, &s->DisplayObjectListScrollPosition(), 4);
}

void WriteAccessoryNames(int fd, HWND main, char* text) {
    const HWND combo = GetDlgItem(main, panel::kAccessoryCombo);
    const auto count = static_cast<unsigned char>(SendMessageA(combo, CB_GETCOUNT, 0, 0));
    WriteBytes(fd, &count, 1);
    for (int i = 0; i < count; ++i) {
        SendMessageA(combo, CB_GETLBTEXT, i, reinterpret_cast<LPARAM>(text));
        WriteBytes(fd, text, 100);
    }
}

void WritePmmAccessoryBlocks(int fd, const D3DRenderer* renderer,
                             mdl::AccessoryRecord** const accessories,
                             mdl::AccessoryKey** const accTracks, char* text) {
    for (unsigned char slot = 0; slot < mdl::kAccessorySlotCount; ++slot) {
        if (!accessories[slot])
            continue;
        WriteBytes(fd, &slot, 1);
        const mdl::AccessoryRecord& accessory = *accessories[slot];
        const auto* const track = accTracks[slot];

        WriteBytes(fd, accessory.name, sizeof accessory.name);
        WideToSjis(renderer, text, accessory.sourcePath, 0x100);
        WriteBytes(fd, text, 0x100);
        WriteBytes(fd, &accessory.order, 1);

        WriteKeyTrack(fd, track, 1, mdl::kTimelineKeyCapacity, WritePmmAccessoryKey);
        const auto visibility = PackAccessoryVisibility(accessory.opacity, accessory.visible);
        WriteBytes(fd, &visibility, 1);
        WriteBytes(fd, &accessory.parentModel, 4);
        WriteBytes(fd, &accessory.parentBone, 4);
        WriteBytes(fd, &accessory.rotation[0], 4);
        WriteBytes(fd, &accessory.rotation[1], 4);
        WriteBytes(fd, &accessory.rotation[2], 4);
        WriteBytes(fd, &accessory.scale, 4);
        WriteBytes(fd, &accessory.position[0], 4);
        WriteBytes(fd, &accessory.position[1], 4);
        WriteBytes(fd, &accessory.position[2], 4);
        WriteFlag(fd, accessory.shadowEnabled != 0);
        WriteFlag(fd, accessory.additiveBlend != 0);
    }
}

void WritePmmConfigBlock(int fd, MMDApp* s, HWND main, char* text) {
    WriteBytes(fd, &s->state.currentFrame, 4);
    WriteBytes(fd, &s->state.timelineStartFrame, 4);
    WriteBytes(fd, &s->state.lastRegisteredFrame, 4);
    const std::int32_t savedEditMode = static_cast<std::int32_t>(s->EditMode());
    WriteBytes(fd, &savedEditMode, 4);
    WriteBytes(fd, &s->state.cameraReferenceMode, 1);
    WriteFlag(fd, s->state.playbackLoopEnabled != 0);
    WriteFlag(fd, s->state.playbackReturnsToStartFrame != 0);
    WriteFlag(fd, s->state.playbackStartsAtCurrentFrame != 0);
    {
        GetWindowTextA(GetDlgItem(main, panel::kPlayStartFrameEdit), text, 8);
        const std::int32_t playStartFrame = atol(text);
        GetWindowTextA(GetDlgItem(main, panel::kPlayStopFrameEdit), text, 8);
        const std::int32_t playStopFrame = atol(text);
        WriteBytes(fd, &playStartFrame, 4);
        WriteBytes(fd, &playStopFrame, 4);
    }
    WriteFlag(fd, s->state.waveEnabled != 0);
    std::memset(text, 0, 0x100);
    WideToSjis(s->Renderer(), text, s->WavePath(), 0x100);
    WriteBytes(fd, text, 0x100);
    if (s->AviStream() == nullptr) {
        s->AviBackgroundPath()[0] = L'\0';
    }
    WriteBytes(fd, &s->AviOffsetX(), 4);
    WriteBytes(fd, &s->AviOffsetY(), 4);
    WriteBytes(fd, &s->AviScale(), 4);
    std::memset(text, 0, 0x100);
    WideToSjis(s->Renderer(), text, s->AviBackgroundPath(), 0x100);
    WriteBytes(fd, text, 0x100);
    WriteBytes(fd, &s->AviBackgroundEnabled(), 4);
    if (s->PictureBackgroundTexture() == nullptr) {
        s->PictureBackgroundPath()[0] = L'\0';
    }
    WriteBytes(fd, &s->PictureOffsetX(), 4);
    WriteBytes(fd, &s->PictureOffsetY(), 4);
    WriteBytes(fd, &s->PictureScale(), 4);
    std::memset(text, 0, 0x100);
    WideToSjis(s->Renderer(), text, s->PictureBackgroundPath(), 0x100);
    WriteBytes(fd, text, 0x100);
    WriteFlag(fd, s->PictureBackgroundEnabled() != 0);
    WriteFlag(fd, s->state.fpsOverlayEnabled != 0);
    WriteFlag(fd, s->state.groundGridEnabled != 0);
    WriteFlag(fd, s->state.groundShadowEnabled != 0);
    WriteBytes(fd, &s->state.fpsLimit, 4);
    WriteBytes(fd, &s->state.captureMode, sizeof s->state.captureMode);
    WriteBytes(fd, &s->state.accessoryRenderSplitOrder, 4);
    WriteBytes(fd, &s->ProjectedShadowAmbientIntensity(), 4);
    WriteFlag(fd, s->state.projectedShadowBlendEnabled != 0);
    const auto physicsMode = static_cast<unsigned char>(s->PlaybackPhysicsMode());
    WriteBytes(fd, &physicsMode, 1);
    WriteBytes(fd, &s->state.gravityMagnitude, 4);
    WriteBytes(fd, &s->state.gravityNoise, 4);
    WriteBytes(fd, &s->state.gravityX, 4);
    WriteBytes(fd, &s->state.gravityY, 4);
    WriteBytes(fd, &s->state.gravityZ, 4);
    WriteFlag(fd, s->state.gravityNoiseEnabled != 0);
}

void WritePmmPhysicsAndShadowTracks(int fd, MMDApp& app) {
    WriteKeyTrack(fd, app.GravityKeys(), 1, mdl::kTimelineKeyCapacity, WritePmmGravityKey);
    WriteFlag(fd, app.state.selfShadowEnabled != 0);
    WriteBytes(fd, &app.state.selfShadowDistance, 4);
    WriteKeyTrack(fd, app.ShadowKeys(), 1, mdl::kTimelineKeyCapacity, WritePmmSelfShadowKey);
}

void WritePmmViewSettings(int fd, MMDApp* s, HWND main, char* text) {
    WriteBytes(fd, &s->state.modelOutlineColorRed, 4);
    WriteBytes(fd, &s->state.modelOutlineColorGreen, 4);
    WriteBytes(fd, &s->state.modelOutlineColorBlue, 4);
    WriteFlag(fd, s->state.blackBackgroundEnabled != 0);
    WriteBytes(fd, &s->state.cameraParentModel, 4);
    WriteBytes(fd, &s->state.cameraParentBone, 4);
    for (const float& element : s->state.cameraAttachmentBasis)
        WriteBytes(fd, &element, sizeof element);
    WriteFlag(fd, s->state.followCameraEnabled != 0);
    WriteFlag(fd, s->state.cameraAttachmentTransformSuppressed != 0);
    WriteFlag(fd, s->state.floorVisible != 0);
    const HWND owner = s->FloatingWindow() ? s->FloatingWindow() : main;
    GetWindowTextA(GetDlgItem(owner, panel::kGotoFrameEdit), text, 10);
    const auto frame = std::max(0L, std::atol(text));
    WriteBytes(fd, &frame, sizeof frame);
    WriteFlag(fd, true); // Per-model frame registration choices follow.
}

void WritePmmModelTail(int fd, mdl::ModelRecord* const* const slots) {
    for (unsigned char slot = 0; slot < kModelSlotCount; ++slot) {
        if (slots[slot] == nullptr)
            continue;
        WriteBytes(fd, &slot, 1);
        const std::int32_t registration = slots[slot]->frameRegistrationSelection;
        WriteBytes(fd, &registration, 4);
    }
}

} // namespace

void pmm_io::WriteSceneV2(MMDApp& app, int fd) {
    char text[256]{};
    const HWND main = app.MainWindow();
    WritePmmFileHeader(fd, app);
    WritePmmModelBlocks(fd, app.Renderer(), app.ModelSlots(), text);
    WritePmmCameraSection(fd, &app);
    WritePmmLightSection(fd, &app);
    WriteAccessoryNames(fd, main, text);
    WritePmmAccessoryBlocks(fd, app.Renderer(), app.AccessorySlots(), app.AccessoryKeyTracks(),
                            text);
    WritePmmConfigBlock(fd, &app, main, text);
    WritePmmPhysicsAndShadowTracks(fd, app);
    WritePmmViewSettings(fd, &app, main, text);
    WritePmmModelTail(fd, app.ModelSlots());
}

} // namespace mikudancestudio
