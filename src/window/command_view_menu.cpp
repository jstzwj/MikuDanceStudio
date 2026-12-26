#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "../app/image_capture.hpp"
#include "file_dialog.hpp"
#include "window_commands.hpp"
#include "menu_state.hpp"
#include "mikudancestudio/dialog_resources.h"
#include "mikudancestudio/menu_commands.h"
#include <Windows.h>
#include <commctrl.h>
#include <commdlg.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>

#include "mikudancestudio/charset_conv.hpp"
#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/accessory_layout.hpp"
#include "mikudancestudio/global_key_layout.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "window_timers.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/panel_controls.hpp"

#include "btBulletDynamicsCommon.h"

#include "dialog_scaffold.hpp"
#include "enhanced_model_messages.hpp"

namespace mikudancestudio {

// ---- dialog helpers moved to dedicated TUs (original VAs kept) ----------
// physics-model editor (menu 262, dialog 0x2AC): physics_model_dialog.cpp
void AddRigidBody(HWND hDlg);                                         // VA 0x0045F480
LRESULT CALLBACK PhysicsEditSubclassProc(HWND, UINT, WPARAM, LPARAM); // VA 0x0041EC50
void InitPhysicsModelDialog(HWND hDlg);                               // VA 0x0045F670
void CollectBodyEdits(MMDApp* app);                                   // VA 0x0041FF30
void CollectJointEdits(MMDApp* app);                                  // VA 0x004204F0
void AddJoint(HWND hDlg);                                             // VA 0x0043CA50
void ApplyBodyRecordToEdits(HWND hDlg, int idx);                      // VA 0x0043CCD0
void ApplyJointRecordToEdits(HWND hDlg, int idx);                     // VA 0x004214A0
void FlipPhysicsDialogPage(HWND hDlg, int flag);                      // VA 0x00421C20
void UpdateShapeControls(HWND hDlg, int mode, int idx);               // VA 0x00421CE0
void CommitPhysicsEdits(HWND hDlg);                                   // VA 0x004220F0
void PickPivotBone(HWND hDlg);                                        // VA 0x00420DC0
INT_PTR CALLBACK PhysicsModelDlgProc(HWND, UINT, WPARAM, LPARAM);     // VA 0x00465020
// enhance-model IO (toon collect / save model): enhance_model_io.cpp
int CollectToonFileNames(HWND hDlg); // VA 0x0041EA20
// (SaveEnhancedModel / SetModelColor declared in ported_funcs.hpp; RefreshMenuLanguage below)
void RefreshMenuLanguage(MMDApp* app); // VA 0x0040B5A0
// misc dialog bodies: misc_dialogs.cpp
void ApplyCameraFrameScaleAdd(MMDApp* app, HWND hDlg); // VA 0x0043DAD0
void ApplyBoneFrameScaleAdd(MMDApp* app, HWND hDlg);   // VA 0x0043E000
void ApplyMorphScaleAdd(MMDApp* app, HWND hDlg);       // VA 0x0043E680
void ApplyPhysicsOnOff(int on);                        // VA 0x004403C0

namespace {

constexpr float kNumericInputPi = 3.141592f;
// Camera confirmation uses a slightly different scale in both editions of MMD.
constexpr float kCameraInputPi = 3.141595f;
constexpr float kAngleEpsilon = 1.0e-6f;

#if defined(_M_IX86)
using DialogAngle = double;
#else
using DialogAngle = float;
#endif

float DialogDegrees(float radians, DialogAngle pi) {
    return static_cast<float>(radians / pi * 180);
}

float DialogRadians(float degrees, DialogAngle pi) {
    return static_cast<float>(degrees * pi / 180);
}

// Active model = slot array at app+0x780 indexed by byte app+0x910.
bool ToggleMenuCheck(HWND window, UINT command) {
    const auto menu = GetMenu(window);
    const bool enabled = !(GetMenuState(menu, command, MF_BYCOMMAND) & MF_CHECKED);
    menu::Check(menu, command, enabled);
    return enabled;
}

// Shared tail of cases 300/302 (0x48A805): D3DXQuaternionRotationMatrix of
// the current bone's quaternion from `m`, frameFlag[curBone] = 1,
// dirty = 1, PostViewRefresh.
void BoneRotationWriteback(MMDApp* app, const d3dx::D3DXMATRIXF& m) {
    mdl::ModelRecord* model = app->SelectedModel();
    const std::int32_t cur = model->selectedBone;
    mdl::BoneRecord* const bones = model->boneTable;
    float quat[4];
    d3dx::Api::quatFromMatrix(quat, &m);
    std::memcpy(bones[cur].rotQuat, quat, sizeof(quat));
    model->bonePhysicsState[cur] = 1;
    app->SceneModified() = 1;
    PostViewRefresh(app);
}

// ---------------------------------------------------------------------------
// Dialog procedures of this family, ported from the MikuMikuDance.exe
// decompilation (each carries its original VA).  They reach the app state via
// the global g_Block and share the rotation temp floats app+0xA0B28..0xA0B40.
// ---------------------------------------------------------------------------

// ---- JP strings, byte-exact Shift-JIS as in the binary ------------------
// 0x52F5E0: "About the physics engine"
static const char kCaptionPhysEngineJp[] =
    "\x95\xA8\x97\x9D\x83\x47\x83\x93\x83\x57\x83\x93\x82\xC9\x82\xC2"
    "\x82\xA2\x82\xC4";
// ---- dialog helpers retained in this translation unit ----------------------

// VA 0x0041E9C0 - enhance-model dialog init: mirrors the ten 100-byte SJIS
// toon texture file-name slots of the active model (+0x33D8) into edits 709..718.
void FillToonTextureEdits(MMDApp* app, HWND hDlg) { // VA 0x0041E9C0
    mdl::ModelRecord* model = app->SelectedModel();
    for (int i = 0; i < 10; ++i)
        SendMessageA(GetDlgItem(hDlg, panel::kToon01Edit + i), EM_REPLACESEL, 0,
                     reinterpret_cast<LPARAM>(model->pmdToonFileNames[i]));
}

// ---- JP strings of the dialogs, byte-exact -------------------------------
// 0x52E628: "ON (X mark)" (SJIS 0x88F3 = mark); 0x52E624: "OFF".
static const char kOnXMarkJp[] = "ON (X\x88\xF3)";
static const char kOff[] = "OFF";
// "fine shadow mode" notice (x64 0x7FF7CB54D6A0 / 0x7FF7CB54D6B0): JP
// caption = the Fshadow button's two-kanji label + "モード"; JP text =
// "This command has been replaced by the '<Fshadow label>' button at the upper right of the screen"
// (SJIS, byte-exact).
static const char kCaptionFineShadowJp[] = "\x94\xFC\x89\x65\x83\x82\x81\x5B\x83\x68";
static const char kMsgFineShadowJp[] =
    "\x82\xB1\x82\xCC\x89\x42\x82\xB5\x83\x52\x83\x7D\x83\x93\x83\x68\x82\xCD"
    "\x89\xE6\x96\xCA\x89\x45\x8F\xE3\x82\xCC\x81\x75\x94\xFC\x81\x40\x89\x65"
    "\x81\x76\x83\x7B\x83\x5E\x83\x93\x82\xC9\x8E\xE6\x82\xC1\x82\xC4\x95\xCF"
    "\x82\xED\x82\xE8\x82\xDC\x82\xB5\x82\xBD";

// ===========================================================================
// 0x44D3F0 - case 251 bone-frame multiply dialog (template caption
// "multiply of bone position-angle" / bone-frame position/angle correction; 0x294 EN /
// 0x27C JP).  WM_INITDIALOG: top-most the dialog when the accessory column
// exists (app+0xA0D38), prefill the 12 edit boxes 686..697 (even columns
// "1.0", odd columns "0.0" via EM_REPLACESEL), focus 686 and select all.
// WM_COMMAND: id 1 -> sub_43E000 apply + EndDialog(1); id 2 -> EndDialog(2).
// Reference: MikuMikuDance.exe sub_44D3F0.
// ===========================================================================
INT_PTR CALLBACK BoneFrameMultiplyDlgProc(HWND hDlg, UINT msg, WPARAM wParam,
                                          LPARAM lParam) { // VA 0x0044D3F0
    (void)lParam;
    if (msg == WM_INITDIALOG) {
        MMDApp* app = g_Block;
        MakeDialogTopmostIfRequested(app, hDlg);
        for (int i = 0; i < 12; i += 2) {
            PrefillEdit(hDlg, panel::kBoneMulPosXScaleEdit + i, "1.0");
        }
        for (int j = 0; j < 12; j += 2) {
            PrefillEdit(hDlg, panel::kBoneMulPosXOffsetEdit + j, "0.0");
        }
        SelectAllEdit(hDlg, panel::kBoneMulPosXScaleEdit);
        return 0;
    }
    if (msg == WM_COMMAND) {
        const WORD id = LOWORD(wParam);
        if (id == IDOK) {
            ApplyBoneFrameScaleAdd(g_Block, hDlg); // 0x43E000
            EndDialog(hDlg, IDOK);
            return 0;
        }
        if (id == IDCANCEL) {
            EndDialog(hDlg, IDCANCEL);
            return 0;
        }
    }
    return 0;
}

// ===========================================================================
// 0x44D510 - case 252 facial-multiply dialog (template caption "multiply of
// facial expression" / morph magnitude correction; 0x295 EN / 0x283 JP).
// WM_INITDIALOG: same top-most gate, but only edits 686 ("1.0") and 687
// ("0.0") are prefilled; focus 686 + select all.
// WM_COMMAND: id 1 -> sub_43E680 apply + EndDialog(1); id 2 -> EndDialog(2).
// Reference: MikuMikuDance.exe sub_44D510.
// ===========================================================================
INT_PTR CALLBACK FacialMultiplyDlgProc(HWND hDlg, UINT msg, WPARAM wParam,
                                       LPARAM lParam) { // VA 0x0044D510
    (void)lParam;
    if (msg == WM_INITDIALOG) {
        MMDApp* app = g_Block;
        MakeDialogTopmostIfRequested(app, hDlg);
        PrefillEdit(hDlg, panel::kMorphMulScaleEdit, "1.0");
        PrefillEdit(hDlg, panel::kMorphMulOffsetEdit, "0.0");
        SelectAllEdit(hDlg, panel::kMorphMulScaleEdit);
        return 0;
    }
    if (msg == WM_COMMAND) {
        const WORD id = LOWORD(wParam);
        if (id == IDOK) {
            ApplyMorphScaleAdd(g_Block, hDlg); // 0x43E680
            EndDialog(hDlg, IDOK);
            return 0;
        }
        if (id == IDCANCEL) {
            EndDialog(hDlg, IDCANCEL);
            return 0;
        }
    }
    return 0;
}

// ===========================================================================
// 0x43C9A0 - case 261 "enhance model" dialog (template caption "toon
// texture" / トゥーンテクスチャ; 0x2AA EN / 0x2A9 JP).
// WM_INITDIALOG: top-most gate + sub_41E9C0 init.
// WM_COMMAND: id 1 -> EndDialog(1) when sub_41EA20 succeeds else EndDialog(2);
// id 2 -> EndDialog(2).
// Reference: MikuMikuDance.exe sub_43C9A0.
// ===========================================================================
INT_PTR CALLBACK EnhanceModelDlgProc(HWND hDlg, UINT msg, WPARAM wParam,
                                     LPARAM lParam) { // VA 0x0043C9A0
    (void)lParam;
    if (msg == WM_INITDIALOG) {
        MMDApp* app = g_Block;
        MakeDialogTopmostIfRequested(app, hDlg);
        FillToonTextureEdits(app, hDlg); // 0x41E9C0
        return 0;
    }
    if (msg != WM_COMMAND) {
        return 0;
    }
    const WORD id = LOWORD(wParam);
    if (id == IDOK) {
        if (CollectToonFileNames(hDlg) != 0) { // 0x41EA20
            EndDialog(hDlg, IDOK);
        } else {
            EndDialog(hDlg, IDCANCEL);
        }
        return 0;
    }
    if (id == IDCANCEL) {
        EndDialog(hDlg, IDCANCEL);
        return 0;
    }
    return 0;
}

// ===========================================================================
// 0x461CE0 - case 275 physics ON/OFF frame dialog (template caption "change
// physics ON/OFF frame" / physics ON/OFF frame conversion; 0x32D EN / 0x32C JP).
// WM_INITDIALOG: CB_RESETCONTENT(669), CB_ADDSTRING "ON (X mark)" / JP
// "ON (X mark)" then "OFF", CB_SETCURSEL(0). WM_COMMAND: id 1 -> sub_4403C0
// (CB_GETCURSEL != 0) then EndDialog(1); id 2 -> EndDialog(1) as well (the
// caller of case 275 never inspects the result).
// Reference: MikuMikuDance.exe sub_461CE0.
// ===========================================================================
INT_PTR CALLBACK PhysicsOnOffFrameDlgProc(HWND hDlg, UINT msg, WPARAM wParam,
                                          LPARAM lParam) { // VA 0x00461CE0
    (void)lParam;
    if (msg == WM_INITDIALOG) {
        SendMessageA(GetDlgItem(hDlg, panel::kBoneNameCombo), CB_RESETCONTENT, 0, 0);
        const char* first = g_Block->state.englishUI != 0 ? "ON (X mark)" : kOnXMarkJp;
        SendMessageA(GetDlgItem(hDlg, panel::kBoneNameCombo), CB_ADDSTRING, 0, (LPARAM)first);
        SendMessageA(GetDlgItem(hDlg, panel::kBoneNameCombo), CB_ADDSTRING, 0, (LPARAM)kOff);
        SendMessageA(GetDlgItem(hDlg, panel::kBoneNameCombo), CB_SETCURSEL, 0, 0);
        return 0;
    }
    if (msg == WM_COMMAND) {
        const WORD id = LOWORD(wParam);
        if (id == IDOK) {
            if (SendMessageA(GetDlgItem(hDlg, panel::kBoneNameCombo), CB_GETCURSEL, 0, 0) != 0) {
                ApplyPhysicsOnOff(1); // 0x4403C0
            } else {
                ApplyPhysicsOnOff(0); // 0x4403C0
            }
            EndDialog(hDlg, IDOK);
            return 0;
        }
        if (id == IDCANCEL) {
            EndDialog(hDlg, IDOK);
            return 0;
        }
    }
    return 0;
}

// ===========================================================================
template <int FieldCount>
INT_PTR CALLBACK NumericInputDlgProc(HWND dialog, UINT message, WPARAM wParam, LPARAM) {
    constexpr int edits[] = {panel::kNumInputPosXEdit, panel::kNumInputPosYEdit,
                             panel::kNumInputPosZEdit, panel::kNumInputRotXEdit,
                             panel::kNumInputRotYEdit, panel::kNumInputRotZEdit,
                             panel::kNumInputDistEdit};
    if (message == WM_INITDIALOG) {
        MakeDialogTopmostIfRequested(g_Block, dialog);
        for (int i = 0; i < FieldCount; ++i) {
            char text[20];
            sprintf_s(text, "%7.3f", static_cast<double>(g_Block->RotationDialogTemp(i)));
            PrefillEdit(dialog, edits[i], text);
        }
        SelectAllEdit(dialog, edits[0]);
    } else if (message == WM_COMMAND) {
        switch (wParam) {
        case IDOK:
            for (int i = 0; i < FieldCount; ++i)
                g_Block->RotationDialogTemp(i) = ReadFloatFromEdit(dialog, edits[i]);
            EndDialog(dialog, IDOK);
            break;
        case IDCANCEL:
            EndDialog(dialog, IDCANCEL);
            break;
        }
    }
    return FALSE;
}

void EditCameraNumericInput(MMDApp* app, HWND owner, HINSTANCE instance, int resource) {
    auto& input = app->NumericInput();
    std::copy_n(app->CameraPosition(), 3, input.position);
    input.rotation[0] = DialogDegrees(app->CameraPitch(), -kNumericInputPi);
    input.rotation[1] = DialogDegrees(app->CameraYaw(), kNumericInputPi);
    input.rotation[2] = DialogDegrees(app->CameraRoll(), kNumericInputPi);
    input.distance = -app->CameraDistance();

    if (DialogBoxParamA(instance, MAKEINTRESOURCEA(resource), owner, NumericInputDlgProc<7>, 0) ==
        IDCANCEL)
        return;

    std::copy_n(input.position, 3, app->CameraPosition());
    app->CameraPitch() = DialogRadians(input.rotation[0], -kCameraInputPi);
    app->CameraYaw() = DialogRadians(input.rotation[1], kCameraInputPi);
    app->CameraRoll() = DialogRadians(input.rotation[2], kCameraInputPi);
    app->CameraDistance() = -input.distance;
    app->SceneModified() = 1;
    PostViewRefresh(app);
}

void EditBoneNumericInput(MMDApp* app, HWND owner, HINSTANCE instance, int resource) {
    mdl::ModelRecord* model = app->SelectedModel();
    if (model == nullptr || model->selectedBone == -1)
        return;

    const auto& bone = model->boneTable[model->selectedBone];
    auto& input = app->NumericInput();
    std::copy_n(bone.trans, 3, input.position);

    d3dx::D3DXMATRIXF rotation;
    d3dx::Api::matrixRotationQuaternion(&rotation, bone.rotQuat);
    const auto& m = rotation.m;
    auto& angles = input.rotation;
    angles[2] = static_cast<float>(std::atan2(DialogAngle(m[0][1]), DialogAngle(m[1][1])));
    angles[0] = static_cast<float>(std::asin(DialogAngle(-m[2][1])));
    angles[1] = static_cast<float>(std::atan2(DialogAngle(m[2][0]), DialogAngle(m[2][2])));
    if (std::fabs(static_cast<float>(std::cos(DialogAngle(angles[0])))) < kAngleEpsilon) {
        angles[2] += m[0][1] > 0.0f ? kNumericInputPi : -kNumericInputPi;
        angles[1] += m[2][0] > 0.0f ? kNumericInputPi : -kNumericInputPi;
    }
    for (float& angle : angles) {
        if (std::fabs(angle) < kAngleEpsilon)
            angle = 0.0f;
    }
    angles[0] = DialogDegrees(angles[0], kNumericInputPi);
    angles[1] = DialogDegrees(angles[1], -kNumericInputPi);
    angles[2] = DialogDegrees(angles[2], -kNumericInputPi);

    if (DialogBoxParamA(instance, MAKEINTRESOURCEA(resource), owner, NumericInputDlgProc<6>, 0) ==
        IDCANCEL)
        return;

    PushBoneEditUndo(app);
    model = app->SelectedModel();
    std::copy_n(input.position, 3, model->boneTable[model->selectedBone].trans);
    angles[0] = DialogRadians(angles[0], kNumericInputPi);
    angles[1] = DialogRadians(angles[1], -kNumericInputPi);
    angles[2] = DialogRadians(angles[2], -kNumericInputPi);
    d3dx::D3DXMATRIXF axis;
    d3dx::Api::rotZ(&rotation, angles[2]);
    d3dx::Api::rotX(&axis, angles[0]);
    d3dx::Api::multiply(&rotation, &rotation, &axis);
    d3dx::Api::rotY(&axis, angles[1]);
    d3dx::Api::multiply(&rotation, &rotation, &axis);
    BoneRotationWriteback(app, rotation);
}

} // namespace

// ===========================================================================
// "fine shadow mode" notice - the Ctrl+S branch of the 'S' letter hotkey
// (x64 main pump sub_7FF7CB4474F0 @ 0x7FF7CB44F625).
// ===========================================================================
// The branch is NOT a menu command case: it lives in the main pump's letter
// hotkey ladder (x86 0x4726B2, right after the 0x46FF02 key-poll call;
// ported in src/app/key_ladder.cpp, which calls this from its 'G' block).
// Original block:
//   gate: (GetFocus() == main window || separate-window byte 0x9FCDD) &&
//         letterKeyState[7] == 1 ('G' pressed this frame - the cell the
//         PollKey letter table assigns to 'g'/'G') &&
//         GetFocus() != the frame-number edit 0x22A
//   - Shift held (shiftModifierState == 3): toggle the byte at
//     x64 app+0xA1DC8 (shadow render-mode toggle; x86 twin VA unrecovered)
//   - Ctrl held (ctrlModifierState == 3, the "fine" modifier - NOT the
//     selection mode): THIS notice
//   - plain 'S': frame-number edit 0x22A read-back, seek and echo into
//     0x1A1 (same body as command case 553)
// EN: caption "fine shadow mode" (0x7FF7CB54D658), text "This command is
// changed for \"Fshadow\" button." (0x7FF7CB54D670); JP: byte_7FF7CB54D6A0 /
// byte_7FF7CB54D6B0 (constants above), gated by the English-UI byte.
// =========================================================================//
void FineShadowModeNotice(MMDApp* app) {
    const bool english = app->state.englishUI != 0;
    MessageBoxA(app->state.hwnd,
                english ? "This command is changed for \"Fshadow\" button." : kMsgFineShadowJp,
                english ? "fine shadow mode" : kCaptionFineShadowJp, 0);
}

void SetPhysicsFloor(MMDApp& app, bool enabled) {
    app.state.floorVisible = enabled;
    CheckMenuItem(GetMenu(app.MainWindow()), MDS_CMD_TOGGLE_PHYSICS_FLOOR,
                  enabled ? MF_CHECKED : MF_UNCHECKED);
    app.Physics()->groundBody->setCollisionFlags(enabled ? 1 : -1);
}

namespace {

void SetFrameRate(MMDApp& app, float limit) {
    app.state.fpsLimit = limit;
    menu::CheckFrameRate(GetMenu(app.MainWindow()), limit);
}

void SetCaptureMode(MMDApp& app, ScreenCaptureMode mode) {
    app.CaptureMode() = mode;
    menu::CheckCaptureMode(GetMenu(app.MainWindow()), mode);
}

void SetPlaybackPhysicsMode(MMDApp& app, HWND window, int mode) {
    app.PlaybackPhysicsMode() = mode;
    menu::CheckPhysicsMode(GetMenu(window), mode);
    for (int slot = 0; slot < kModelSlotCount; ++slot) {
        if (auto* model = app.ModelSlot(slot))
            ApplyModelBonePhysicsMode(model, mode);
    }
    if (mode != 0)
        app.PhysicsResetPending() = 1;
}

void SelectPhysicsBones(MMDApp& app) {
    if (app.CameraMode())
        return;
    auto* model = app.SelectedModel();
    if (!model)
        return;
    app.LetterKeyState(LetterKey::B) = 1;
    for (std::uint32_t bone = 0; bone < model->boneCount; ++bone) {
        model->boneSelection[bone] = model->boneTable[bone].hasRigidBody != 0;
        if (model->boneSelection[bone])
            model->selectedBone = bone;
    }
    RebuildTimelineTrackPanel(&app);
    InvalidateSelectionReadouts(&app);
}

void ChooseEdgeColor(MMDApp& app, HWND window) {
    app.LetterKeyState(LetterKey::B) = 1;
    app.state.enterKeyState = 1;
    auto& state = app.state;
    CHOOSECOLORA color{};
    color.lStructSize = sizeof color;
    color.hwndOwner = window;
    color.rgbResult =
        RGB(state.modelOutlineColorRed, state.modelOutlineColorGreen, state.modelOutlineColorBlue);
    color.lpCustColors = state.customColorTable;
    color.Flags = CC_RGBINIT | CC_FULLOPEN;
    if (!ChooseColorA(&color))
        return;

    state.modelOutlineColorRed = GetRValue(color.rgbResult);
    state.modelOutlineColorGreen = GetGValue(color.rgbResult);
    state.modelOutlineColorBlue = GetBValue(color.rgbResult);
    for (int slot = 0; slot < kModelSlotCount; ++slot) {
        if (auto* model = app.ModelSlot(slot))
            SetModelColor(model, state.modelOutlineColorRed, state.modelOutlineColorGreen,
                          state.modelOutlineColorBlue);
    }
}

} // namespace

bool CmdViewMenu(MMDApp* app, HWND hwnd, std::uint16_t id) {
    HINSTANCE hInst = static_cast<HINSTANCE>(app->HInstance());
    const bool english = app->state.englishUI != 0;

    switch (id) {
    case MDS_CMD_TOGGLE_INFORMATION:
        app->LetterKeyState(LetterKey::D) = 1;
        ToggleInformation(*app);
        CheckDlgButton(app->FloatingWindow() ? app->FloatingWindow() : hwnd, panel::kInfoCheckbox,
                       app->FpsOverlayEnabled());
        break;
    case MDS_CMD_TOGGLE_COORDINATE_AXIS:
        app->LetterKeyState(LetterKey::G) = 1;
        ToggleCoordinateAxis(*app);
        CheckDlgButton(app->FloatingWindow() ? app->FloatingWindow() : hwnd,
                       panel::kCoordAxisCheckbox, app->GroundGridEnabled());
        break;
    case MDS_CMD_TOGGLE_MODEL_TRANSPARENCY:
        app->LetterKeyState(LetterKey::V) = 1;
        ToggleModelTransparency(*app);
        break;
    case MDS_CMD_TOGGLE_BACKGROUND_VIDEO: {
        app->LetterKeyState(LetterKey::A) = 1;
        auto& enabled = app->state.aviBackgroundEnabled;
        if (enabled == 1 || app->state.aviStream) {
            enabled = enabled != 1;
            menu::Check(GetMenu(hwnd), id, enabled != 0);
        }
        break;
    }
    case MDS_CMD_TOGGLE_BACKGROUND_IMAGE:
        app->LetterKeyState(LetterKey::P) = 1;
        if (app->state.pictureBackgroundEnabled || app->PictureBackgroundTexture())
            menu::ToggleFlag(hwnd, id, app->state.pictureBackgroundEnabled);
        break;
    case MDS_CMD_TOGGLE_GROUND_SHADOW:
        app->LetterKeyState(LetterKey::S) = 1;
        menu::ToggleFlag(hwnd, id, app->state.groundShadowEnabled);
        break;
    case MDS_CMD_TOGGLE_CAMERA_TRACKING:
        ToggleCameraTracking(*app);
        break;
    case MDS_CMD_FPS_UNLIMITED:
        SetFrameRate(*app, 1000.0f);
        break;
    case MDS_CMD_FPS_30:
        SetFrameRate(*app, 30.0f);
        break;
    case MDS_CMD_FPS_60:
        SetFrameRate(*app, 60.0f);
        break;
    case MDS_CMD_SCREEN_CAPTURE_OFF:
        app->LetterKeyState(LetterKey::V) = 1;
        SetCaptureMode(*app, ScreenCaptureMode::Disabled);
        break;
    case MDS_CMD_SCREEN_CAPTURE_MODE_1:
        SetCaptureMode(*app, ScreenCaptureMode::FullFrame);
        break;
    case MDS_CMD_SCREEN_CAPTURE_MODE_2:
        SetCaptureMode(*app, ScreenCaptureMode::CropFourByThree);
        break;
    case MDS_CMD_SCREEN_CAPTURE_MODE_3:
        app->LetterKeyState(LetterKey::B) = 1;
        SetCaptureMode(*app, ScreenCaptureMode::BackgroundRefresh);
        break;
    case MDS_CMD_MULTIPLY_BONE_FRAMES:
        if (!app->CameraMode()) {
            app->state.enterKeyState = 1;
            DialogBoxParamA(hInst,
                            MAKEINTRESOURCEA(english ? MDS_DLG_BONE_FRAME_MULTIPLY_EN
                                                     : MDS_DLG_BONE_FRAME_MULTIPLY_JP),
                            hwnd, BoneFrameMultiplyDlgProc, 0);
        }
        break;
    case MDS_CMD_MULTIPLY_MORPH_FRAMES:
        if (!app->CameraMode()) {
            app->state.enterKeyState = 1;
            DialogBoxParamA(
                hInst,
                MAKEINTRESOURCEA(english ? MDS_DLG_MORPH_MULTIPLY_EN : MDS_DLG_MORPH_MULTIPLY_JP),
                hwnd, FacialMultiplyDlgProc, 0);
        }
        break;
    case MDS_CMD_EDGE_THICKNESS: {
        if (app->EdgeThicknessDialog() != nullptr) {
            break;
        }
        if (app->CameraMode() != 0) {
            break;
        }
        HWND dlg = CreateDialogParamA(
            hInst,
            MAKEINTRESOURCEA(english ? MDS_DLG_EDGE_THICKNESS_EN : MDS_DLG_EDGE_THICKNESS_JP), hwnd,
            EdgeThicknessDlgProc, 0);
        app->EdgeThicknessDialog() = dlg;
        ShowWindow(dlg, SW_SHOW);
        UpdateWindow(dlg);
        break;
    }
    case MDS_CMD_TOGGLE_GROUND_SHADOW_TRANSPARENCY:
        menu::ToggleFlag(hwnd, id, app->state.projectedShadowBlendEnabled);
        break;
    case MDS_CMD_EDIT_ENGLISH_NAMES: {
        if (app->EnglishNameDialog() != nullptr) {
            break;
        }
        if (app->CameraMode() != 0) {
            break;
        }
        HWND dlg = CreateDialogParamA(
            hInst, MAKEINTRESOURCEA(english ? MDS_DLG_ENGLISH_NAMES_EN : MDS_DLG_ENGLISH_NAMES_JP),
            hwnd, EnglishNameDlgProc, 0);
        app->EnglishNameDialog() = dlg;
        ShowWindow(dlg, SW_SHOW);
        UpdateWindow(dlg);
        break;
    }
    case MDS_CMD_TOGGLE_UI_LANGUAGE: {
        const std::uint8_t cur = app->state.englishUI;
        app->state.englishUI = (cur == 0) ? 1 : 0;
        LocalizeUI(app);
        RefreshMenuLanguage(app);
        break;
    }
    case MDS_CMD_TOON_TEXTURES: {
        if (app->CameraMode() != 0) {
            break;
        }
        app->state.enterKeyState = 1;
        const INT_PTR r = DialogBoxParamA(
            hInst, MAKEINTRESOURCEA(english ? MDS_DLG_TOON_TEXTURE_EN : MDS_DLG_TOON_TEXTURE_JP),
            hwnd, EnhanceModelDlgProc, 0);
        if (r == IDCANCEL) {
            break;
        }
        if (english) {
            MessageBoxA(hwnd,
                        "Please preserve the edit result as a new model by "
                        "'save enhanced model'.",
                        "enhance model", MB_TOPMOST);
        } else {
            MessageBoxA(hwnd, kMsgEnhanceModelJp, kCaptionEnhanceModelJp, MB_TOPMOST);
        }
        app->EnhancedModelDirty() = 1;
        break;
    }
    case MDS_CMD_PHYSICS_MODEL: {
        if (app->FrameCopyOrPhysicsDialog() != nullptr) {
            break;
        }
        if (app->CameraMode() != 0) {
            break;
        }
        app->LetterKeyState(LetterKey::B) = 1;
        app->state.enterKeyState = 1;
        HWND dlg = CreateDialogParamA(
            hInst, MAKEINTRESOURCEA(english ? MDS_DLG_PHYSICS_MODEL_EN : MDS_DLG_PHYSICS_MODEL_JP),
            hwnd, PhysicsModelDlgProc, 0);
        app->FrameCopyOrPhysicsDialog() = dlg;
        ShowWindow(dlg, SW_SHOW);
        UpdateWindow(dlg);
        break;
    }
    case MDS_CMD_SAVE_ENHANCED_MODEL: {
        app->LetterKeyState(LetterKey::P) = 1;
        app->state.enterKeyState = 1;
        files::Path path;
        if (files::ChooseOutput(*app, files::Output::Model, path))
            SaveEnhancedModel(app, path);
        break;
    }
    case MDS_CMD_TOGGLE_PHYSICS_BODIES:
        app->LetterKeyState(LetterKey::D) = 1;
        menu::ToggleFlag(hwnd, id, app->state.rigidBodyDisplayEnabled);
        break;
    case MDS_CMD_PHYSICS_ALWAYS:
        SetPlaybackPhysicsMode(*app, hwnd, 1);
        break;
    case MDS_CMD_PHYSICS_ON_OFF:
        SetPlaybackPhysicsMode(*app, hwnd, 2);
        break;
    case MDS_CMD_PHYSICS_TRACE:
        SetPlaybackPhysicsMode(*app, hwnd, 3);
        break;
    case MDS_CMD_PHYSICS_DISABLED:
        SetPlaybackPhysicsMode(*app, hwnd, 0);
        break;
    case MDS_CMD_GRAVITY_SETTINGS: {
        if (app->GravitySettingDialog() != 0) {
            break;
        }
        app->LetterKeyState(LetterKey::G) = 1;
        app->state.enterKeyState = 1;
        HWND dlg = CreateDialogParamA(
            hInst, MAKEINTRESOURCEA(english ? MDS_DLG_GRAVITY_EN : MDS_DLG_GRAVITY_JP), hwnd,
            GravitySettingDlgProc, 0);
        app->GravitySettingDialog() = dlg;
        ShowWindow(dlg, SW_SHOW);
        UpdateWindow(dlg);
        break;
    }
    case MDS_CMD_ABOUT_PHYSICS:
        app->LetterKeyState(LetterKey::A) = 1;
        MessageBoxA(hwnd, "Bullet Physics Library Ver.2.75\n\nhttp://www.bulletphysics.com/",
                    english ? "about physical engine" : kCaptionPhysEngineJp, MB_TOPMOST);
        break;
    case MDS_CMD_RESET_PHYSICS_BODIES:
        app->LetterKeyState(LetterKey::I) = 1;
        app->PhysicsResetPending() = 1;
        break;
    case MDS_CMD_TOGGLE_PLAYBACK_PHYSICS_ON_OFF:
        app->LetterKeyState(LetterKey::P) = 1;
        app->state.playbackAlwaysOnOffMode = ToggleMenuCheck(hwnd, id);
        break;
    case MDS_CMD_SELECT_PHYSICS_BONES:
        SelectPhysicsBones(*app);
        break;
    case MDS_CMD_SELECT_PHYSICS_ON_FRAMES: {
        if (app->CameraMode() != 0) {
            break;
        }
        app->LetterKeyState(LetterKey::X) = 1;
        if (auto* model = app->SelectedModel()) {
            mdl::SelectPhysicsOnBoneKeys(*model);
            PanelPaint(app);
        }
        break;
    }
    case MDS_CMD_TOGGLE_FRAME_PHYSICS:
        app->LetterKeyState(LetterKey::C) = 1;
        app->state.enterKeyState = 1;
        DialogBoxParamA(hInst,
                        MAKEINTRESOURCEA(english ? MDS_DLG_PHYSICS_FRAME_CONVERSION_EN
                                                 : MDS_DLG_PHYSICS_FRAME_CONVERSION_JP),
                        hwnd, PhysicsOnOffFrameDlgProc, 0);
        break;
    case MDS_CMD_RENDER_IMAGE: {
        app->LetterKeyState(LetterKey::B) = 1;
        app->state.enterKeyState = 1;
        files::Path path;
        if (files::ChooseOutput(*app, files::Output::Picture, path))
            StartImageCapture(*app, path);
        break;
    }
    case MDS_CMD_TOGGLE_ANTIALIASING: {
        app->LetterKeyState(LetterKey::H) = 1;
        const bool enabled = ToggleMenuCheck(hwnd, id);
        auto* renderer = app->Renderer();
        if (renderer && renderer->device && app->ResetState() == DeviceResetState::Ready)
            renderer->device->SetRenderState(D3DRS_MULTISAMPLEANTIALIAS, enabled);
        break;
    }
    case MDS_CMD_RESTORE_TEXTURES:
        InitToonTextures(app);
        ReloadTextureCache(app->Renderer());
        break;
    case MDS_CMD_TOGGLE_SELF_SHADOW:
        app->LetterKeyState(LetterKey::P) = 1;
        app->state.selfShadowEnabled = ToggleMenuCheck(hwnd, id);
        break;
    case MDS_CMD_TOGGLE_SEPARATE_WINDOW:
        if (app->FloatingWindow())
            CloseSeparateWindow(app);
        else
            OpenSeparateWindow(app);
        break;
    case MDS_CMD_TOGGLE_ALWAYS_ON_TOP: {
        app->LetterKeyState(LetterKey::F) = 1;
        const bool topmost = ToggleMenuCheck(hwnd, id);
        if (auto window = app->FloatingWindow())
            SetWindowPos(window, topmost ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                         SWP_NOSIZE | SWP_NOMOVE | SWP_SHOWWINDOW);
        break;
    }
    case MDS_CMD_TOGGLE_BLACK_BACKGROUND:
        app->LetterKeyState(LetterKey::D) = 1;
        menu::ToggleFlag(hwnd, id, app->state.blackBackgroundEnabled);
        break;
    case MDS_CMD_TOGGLE_MODEL_NON_DISPLAY:
        app->LetterKeyState(LetterKey::A) = 1;
        menu::ToggleFlag(hwnd, id, app->state.modelNonDisplayMode);
        break;
    case MDS_CMD_TOGGLE_WAVE_ON_FRAME:
        app->LetterKeyState(LetterKey::F) = 1;
        menu::ToggleFlag(hwnd, id, app->state.wavPlaysOnFrameMove);
        break;
    case MDS_CMD_TOGGLE_PHYSICS_FLOOR:
        app->LetterKeyState(LetterKey::F) = 1;
        SetPhysicsFloor(*app, !app->state.floorVisible);
        break;
    case MDS_CMD_EDGE_COLOR:
        ChooseEdgeColor(*app, hwnd);
        break;
    case MDS_CMD_TOGGLE_WIREFRAME:
        menu::Check(GetMenu(hwnd), id, !app->WireframeRenderingEnabled());
        app->WireframeRenderingEnabled() = !app->WireframeRenderingEnabled();
        break;
    case MDS_CMD_MODEL_DRAW_ORDER:
        app->state.enterKeyState = 1;
        DialogBoxParamA(
            hInst,
            MAKEINTRESOURCEA(english ? MDS_DLG_MODEL_DRAW_ORDER_EN : MDS_DLG_MODEL_DRAW_ORDER_JP),
            hwnd, ModelDisplayOrderDlgProc, 0);
        break;
    case MDS_CMD_MODEL_CALCULATION_ORDER:
        app->LetterKeyState(LetterKey::C) = 1;
        app->state.enterKeyState = 1;
        DialogBoxParamA(hInst,
                        MAKEINTRESOURCEA(english ? MDS_DLG_MODEL_CALCULATE_ORDER_EN
                                                 : MDS_DLG_MODEL_CALCULATE_ORDER_JP),
                        hwnd, ModelCalculateOrderDlgProc, 0);
        break;
    case MDS_CMD_TOGGLE_FULL_SCREEN:
        SetFullscreenMode(*app, true);
        break;
    case MDS_CMD_TOGGLE_KINECT:
        app->LetterKeyState(LetterKey::K) = 1;
        if (app->state.depthDeviceEnabled != 0) {
            DisableKinect(app);
        } else {
            OpenNiInit(app, nullptr);
        }
        break;
    case MDS_CMD_TOGGLE_MOTION_CAPTURE: {
        app->LetterKeyState(LetterKey::C) = 1;
        if (app->state.autoRepeat == 0) {
            CheckMenuItem(GetMenu(hwnd), MDS_CMD_TOGGLE_MOTION_CAPTURE, MF_CHECKED);
            app->state.autoRepeat = 1;
            SetTimer(hwnd, timer::kMotionCapture, timer::kMotionCaptureIntervalMs, nullptr);
            app->PhysicsResetPending() = 1;
            for (int i = 0; i < kModelSlotCount; ++i) {
                mdl::ModelRecord* model = app->ModelSlot(i);
                if (model != nullptr) {
                    model->openniVersion = app->state.openniVersion;
                }
            }
        } else {
            KillTimer(hwnd, timer::kMotionCapture);
            CheckMenuItem(GetMenu(hwnd), MDS_CMD_TOGGLE_MOTION_CAPTURE, MF_UNCHECKED);
            app->state.autoRepeat = 0;
            app->SceneModified() = 1;
            app->PhysicsResetPending() = 1;
        }
        break;
    }
    case MDS_CMD_TOGGLE_CAPTURE_MIRROR:
        menu::Check(GetMenu(hwnd), id, !app->state.kinectMirrorEnabled);
        app->state.kinectMirrorEnabled = !app->state.kinectMirrorEnabled;
        break;
    case MDS_CMD_TOGGLE_LOST_BONE_RESET:
        app->LetterKeyState(LetterKey::L) = 1;
        menu::Check(GetMenu(hwnd), id, !app->state.kinectInitLostBone);
        app->state.kinectInitLostBone = !app->state.kinectInitLostBone;
        break;
    case MDS_CMD_TOGGLE_CAPTURE_SKELETON:
        app->LetterKeyState(LetterKey::D) = 1;
        menu::Check(GetMenu(hwnd), id, !app->state.depthTextureCompositionEnabled);
        app->state.depthTextureCompositionEnabled = !app->state.depthTextureCompositionEnabled;
        break;
    case MDS_CMD_LOAD_ONI:
        files::Open(*app, files::Type::OpenNI);
        break;
    case MDS_CMD_TOGGLE_WAVE_DISABLED:
        app->LetterKeyState(LetterKey::D) = 1;
        menu::ToggleFlag(hwnd, id, app->state.automaticFrameAdvanceEnabled);
        break;
    case MDS_CMD_TOGGLE_MIPMAP:
        app->Renderer()->anisotropicFiltering = ToggleMenuCheck(hwnd, id);
        if (app->ResetState() == DeviceResetState::Ready)
            InitRenderStates(app);
        break;
    case MDS_CMD_TOGGLE_LOW_POWER:
        ToggleLowPower(*app, app->FloatingWindow() ? app->FloatingWindow() : hwnd);
        break;
    case MDS_CMD_NUMERIC_INPUT:
        app->state.enterKeyState = 1;
        if (app->CameraMode() != 0) {
            EditCameraNumericInput(app, hwnd, hInst,
                                   english ? MDS_DLG_CAMERA_NUMERIC_INPUT_EN
                                           : MDS_DLG_CAMERA_NUMERIC_INPUT_JP);
        } else {
            EditBoneNumericInput(app, hwnd, hInst,
                                 english ? MDS_DLG_BONE_NUMERIC_INPUT_EN
                                         : MDS_DLG_BONE_NUMERIC_INPUT_JP);
        }
        break;
    case MDS_CMD_TOGGLE_PREVIOUS_FOLDER:
        ToggleMenuCheck(hwnd, id);
        break;
    case MDS_CMD_RESET_BONE_CAMERA_ROTATION: {
        app->LetterKeyState(LetterKey::Z) = 1;
        if (app->CameraMode() != 0) {
            app->CameraPitch() = 0.0f;
            app->CameraYaw() = 0.0f;
            app->CameraRoll() = 0.0f;
            app->SceneModified() = 1;
            PostViewRefresh(app);
            break;
        }
        mdl::ModelRecord* model = app->SelectedModel();
        if (!model || model->selectedBone == -1) {
            break;
        }
        PushBoneEditUndo(app);
        d3dx::D3DXMATRIXF ident{};
        for (int i = 0; i < 4; ++i) {
            ident.m[i][i] = 1.0f;
        }
        BoneRotationWriteback(app, ident);
        break;
    }

    default:
        return false;
    }
    return true;
}

} // namespace mikudancestudio
