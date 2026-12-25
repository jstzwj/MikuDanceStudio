#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "../window/file_dialog.hpp"
#include "../window/window_commands.hpp"
#include <Windows.h>
#include <commctrl.h>
#include <btBulletDynamicsCommon.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/menu_commands.h"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/scene_ownership.hpp"
#include "pmm_io_common.hpp"
#include "pmm_key_chain.hpp"

namespace mikudancestudio::pmm_io {
namespace {

const char kJpCannotOpenAcc[] = "\x83\x41\x83\x4E\x83\x5A\x83\x54\x83\x8A\x83\x74\x83\x40\x83\x43"
                                "\x83\x8B\x28\x25\x73\x29\x82\xAA\x8C\xA9\x82\xC2\x82\xA9\x82\xE8"
                                "\x82\xDC\x82\xB9\x82\xF1\x0A\x0A\x25\x73\x82\xCC\x8F\xEA\x8F\x8A"
                                "\x82\xF0\x8E\x77\x92\xE8\x82\xB5\x82\xC4\x89\xBA\x82\xB3\x82\xA2"
                                "\x28\x91\xE3\x91\xD6\x89\xC2\x29";

void AllocateTracks(MMDApp& app) {
    AllocateGlobalTimelineTracks(app);
    auto& shadow = app.ShadowKeys()[0];
    shadow.mode = app.Renderer()->standardEffectAvailable ? 1 : 0;
    shadow.distance = 0.01125f;
    app.SelfShadowMode() = 1;
    app.state.selfShadowEnabled = 0;
    auto& gravity = app.GravityKeys()[0];
    gravity.noise = 10;
    gravity.acceleration = 9.8f;
    gravity.direction[1] = -1.0f;
    for (std::size_t i = 0; i < mdl::kTimelineKeyCapacity; ++i)
        app.CameraKeys()[i].parentModel = -1;
    AllocateAccessoryTracks(app);
}

void ReadCameraState(MMDApp& app, int fd) {
    auto& camera = app.state;
    Rd(fd, &camera.cameraPosition[0], 4);
    Rd(fd, &camera.cameraPosition[1], 4);
    Rd(fd, &camera.cameraPosition[2], 4);
    Rd(fd, &camera.viewOffsetX, 4);
    Rd(fd, &camera.viewOffsetY, 4);
    Rd(fd, &camera.cameraDistance, 4);
    Rd(fd, &camera.cameraPitch, 4);
    Rd(fd, &camera.cameraYaw, 4);
    Rd(fd, &camera.cameraRoll, 4);
    unsigned char perspective = 0;
    Rd(fd, &perspective, 1);
    camera.cameraPerspective = perspective == 1;

    const HWND main = app.MainWindow();
    const int fov = static_cast<int>(camera.cameraFov);
    SendDlgItemMessageA(main, panel::kFovSlider, TBM_SETPOS, TRUE, fov);
    HWND edit = GetDlgItem(main, panel::kFovEdit);
    SendMessageA(edit, EM_SETSEL, 0, GetWindowTextLengthA(edit));
    char text[32];
    sprintf_s(text, "%3d", fov);
    SendMessageA(edit, EM_REPLACESEL, 0, reinterpret_cast<LPARAM>(text));
    CheckDlgButton(main, panel::kPerspectiveCheckbox,
                   camera.cameraPerspective == 0 ? BST_CHECKED : BST_UNCHECKED);
}

void ReadLightState(MMDApp& app, int fd) {
    const HWND main = app.MainWindow();
    for (int i = 0; i < 3; ++i)
        Rd(fd, app.LightColor() + i, sizeof(float));
    for (int i = 0; i < 3; ++i)
        Rd(fd, app.LightDirection() + i, sizeof(float));
    const int sliderIds[] = {panel::kLightColorSliderR, panel::kLightColorSliderG,
                             panel::kLightColorSliderB, panel::kLightDirSliderX,
                             panel::kLightDirSliderY,   panel::kLightDirSliderZ};
    const int editIds[] = {panel::kLightColorEditR, panel::kLightColorEditG,
                           panel::kLightColorEditB, panel::kLightDirEditX,
                           panel::kLightDirEditY,   panel::kLightDirEditZ};
    const float values[] = {app.LightColor()[0],     app.LightColor()[1],
                            app.LightColor()[2],     app.LightDirection()[0],
                            app.LightDirection()[1], app.LightDirection()[2]};
    for (int k = 0; k < 6; ++k) {
        char text[256];
        const double scale = k < 3 ? 256.0 : 100.0;
        SendMessageA(GetDlgItem(main, sliderIds[k]), TBM_SETPOS, 1,
                     static_cast<int>(values[k] * scale));
        HWND item = GetDlgItem(main, editIds[k]);
        SendMessageA(item, EM_SETSEL, 0, GetWindowTextLengthA(item));
        if (k < 3)
            sprintf_s(text, 0x100, "%3d", static_cast<int>(values[k] * 256.0));
        else
            sprintf_s(text, 0x100, "%+3.1f", values[k]);
        SendMessageA(item, EM_REPLACESEL, 0, reinterpret_cast<LPARAM>(text));
    }
}

SceneReadResult LocateAccessory(MMDApp& app, mdl::AccessoryRecord& accessory, const char* name) {
    const HWND main = app.MainWindow();
    const bool english = app.EnglishUI() != 0;
    char text[256];
    sprintf_s(text,
              english ? "Cannot open file:%s.\n\nPlease select accessory of %s." : kJpCannotOpenAcc,
              name, name);
    MessageBoxA(main, text, english ? "open file" : kJpOpenCaption, MB_OK);
    files::Path file;
    if (!files::LocateAccessory(app, file))
        return SceneReadResult::Cancelled;
    return LoadAccessoryObject(&app, &accessory, file) ? SceneReadResult::Loaded
                                                       : SceneReadResult::AccessoryLoadFailed;
}

void ReadAccessoryState(int fd, mdl::AccessoryRecord& accessory, PmmStream version) {
    unsigned char b = 0;
    Rd(fd, &b, 1);
    accessory.visible = b & 1;
    accessory.opacity = static_cast<float>(100 - (b >> 1)) / 100.0f;
    Rd(fd, &accessory.parentModel, 4);
    Rd(fd, &accessory.parentBone, 4);
    for (float& angle : accessory.rotation)
        Rd(fd, &angle, sizeof angle);
    Rd(fd, &accessory.scale, 4);
    for (float& value : accessory.position)
        Rd(fd, &value, sizeof value);
    Rd(fd, &b, 1);
    accessory.shadowEnabled = (b == 1) ? 1 : 0;
    if (version == PmmStream::V2) {
        Rd(fd, &b, 1);
        accessory.additiveBlend = (b == 1) ? 1 : 0;
    }
}

SceneReadResult ReadAccessories(MMDApp& app, int fd, PmmStream version) {
    const HWND main = app.MainWindow();
    if (Rd(fd, &app.SelectedAccessorySlot(), 1) != 1 ||
        Rd(fd, &app.DisplayObjectListScrollPosition(), 4) != 4 ||
        app.SelectedAccessorySlot() >= mdl::kAccessorySlotCount)
        return SceneReadResult::Cancelled;

    SendDlgItemMessageA(main, panel::kAccessoryCombo, CB_RESETCONTENT, 0, 0);
    SendDlgItemMessageA(main, panel::kAttachBoneCombo, CB_RESETCONTENT, 0, 0);
    unsigned char count = 0;
    if (Rd(fd, &count, 1) != 1)
        return SceneReadResult::Cancelled;
    EnableMenuItem(GetMenu(main), MDS_CMD_ACCESSORY_SETTINGS, count ? MF_ENABLED : MF_GRAYED);
    char name[101]{};
    for (int i = 0; i < count; ++i) {
        if (Rd(fd, name, 100) != 100)
            return SceneReadResult::Cancelled;
        SendDlgItemMessageA(main, panel::kAccessoryCombo, CB_ADDSTRING, 0,
                            reinterpret_cast<LPARAM>(name));
    }
    for (int i = 0; i < count; ++i) {
        unsigned char slot = 0;
        if (Rd(fd, &slot, 1) != 1 || slot >= mdl::kAccessorySlotCount || app.AccessorySlot(slot))
            return SceneReadResult::Cancelled;
        auto*& object = app.AccessorySlot(slot);
        object = new mdl::AccessoryRecord{};
        InitAccessoryRecord(object);
        char path[257]{};
        wchar_t resolved[256]{};
        if (Rd(fd, name, 100) != 100 || Rd(fd, path, 256) != 256)
            return SceneReadResult::Cancelled;
        ResolveAnsiUserFile(app.Renderer(), path, resolved, _countof(resolved),
                            app.PathWorkspace());
        if (!LoadAccessoryObject(&app, object, resolved)) {
            const auto result = LocateAccessory(app, *object, name);
            if (result != SceneReadResult::Loaded)
                return result;
        }
        Rd(fd, &object->order, 1);
        strncpy_s(object->name, name, _TRUNCATE);
        if (!ReadGlobalTrack(fd, app.AccessoryKeys(slot), ReadPmmAccessoryKey))
            return SceneReadResult::Cancelled;
        ReadAccessoryState(fd, *object, version);
    }
    RestoreLoadedAccessorySelection(app);
    return SceneReadResult::Loaded;
}

template <class Key, class Warn>
void RepairChain(Key* keys, std::uint32_t root, std::size_t capacity, Warn warn) {
    keys[root].previous = 0;
    std::uint32_t previous = root;
    while (const auto next = keys[previous].next) {
        if (next >= capacity || keys[next].previous != previous || next == root) {
            warn(keys[previous].frame);
            keys[previous].next = 0;
            break;
        }
        previous = next;
    }
}

} // namespace

bool ReadSceneHeader(MMDApp& app, int fd, PmmStream version, unsigned char& modelCount) {
    ReleaseSceneModels(app);
    // V2 keeps the old tracks until all replacement models have been resolved.
    if (version == PmmStream::V1) {
        ReleaseGlobalTimelineTracks(app);
        ReleaseAccessoriesAndTracks(app);
    }

    const HWND main = app.MainWindow();
    const HMENU menu = GetMenu(main);
    app.state.accessoryRenderSplitOrder = 0;
    app.SelectGlobalTimelineTrack(GlobalTimelineTrack::Camera);
    app.state.mainModelComboSelection = 0;
    ResetCameraAttachment(app);
    app.state.followCameraEnabled = 0;
    CheckMenuItem(menu, MDS_CMD_TOGGLE_CAMERA_TRACKING, MF_UNCHECKED);
    SendDlgItemMessageA(main, panel::kFollowCameraCheckbox, BM_SETCHECK, BST_UNCHECKED, 0);
    app.ShadowDistance() = 0.01125f;
    app.SelfShadowMode() = 0;
    ClearSceneMedia(app);

    std::int32_t sidebarWidth;
    if (Rd(fd, &app.state.renderW, 4) != 4 || Rd(fd, &app.state.renderH, 4) != 4 ||
        Rd(fd, &sidebarWidth, 4) != 4)
        return false;
    if (!app.FloatingWindow())
        app.SidebarWidth() = sidebarWidth;
    if (Rd(fd, &app.state.cameraFov, 4) != 4)
        return false;

    const int optionCount = version == PmmStream::V1 ? 6 : 7;
    for (int i = 0; i < optionCount; ++i) {
        unsigned char enabled;
        if (Rd(fd, &enabled, 1) != 1)
            return false;
        app.UiOptionFlag(i) = enabled == 1;
    }

    for (int id = panel::kAccPosXEdit; id <= panel::kAccScaleEdit; ++id) {
        const HWND edit = GetDlgItem(main, id);
        SendMessageA(edit, EM_SETSEL, 0, GetWindowTextLengthA(edit));
        SendMessageA(edit, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(""));
    }
    for (int id : {panel::kShadowCheckbox, panel::kAddBlendCheckbox,
                   panel::kAccessoryAddBlendCheckbox})
        SendDlgItemMessageA(main, id, BM_SETCHECK, BST_UNCHECKED, 0);
    CheckMenuItem(menu, MDS_CMD_TOGGLE_GROUND_SHADOW_TRANSPARENCY, MF_UNCHECKED);
    EnableMenuItem(menu, MDS_CMD_MODEL_DRAW_ORDER, MF_GRAYED);
    EnableMenuItem(menu, MDS_CMD_MODEL_CALCULATION_ORDER, MF_GRAYED);

    app.state.projectedShadowBlendEnabled = 0;
    return Rd(fd, &app.SelectedModelSlot(), 1) == 1 && Rd(fd, &modelCount, 1) == 1 &&
           app.SelectedModelSlot() < kModelSlotCount;
}

SceneReadResult ReadSceneTracks(MMDApp& app, int fd, PmmStream version) {
    AllocateTracks(app);
    const auto readCamera = version == PmmStream::V1 ? ReadPmmCameraKey<PmmStream::V1>
                                                     : ReadPmmCameraKey<PmmStream::V2>;
    if (!ReadGlobalTrack(fd, app.CameraKeys(), readCamera))
        return SceneReadResult::Cancelled;
    ReadCameraState(app, fd);
    if (!ReadGlobalTrack(fd, app.LightKeys(), ReadPmmLightKey))
        return SceneReadResult::Cancelled;
    ReadLightState(app, fd);
    return ReadAccessories(app, fd, version);
}

void SelectCameraParentBone(MMDApp& app) {
    const int parent = app.CameraParentModel();
    const int bone = app.CameraParentBone();
    if (parent < 0 || parent >= kModelSlotCount)
        return;
    const auto* model = app.ModelSlot(parent);
    if (!model || bone < 0 || static_cast<std::uint32_t>(bone) >= model->boneCount)
        return;

    const HWND combo = GetDlgItem(app.MainWindow(), panel::kBoneRegisterCombo);
    const auto rows = SendMessageA(combo, CB_GETCOUNT, 0, 0);
    for (LRESULT row = 0; row < rows; ++row) {
        char name[256]{};
        SendMessageA(combo, CB_GETLBTEXT, row, reinterpret_cast<LPARAM>(name));
        if (!std::strcmp(name, model->boneTable[bone].name))
            SendMessageA(combo, CB_SETCURSEL, row, 0);
    }
}

void ResetPhysicsSettings(MMDApp& app, PmmStream version) {
    auto& state = app.state;
    state.gravityMagnitude = 9.8f;
    if (version == PmmStream::V1)
        state.gravityNoiseTimer = 0.0f;
    state.gravityX = 0.0f;
    state.gravityY = -1.0f;
    state.gravityZ = 0.0f;
    state.gravityNoiseEnabled = 0;
    state.gravityNoise = 10;
    state.rigidBodyDisplayEnabled = 0;
    state.modelOutlineColorRed = 0;
    state.modelOutlineColorGreen = 0;
    state.modelOutlineColorBlue = 0;
    SendDlgItemMessageA(app.MainWindow(), panel::kMainComboNormal, CB_SETCURSEL, 0, 0);
    SendDlgItemMessageA(app.MainWindow(), panel::kBoneRegisterCombo, CB_SETCURSEL, 0, 0);
}

void ReadPhysicsSettings(MMDApp& app, int fd, PmmStream version, unsigned char noiseFlag) {
    unsigned char mode = 0;
    Rd(fd, &mode, 1);
    app.PlaybackPhysicsMode() = mode;
    // PMM 1.0 has no trace mode. Unknown values leave its menu unchanged.
    if (mode <= 2 || version == PmmStream::V2) {
        const auto menu = GetMenu(app.MainWindow());
        CheckMenuItem(menu, MDS_CMD_PHYSICS_ON_OFF, mode == 2 ? MF_CHECKED : MF_UNCHECKED);
        CheckMenuItem(menu, MDS_CMD_PHYSICS_ALWAYS, mode == 1 ? MF_CHECKED : MF_UNCHECKED);
        CheckMenuItem(menu, MDS_CMD_PHYSICS_TRACE, mode > 2 ? MF_CHECKED : MF_UNCHECKED);
        CheckMenuItem(menu, MDS_CMD_PHYSICS_DISABLED, mode == 0 ? MF_CHECKED : MF_UNCHECKED);
    }
    if (version == PmmStream::V2) {
        for (int i = 0; i < kModelSlotCount; ++i) {
            if (auto* model = app.ModelSlot(i))
                ApplyModelBonePhysicsMode(model, mode);
        }
    }

    auto& state = app.state;
    Rd(fd, &state.gravityMagnitude, 4);
    Rd(fd, &state.gravityNoise, 4);
    Rd(fd, &state.gravityX, 4);
    Rd(fd, &state.gravityY, 4);
    Rd(fd, &state.gravityZ, 4);
    Rd(fd, &noiseFlag, 1);
#ifdef MIKUDANCESTUDIO_DIAG
    if (std::getenv("MIKUDANCESTUDIO_TRACE_NOISE_OFF"))
        std::fprintf(stderr, "noise byte file offset=%ld value=%d\n", static_cast<long>(_tell(fd)),
                     static_cast<int>(noiseFlag));
#endif
    state.gravityNoiseEnabled = noiseFlag == 1;
}

void ReadSelfShadowSettings(MMDApp& app, int fd) {
    unsigned char mode = 0;
    Rd(fd, &mode, 1);
    app.state.selfShadowMode = mode;
    app.state.selfShadowEnabled = mode != 0;
    Rd(fd, &app.state.selfShadowDistance, 4);
    auto& root = app.ShadowKeys()[0];
    root.mode = mode;
    root.distance = app.state.selfShadowDistance;
}

void ReadOutlineColor(MMDApp& app, int fd) {
    auto& state = app.state;
    Rd(fd, &state.modelOutlineColorRed, 4);
    Rd(fd, &state.modelOutlineColorGreen, 4);
    Rd(fd, &state.modelOutlineColorBlue, 4);
    if (!state.modelOutlineColorRed && !state.modelOutlineColorGreen && !state.modelOutlineColorBlue)
        return;
    for (int i = 0; i < kModelSlotCount; ++i) {
        if (auto* model = app.ModelSlot(i))
            SetModelColor(model, state.modelOutlineColorRed, state.modelOutlineColorGreen,
                          state.modelOutlineColorBlue);
    }
}

void ReadBlackBackground(MMDApp& app, int fd) {
    unsigned char enabled = 0;
    Rd(fd, &enabled, 1);
    app.state.blackBackgroundEnabled = enabled != 0;
    CheckMenuItem(GetMenu(app.MainWindow()), MDS_CMD_TOGGLE_BLACK_BACKGROUND,
                  enabled ? MF_CHECKED : MF_UNCHECKED);
}

bool ReadCameraAttachmentAndFloor(MMDApp& app, int fd, PmmStream version) {
    for (float& element : app.state.cameraAttachmentBasis)
        Rd(fd, &element, sizeof element);

    // Successive flags share a byte. A short read retains the preceding value.
    unsigned char flag = version == PmmStream::V1;
    Rd(fd, &flag, 1);
    app.state.followCameraEnabled = flag == 1;
    CheckMenuItem(GetMenu(app.MainWindow()), MDS_CMD_TOGGLE_CAMERA_TRACKING,
                  flag == 1 ? MF_CHECKED : MF_UNCHECKED);
    SendDlgItemMessageA(app.MainWindow(), panel::kFollowCameraCheckbox, BM_SETCHECK, flag == 1, 0);
    Rd(fd, &flag, 1);
    app.state.cameraAttachmentTransformSuppressed = flag == 1;

    if (version == PmmStream::V1 && (Rd(fd, &flag, 1) != 1 || flag != 1))
        return false;
    Rd(fd, &flag, 1);
    SetPhysicsFloor(app, flag == 1);
    return true;
}

bool ReadCameraParent(MMDApp& app, int fd) {
    if (Rd(fd, &app.CameraParentModel(), 4) != 4 || Rd(fd, &app.CameraParentBone(), 4) != 4)
        return false;

    // A skipped model still has its saved slot until reference repair.
    const int parent = app.CameraParentModel();
    const auto* model = parent >= 0 && parent < kModelSlotCount ? app.ModelSlot(parent) : nullptr;
    if (model)
        SendDlgItemMessageA(app.MainWindow(), panel::kMainComboNormal, CB_SETCURSEL,
                            model->comboSelIndex, 0);
    RefillBoneRegisterCombo(&app, model ? parent : -1);
    SelectCameraParentBone(app);
    return true;
}

void RepairKeyChains(MMDApp& app) {
    const HWND main = app.MainWindow();
    // Both readers report all broken display chains before checking any bone chains.
    for (int slot = 0; slot < kModelSlotCount; ++slot) {
        if (auto* model = app.ModelSlot(slot)) {
            RepairChain(model->displayKeys, 0, mdl::kDisplayKeyCapacity,
                        [&](int frame) { WarnBrokenDisplayKeyChain(main, model->name, frame); });
        }
    }
    for (int slot = 0; slot < kModelSlotCount; ++slot) {
        auto* model = app.ModelSlot(slot);
        if (!model)
            continue;
        for (std::uint32_t bone = 0; bone < model->boneCount; ++bone) {
            RepairChain(model->boneKeys, bone, mdl::kBoneKeyCapacity, [&](int frame) {
                WarnBrokenBoneKeyChain(main, model->name, model->boneTable[bone].name, frame);
            });
        }
    }
}

void RestoreSceneEnvironment(MMDApp& app) {
    const HWND main = app.MainWindow();
    if (app.Renderer()->standardEffectAvailable != 0) {
        RefreshSelfShadowPanel(&app);
    } else {
        app.state.selfShadowEnabled = 0;
        app.state.selfShadowMode = 0;
    }
    CheckMenuItem(GetMenu(main), MDS_CMD_TOGGLE_SELF_SHADOW,
                  app.state.selfShadowEnabled != 0 ? 8 : 0);
    {
        mdl::ModelRecord* m = app.ModelSlot(app.SelectedModelSlot());
        if (m != nullptr && app.CameraMode() == 0 && m->shadowEnabled != 0)
            SendMessageA(GetDlgItem(main, panel::kShadowCheckbox), BM_SETCHECK, 1, 0);
    }
    {
        float dir[3] = {app.state.gravityX, app.state.gravityY, app.state.gravityZ};
        d3dx::Api::vec3Normalize(dir, dir);
        const float mag = app.state.gravityMagnitude;
        const float v[4] = {dir[0] * mag * 10.0f, dir[1] * mag * 10.0f, dir[2] * mag * 10.0f, 0.0f};
        PhysicsScene* const physics = app.Physics();
        if (physics && physics->world) {
            physics->world->setGravity(btVector3(v[0], v[1], v[2]));
        }
    }
    SetProjectTitle(app);
}

void RestoreEditorControls(MMDApp& app, const int* lastFrame) {
    const HWND main = app.MainWindow();
    auto** slots = app.ModelSlots();
    char lbText[256];
    {
        const LRESULT sel =
            SendMessageA(GetDlgItem(main, panel::kMainComboModel), CB_GETCURSEL, 0, 0);
        SendMessageA(GetDlgItem(main, panel::kRegisterScopeCombo), CB_RESETCONTENT, 0, 0);
        if (sel == 0) {
            if (app.EnglishUI() != 0) {
                SendMessageA(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             reinterpret_cast<LPARAM>("camera"));
                SendMessageA(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             reinterpret_cast<LPARAM>("light"));
                SendMessageA(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             reinterpret_cast<LPARAM>("s shadow"));
                SendMessageA(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             reinterpret_cast<LPARAM>("gravity"));
            } else {
                SendMessageW(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             reinterpret_cast<LPARAM>(kWCamera));
                SendMessageW(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             reinterpret_cast<LPARAM>(kWLight));
                SendMessageW(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             reinterpret_cast<LPARAM>(kWSelfSh));
                SendMessageW(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             reinterpret_cast<LPARAM>(kWGravity));
            }
            const LRESULT n =
                SendMessageA(GetDlgItem(main, panel::kAccessoryCombo), CB_GETCOUNT, 0, 0);
            for (LRESULT i = 0; i < n; ++i) {
                SendMessageA(GetDlgItem(main, panel::kAccessoryCombo), CB_GETLBTEXT,
                             static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(lbText));
                SendMessageA(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             reinterpret_cast<LPARAM>(lbText));
            }
            SendMessageA(GetDlgItem(main, panel::kRegisterScopeCombo), CB_SETCURSEL, 0, 0);
        } else {
            int found = 0;
            while (found < kModelSlotCount &&
                   (slots[found] == nullptr ||
                    slots[found]->comboSelIndex != static_cast<unsigned char>(sel)))
                ++found;
            if (found < kModelSlotCount) {
                app.SetSelectedModelSlot(static_cast<unsigned char>(found));
                PostLoadInit(slots[found]);
            }
        }
    }
    if (app.state.floatingWindow != 0) {
        RefreshSeparateWindowViewport(&app);
        InvalidateRect(reinterpret_cast<HWND>(app.state.floatingWindow), nullptr, FALSE);
    }
    if (lastFrame) {
        char text[32];
        sprintf_s(text, "%d", *lastFrame);
        SetWindowTextA(GetDlgItem(app.state.floatingWindow
                                      ? reinterpret_cast<HWND>(app.state.floatingWindow)
                                      : main,
                                  panel::kGotoFrameEdit),
                       text);
    }
    if (app.CameraMode() != 0) {
        RefreshLightPanel(&app);
        PanelPaint(&app);
    }
}

void RefreshLoadedScene(MMDApp& app, PmmStream version) {
    InvalidateRect(app.MainWindow(), nullptr, FALSE);
    RelayoutSidebarControls(&app);
    app.PhysicsResetPending() = 1;
    app.WindowLayoutReady() = 1;
    app.ApplyTimelineLightState();
    TraceSceneLightState(&app, version == PmmStream::V1 ? "pmm-v1-load-tail" : "pmm-load-tail");
    PostViewRefresh(&app);
}

void ResetFailedScene(MMDApp& app, SceneReadResult result) {
    ResetAppState(&app);
    if (result != SceneReadResult::AccessoryLoadFailed)
        HandleWindowSize(&app);
}

} // namespace mikudancestudio::pmm_io
