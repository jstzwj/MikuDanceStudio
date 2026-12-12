// ===========================================================================
// Timeline-driven Light / Self Shadow panel refresh.
//   0x00411070  RefreshLightPanel: evaluate the light key
//               list and synchronize controls 455..466
//   0x00411B90  RefreshSelfShadowPanel: evaluate the shadow
//               key list and synchronize controls 560..564
//   0x004134E0  SyncAccessoryEditPanel: reload the accessory
//               edit controls 474..486 from the selected accessory
// ===========================================================================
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
#include "mikudancestudio/accessory_layout.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "../app/timeline_interpolation.hpp"
#include "../model/global_key_track.hpp"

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

void ReplaceEditText(HWND main, int id, const char* text) {
    HWND edit = GetDlgItem(main, id);
    const LRESULT length = GetWindowTextLengthA(edit);
    SendMessageA(edit, EM_SETSEL, 0, length);
    SendMessageA(edit, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(text));
}

const mdl::ModelRecord* AccessoryParentModel(const MMDApp& app, const mdl::AccessoryRecord& accessory) {
    const int slot = accessory.parentModel;
    return slot >= 0 && slot < kModelSlotCount ? app.ModelSlot(slot) : nullptr;
}

void AppendAccessoryParentBones(HWND combo, const mdl::ModelRecord& model) {
    for (std::uint32_t i = 0; i < model.boneCount; ++i) {
        const auto& bone = model.boneTable[i];
        if (bone.type < mdl::BoneType::InertTip || bone.type == mdl::BoneType::FixedAxis)
            SendMessageA(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(bone.name));
    }
}

void FormatLegacyOneDecimal(char* text, std::size_t size, float value) {
    const double magnitude = std::floor(std::fabs(static_cast<double>(value)) * 10.0 + 0.5) / 10.0;
    const double rounded = std::signbit(value) ? -magnitude : magnitude;
    sprintf_s(text, size, "%+3.1f", rounded);
}

} // namespace

void TraceSceneLightState(MMDApp* app, const char* stage) {
    if (app != nullptr)
        WriteLightTrace(app, stage);
}

// VA 0x00411070
void RefreshLightPanel(MMDApp* app) {
    if (app == nullptr)
        return;
    const mdl::LightKey* keys = app->LightKeys();
    if (keys == nullptr)
        return;

    const std::uint32_t frame = app->state.currentFrame;
    const mdl::LightKey& right = keys[mdl::FindKeyAtOrAfter(keys, frame)];

    float direction[3];
    float color[3];
    if (right.frame <= frame) {
        std::memcpy(direction, right.direction, sizeof direction);
        std::memcpy(color, right.color, sizeof color);
    } else {
        const mdl::LightKey& left = keys[right.previous];
#if defined(_M_X64)
        const float amount = static_cast<float>(frame - left.frame) /
                             static_cast<float>(right.frame - left.frame);
#else
        const float amount = static_cast<float>(static_cast<double>(frame - left.frame) /
                                                (right.frame - left.frame));
#endif
        InterpolateLightKeys(left, right, amount, direction, color);
    }

    std::memcpy(app->LightDirection(), direction, sizeof(direction));
    std::memcpy(app->LightColor(), color, sizeof(color));
    app->ApplyTimelineLightState();

    // Original 0x411201..0x41121F: IDirect3DDevice9::SetLight(0,
    // reinterpret_cast<D3DLIGHT9*>(app+0x9E180)).
    D3DRenderer* wrapper = app->Renderer();
    if (wrapper != nullptr) {
        IDirect3DDevice9* device = wrapper->device;
        if (device != nullptr)
            device->SetLight(0, &app->SceneLight());
    }
    TraceSceneLightState(app, "timeline-light-refresh");

    const HWND main = app->state.hwnd;
    char text[0x34];
    for (int lane = 0; lane < 3; ++lane) {
        SendMessageA(GetDlgItem(main, panel::kLightColorSliderR + lane), TBM_SETPOS, TRUE,
                     static_cast<LPARAM>(static_cast<int>(color[lane] * 256.0f)));
        SendMessageA(GetDlgItem(main, panel::kLightDirSliderX + lane), TBM_SETPOS, TRUE,
                     static_cast<LPARAM>(static_cast<int>(direction[lane] * 100.0f)));

        sprintf_s(text, sizeof(text), "%3d", static_cast<int>(color[lane] * 256.0f));
        ReplaceEditText(main, panel::kLightColorEditR + lane, text);
        FormatLegacyOneDecimal(text, sizeof(text), direction[lane]);
        ReplaceEditText(main, panel::kLightDirEditX + lane, text);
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

// VA 0x00411B90
void RefreshSelfShadowPanel(MMDApp* app) {
    if (app == nullptr)
        return;
    const mdl::SelfShadowKey* keys = app->ShadowKeys();
    if (keys == nullptr)
        return;

    const std::uint32_t frame = app->state.currentFrame;
    std::uint32_t index = mdl::FindKeyAtOrAfter(keys, frame);
    if (keys[index].frame > frame)
        index = keys[index].previous;

    const mdl::SelfShadowKey& key = keys[index];
    app->SelfShadowMode() = static_cast<std::int8_t>(key.mode);
    app->ShadowDistance() = key.distance;

    const HWND main = app->state.hwnd;
    SetSelfShadowDistanceControls(main, key.distance);

    const int mode = app->SelfShadowMode();
    SendMessageA(GetDlgItem(main, panel::kEditOffCheckbox), BM_SETCHECK,
                 mode == 0 ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageA(GetDlgItem(main, panel::kEditMode1Checkbox), BM_SETCHECK,
                 mode == 1 ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageA(GetDlgItem(main, panel::kEditMode2Checkbox), BM_SETCHECK,
                 mode != 0 && mode != 1 ? BST_CHECKED : BST_UNCHECKED, 0);
}

// VA 0x004134E0 - reload the accessory edit panel
// (combos 474/475 + checkboxes 476/477/486 + pos/rot/scale/opacity edits)
// from the selected accessory slot.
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
            AppendAccessoryParentBones(boneCombo, *parentModel);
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
        sprintf_s(text, sizeof(text), "%3.4f", static_cast<double>(accessory->position[lane]));
        ReplaceEditText(main, panel::kAccPosXEdit + lane, text);
#if defined(_M_X64)
        // Original x64: divss, mulss, then conversion for the printf argument.
        const float degrees = accessory->rotation[lane] / 3.141592025756836f * 180.0f;
#else
        const double degrees =
            static_cast<double>(accessory->rotation[lane]) / 3.141592025756836 * 180.0;
#endif
        sprintf_s(text, sizeof(text), "%3.4f", degrees);
        ReplaceEditText(main, panel::kAccRotXEdit + lane, text);
    }
    sprintf_s(text, sizeof(text), "%3.4f", static_cast<double>(accessory->scale));
    ReplaceEditText(main, panel::kAccScaleEdit, text);
    sprintf_s(text, sizeof(text), "%3.2f", static_cast<double>(accessory->opacity));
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
        AppendAccessoryParentBones(GetDlgItem(main, panel::kAttachBoneCombo), *parent);
    SyncAccessoryEditPanel(&app);
}

} // namespace mikudancestudio
