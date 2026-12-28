#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <CommCtrl.h>
#include <d3d9.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "../model/accessory_transform.hpp"
#include "parent_bones.hpp"
#include "mikudancestudio/accessory_layout.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "../app/scene_tracks.hpp"
#include "slider_position.hpp"
#include "../model/global_key_track.hpp"
#include "panel_number.hpp"
#include "panel_input.hpp"

namespace mikudancestudio {
namespace {

// Porting-era trace under MIKUDANCESTUDIO_LIGHT_TRACE_DIR (CMake option
// MIKUDANCESTUDIO_DIAG, default OFF); the OFF stub keeps the call sites
// (including the cross-TU TraceSceneLightState) valid and inlines away to
// nothing.
#ifdef MIKUDANCESTUDIO_DIAG
void WriteLightTrace(MMDApp* app, const char* stage) {
    const char* directory = std::getenv("MIKUDANCESTUDIO_LIGHT_TRACE_DIR");
    if (directory == nullptr || directory[0] == '\0')
        return;
    char path[MAX_PATH];
    sprintf_s(path, "%s\\light_state.jsonl", directory);
    FILE* stream = nullptr;
    if (fopen_s(&stream, path, "ab") != 0 || stream == nullptr)
        return;
    const D3DLIGHT9& light = app->SceneLight();
    std::fprintf(stream,
                 "{\"stage\":\"%s\",\"type\":%u,\"direction\":[%.9g,%.9g,%.9g],"
                 "\"specular\":[%.9g,%.9g,%.9g],\"ambient\":[%.9g,%.9g,%.9g]}\\n",
                 stage, static_cast<unsigned>(light.Type), light.Direction.x, light.Direction.y,
                 light.Direction.z, light.Specular.r, light.Specular.g, light.Specular.b,
                 light.Ambient.r, light.Ambient.g, light.Ambient.b);
    fclose(stream);
}
#else
inline void WriteLightTrace(MMDApp*, const char*) {
}
#endif

using panel::ReplaceEditText;

} // namespace

void TraceSceneLightState(MMDApp* app, const char* stage) {
    if (app != nullptr)
        WriteLightTrace(app, stage);
}

void ShowCameraFov(MMDApp& app) {
    const int fov = static_cast<int>(app.CameraFov());
    SendDlgItemMessageA(app.MainWindow(), panel::kFovSlider, TBM_SETPOS, TRUE, fov);
    char text[20];
    sprintf_s(text, "%3d", fov);
    ReplaceEditText(app.MainWindow(), panel::kFovEdit, text);
}

void RefreshCameraPanel(MMDApp& app) {
    ShowCameraFov(app);
    const HWND main = app.MainWindow();
    const int slot = app.CameraParentModel();
    const auto* model = slot >= 0 && slot < kModelSlotCount ? app.ModelSlot(slot) : nullptr;
    SendDlgItemMessageA(main, panel::kMainComboNormal, CB_SETCURSEL,
                        model ? model->comboSelIndex : 0, 0);
    const int bone = app.CameraParentBone();
    if (model && model->boneTable && bone >= 0 && static_cast<unsigned>(bone) < model->boneCount)
        SelectParentBoneByName(GetDlgItem(main, panel::kBoneRegisterCombo),
                               model->boneTable[bone], true);
    CheckDlgButton(main, panel::kPerspectiveCheckbox,
                   app.CameraPerspective() ? BST_UNCHECKED : BST_CHECKED);
}

void RefreshLightPanel(MMDApp* app) {
    if (!app || !app->LightKeys())
        return;
    const std::uint32_t frame = app->CurrentFrame();
    const auto* keys = app->LightKeys();
    timeline::ApplyLight(*app, keys[mdl::FindKeyAtOrAfter(keys, frame)], frame);
    TraceSceneLightState(app, "timeline-light-refresh");

    const HWND main = app->MainWindow();
    const float* color = app->LightColor();
    const float* direction = app->LightDirection();
    for (int i = 0; i < 3; ++i)
        SendDlgItemMessageA(main, panel::kLightColorSliderR + i, TBM_SETPOS, TRUE,
                            static_cast<int>(color[i] * 256.0f));
    for (int i = 0; i < 3; ++i)
        SendDlgItemMessageA(main, panel::kLightDirSliderX + i, TBM_SETPOS, TRUE,
                            SliderPositionInHundredths(direction[i]));

    char text[32];
    for (int i = 0; i < 3; ++i) {
        sprintf_s(text, "%3d", static_cast<int>(color[i] * 256.0f));
        ReplaceEditText(main, panel::kLightColorEditR + i, text);
    }
    for (int i = 0; i < 3; ++i) {
        sprintf_s(text, "%+3.1f", PanelDecimal(direction[i]));
        ReplaceEditText(main, panel::kLightDirEditX + i, text);
    }
}

void SetSelfShadowDistanceControls(HWND window, float distance) {
#if defined(_M_X64)
    const float rawRange = 10000.0f - distance * 100000.0f;
#else
    const double rawRange = 10000.0 - distance * 100000.0;
#endif
    int range = static_cast<int>(rawRange);
    const float displayRange = static_cast<float>(rawRange);
    if (displayRange - static_cast<decltype(rawRange)>(range) >= 0.5f)
        ++range;

    SendMessageA(GetDlgItem(window, panel::kSelfShadowRangeSlider), TBM_SETPOS, TRUE, range);
    char text[0x34];
    sprintf_s(text, sizeof(text), "%d", range);
    SetWindowTextA(GetDlgItem(window, panel::kSelfShadowRangeEdit), text);
}

void CommitSelfShadowRange(MMDApp& app, HWND window) {
    char text[8]{};
    GetWindowTextA(GetDlgItem(window, panel::kSelfShadowRangeEdit), text, sizeof text);
    const float range = static_cast<float>(std::atof(text));
    const float remaining = 10000.0f - range;
    app.ShadowDistance() = remaining / 100000.0f;
    SendMessageA(GetDlgItem(window, panel::kSelfShadowRangeSlider), TBM_SETPOS, TRUE,
                 static_cast<int>(range));
}

void RefreshSelfShadowPanel(MMDApp* app) {
    if (!app || !app->ShadowKeys())
        return;
    const std::uint32_t frame = app->CurrentFrame();
    const auto* keys = app->ShadowKeys();
    timeline::ApplySelfShadow(*app, keys[mdl::FindKeyAtOrAfter(keys, frame)], frame);

    const HWND main = app->MainWindow();
    SetSelfShadowDistanceControls(main, app->ShadowDistance());
    const int mode = app->SelfShadowMode();
    SendMessageA(GetDlgItem(main, panel::kEditOffCheckbox), BM_SETCHECK,
                 mode == 0 ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageA(GetDlgItem(main, panel::kEditMode1Checkbox), BM_SETCHECK,
                 mode == 1 ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageA(GetDlgItem(main, panel::kEditMode2Checkbox), BM_SETCHECK,
                 mode != 0 && mode != 1 ? BST_CHECKED : BST_UNCHECKED, 0);
}

void ApplyGravityTrack(MMDApp* app) {
    if (!app || !app->GravityKeys())
        return;
    const std::uint32_t frame = app->CurrentFrame();
    const auto* keys = app->GravityKeys();
    timeline::ApplyGravity(*app, keys[mdl::FindKeyAtOrAfter(keys, frame)], frame);
    if (HWND dialog = app->GravitySettingDialog())
        RefreshGravityControls(*app, dialog);
}

void SyncAccessoryEditPanel(MMDApp* app) {
    if (app == nullptr)
        return;
    const std::uint8_t selected = app->state.selectedAccessorySlot;
    mdl::AccessoryRecord* accessory = app->AccessorySlot(selected);
    if (accessory == nullptr)
        return;

    const HWND main = app->state.hwnd;
    HWND modelCombo = GetDlgItem(main, panel::kMainComboGround);
    const LRESULT oldModel = SendMessageA(modelCombo, CB_GETCURSEL, 0, 0);
    const mdl::ModelRecord* parentModel = AccessoryParentModel(*app, *accessory);
    // The stored parent is a model slot; the control contains model order.
    const int parentComboIndex = parentModel != nullptr ? parentModel->comboSelIndex : 0;
    if (oldModel != parentComboIndex) {
        HWND boneCombo = GetDlgItem(main, panel::kAttachBoneCombo);
        SendMessageA(boneCombo, CB_RESETCONTENT, 0, 0);
        if (parentModel) {
            AppendParentBones(boneCombo, *parentModel, false);
            SendMessageA(modelCombo, CB_SETCURSEL, parentComboIndex, 0);
        } else if (accessory->parentModel < 0) {
            SendMessageA(modelCombo, CB_SETCURSEL, 0, 0);
        }
    }

    const int boneIndex = accessory->parentBone;
    if (parentModel && parentModel->boneTable && boneIndex >= 0 &&
        static_cast<std::uint32_t>(boneIndex) < parentModel->boneCount) {
        const char* wanted = parentModel->boneTable[boneIndex].name;
        HWND boneCombo = GetDlgItem(main, panel::kAttachBoneCombo);
        char actual[108]{};
        const LRESULT current = SendMessageA(boneCombo, CB_GETCURSEL, 0, 0);
        if (current >= 0)
            SendMessageA(boneCombo, CB_GETLBTEXT, current, reinterpret_cast<LPARAM>(actual));
        if (current < 0 || std::strcmp(wanted, actual) != 0) {
            const LRESULT count = SendMessageA(boneCombo, CB_GETCOUNT, 0, 0);
            for (LRESULT i = 0; i < count; ++i) {
                SendMessageA(boneCombo, CB_GETLBTEXT, i, reinterpret_cast<LPARAM>(actual));
                if (std::strcmp(wanted, actual) == 0) {
                    SendMessageA(boneCombo, CB_SETCURSEL, i, 0);
                    break;
                }
            }
        }
    }

    SendMessageA(GetDlgItem(main, panel::kAccessoryVisibleCheckbox), BM_SETCHECK,
                 accessory->visible != 0 ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageA(GetDlgItem(main, panel::kAccessoryAddBlendCheckbox), BM_SETCHECK,
                 accessory->additiveBlend != 0 ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageA(GetDlgItem(main, panel::kAccessoryShadowCheckbox), BM_SETCHECK,
                 accessory->shadowEnabled != 0 ? BST_CHECKED : BST_UNCHECKED, 0);

    char text[104];
    for (int lane = 0; lane < 3; ++lane) {
        sprintf_s(text, sizeof(text), "%3.4f", PanelDecimal(accessory->position[lane]));
        ReplaceEditText(main, panel::kAccPosXEdit + lane, text);
#if defined(_M_X64)
        // Original x64: divss, mulss, then conversion for the printf argument.
        const float degrees = accessory->rotation[lane] / 3.141592025756836f * 180.0f;
#else
        const double degrees =
            static_cast<double>(accessory->rotation[lane]) / 3.141592025756836 * 180.0;
#endif
        sprintf_s(text, sizeof(text), "%3.4f", PanelDecimal(degrees));
        ReplaceEditText(main, panel::kAccRotXEdit + lane, text);
    }
    sprintf_s(text, sizeof(text), "%3.4f", PanelDecimal(accessory->scale));
    ReplaceEditText(main, panel::kAccScaleEdit, text);
    sprintf_s(text, sizeof(text), "%3.2f", PanelDecimal(accessory->opacity));
    ReplaceEditText(main, panel::kAccOpacityEdit, text);
}

void RestoreLoadedAccessorySelection(MMDApp& app) {
    const auto slot = app.SelectedAccessorySlot();
    if (slot >= mdl::kAccessorySlotCount)
        return;
    const auto* accessory = app.AccessorySlot(slot);
    if (!accessory)
        return;

    const HWND main = app.MainWindow();
    SendDlgItemMessageA(main, panel::kAccessoryCombo, CB_SETCURSEL, accessory->order, 0);
    if (const auto* parent = AccessoryParentModel(app, *accessory))
        AppendParentBones(GetDlgItem(main, panel::kAttachBoneCombo), *parent, false);
    SyncAccessoryEditPanel(&app);
}

} // namespace mikudancestudio
