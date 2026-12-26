#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <new>
#include "enhanced_model_messages.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>

#include "btBulletDynamicsCommon.h"
#include "../app/pump_input.hpp"

#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/global_key_layout.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/physics_scene.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/panel_controls.hpp"

namespace mikudancestudio {

namespace {
void ApplyBodyRecordToEdits(HWND hDlg, int idx);
void ApplyJointRecordToEdits(HWND hDlg, int idx);
void FlipPhysicsDialogPage(HWND hDlg, int flag);
void UpdateShapeControls(HWND hDlg, int mode, int idx);
constexpr int kAddBodyButton = 685;
constexpr int kBodyPageFirst = 685;
constexpr int kBodyPageLast = 734;
constexpr int kDeleteBodyButton = 706;
constexpr int kBodyListCombo = 704;
constexpr int kBodyNameEdit = 705;
constexpr int kBoneCombo = 707;
constexpr int kGroupCombo = 708;
constexpr int kSizeXEdit = 709;
constexpr int kSizeYEdit = 710;
constexpr int kSizeZEdit = 711;
constexpr int kPosXEdit = 712;
constexpr int kPosYEdit = 713;
constexpr int kPosZEdit = 714;
constexpr int kRotXEdit = 715;
constexpr int kRotYEdit = 716;
constexpr int kRotZEdit = 717;
constexpr int kMassEdit = 718;
constexpr int kGroupTextEdit = 719;
constexpr int kLinDampEdit = 720;
constexpr int kAngDampEdit = 721;
constexpr int kRestitutionEdit = 722;
constexpr int kFrictionEdit = 723;
constexpr int kCopyBodyButton = 724;
constexpr int kPasteBodyButton = 725;
constexpr int kShapeSphereRadio = 726;
constexpr int kShapeBoxRadio = 727;
constexpr int kShapeCapsuleRadio = 728;
constexpr int kPhysicalRadio = 729;
constexpr int kBoneFollowRadio = 730;
constexpr int kBoneAlignCheckbox = 731;
constexpr int kSizeXLabel = 732;
constexpr int kSizeYLabel = 733;
constexpr int kSizeZLabel = 734;
constexpr int kJointPageFirst = 735;
constexpr int kJointPageLast = 799;
constexpr int kAddJointButton = 735;
constexpr int kJointListCombo = 736;
constexpr int kJointNameEdit = 740;
constexpr int kDeleteJointButton = 737;
constexpr int kBodyACombo = 741;
constexpr int kBodyBCombo = 742;
constexpr int kPivotBoneCombo = 743;
constexpr int kCopyJointButton = 738;
constexpr int kPasteJointButton = 739;
constexpr int kJointPosXEdit = 744;
constexpr int kJointPosYEdit = 745;
constexpr int kJointPosZEdit = 746;
constexpr int kLinLowerXEdit = 747;
constexpr int kSpringLinXEdit = 748;
constexpr int kSpringLinYEdit = 749;
constexpr int kSpringLinZEdit = 750;
constexpr int kSpringAngXEdit = 751;
constexpr int kSpringAngYEdit = 752;
constexpr int kSpringAngZEdit = 753;
constexpr int kJointRotXEdit = 754;
constexpr int kJointRotYEdit = 755;
constexpr int kJointRotZEdit = 756;
constexpr int kLinUpperXEdit = 757;
constexpr int kLinLowerYEdit = 758;
constexpr int kLinUpperYEdit = 759;
constexpr int kLinLowerZEdit = 760;
constexpr int kLinUpperZEdit = 761;
constexpr int kAngLowerXEdit = 762;
constexpr int kAngUpperXEdit = 763;
constexpr int kAngLowerYEdit = 764;
constexpr int kAngUpperYEdit = 765;
constexpr int kAngLowerZEdit = 766;
constexpr int kAngUpperZEdit = 767;
constexpr int kBodyPageRadio = 800;
constexpr int kJointPageRadio = 801;

constexpr int kMaxEditRecords = PhysicsEditorState::capacity;
constexpr float kPiShort = 3.141592f;
static const char kCaptionAngleLimitJp[] = "Joint\x8a\x70\x93\x78\x90\xa7\x8c\xc0";
static const char kMsgAngleLimitJp[] =
    "Bullet\x82\xcc\x8e\x64\x97\x6c\x8f\xe3\x81\x41y\x8e\xb2\x82"
    "\xcc\x8a\x70\x93\x78\x90\xa7\x8c\xc0\x82\xcd-90<y<90\x82\xcc"
    "\x8a\xd4\x82\xb5\x82\xa9\x90\xdd\x92\xe8\x82\xc5\x82\xab\x82"
    "\xdc\x82\xb9\x82\xf1";
static const char kCaptionAddJointJp[] = "\x83\x57\x83\x87\x83\x43\x83\x93\x83\x67\x92\xc7\x89\xc1";
static const char kMsgNoBodyJp[] = "\x8d\x84\x91\xcc\x82\xaa\x88\xea\x82\xc2\x82\xe0\x82\xa0\x82"
                                   "\xe8\x82\xdc\x82\xb9\x82\xf1\x0a\x90\xe6\x82\xc9\x8d\x84\x91"
                                   "\xcc\x82\xf0\x92\xc7\x89\xc1\x82\xb5\x82\xc4\x89\xba\x82\xb3"
                                   "\x82\xa2";
static const char kGroup16Jp[] = "16(\x8f\xb0)";
static const char kLabelRadiusJp[] = "\x94\xbc\x8c\x61";
static const char kLabelWidthJp[] = "\x81\x40\x95\x9d";
static const char kLabelHeightJp[] = "\x8d\x82\x82\xb3";
static const char kLabelDepthJp[] = "\x89\x9c\x8d\x73";

using Rigid = mdl::RigidRecord;
using Joint = mdl::JointRecord;

int BodyComboIndex(const Rigid& rb) {
    return rb.bodyId;
}
void SetBodyComboIndex(Rigid& rb, int index) {
    rb.bodyId = index;
}

void RemovePhysJointByUid(PhysicsScene* scene, int uid) {
    if (scene == nullptr || scene->world == nullptr)
        return;
    btDiscreteDynamicsWorld* const world = scene->world;
    for (int i = world->getNumConstraints() - 1; i >= 0; --i) {
        btTypedConstraint* const item = world->getConstraint(i);
        if (item != nullptr && item->getUid() == uid) {
            world->removeConstraint(item);
            delete item;
            return;
        }
    }
}

void RemovePhysRigidBody(PhysicsScene* scene, btRigidBody* body) {
    if (scene == nullptr || scene->world == nullptr || body == nullptr)
        return;
    scene->world->removeRigidBody(body);
    delete body->getMotionState();
    delete body->getCollisionShape();
    delete body;
}

void ReadEditFloat(HWND hWnd, float& field, bool enter = true) {
    char text[256];
    GetWindowTextA(hWnd, text, enter ? 256 : 10);
    field = static_cast<float>(atof(text));
}
void ReadEditDegrees(HWND hWnd, float& field, bool enter = true) {
    char text[256];
    GetWindowTextA(hWnd, text, enter ? 256 : 10);
    field = static_cast<float>(std::atof(text) / 180.0 * kPiShort);
}

void RenameRecord(HWND dialog, HWND edit, int list, char (&name)[20]) {
    GetWindowTextA(edit, name, sizeof name);
    const auto row = SendDlgItemMessageA(dialog, list, CB_GETCURSEL, 0, 0);
    if (row == CB_ERR)
        return;
    auto replace = [&](int combo) {
        SendDlgItemMessageA(dialog, combo, CB_DELETESTRING, row, 0);
        SendDlgItemMessageA(dialog, combo, CB_INSERTSTRING, row, reinterpret_cast<LPARAM>(name));
    };
    replace(list);
    if (list == kBodyListCombo) {
        replace(kBodyACombo);
        replace(kBodyBCombo);
    }
    SendDlgItemMessageA(dialog, list, CB_SETCURSEL, row, 0);
}

void ReadBodyValue(HWND edit, int id, Rigid& body, bool enter) {
    if (id >= kRotXEdit && id <= kRotZEdit) {
        ReadEditDegrees(edit, body.rotation[id - kRotXEdit], enter);
        return;
    }
    float* field;
    switch (id) {
    case kSizeXEdit:
    case kSizeYEdit:
    case kSizeZEdit:
        field = &body.size[id - kSizeXEdit];
        break;
    case kPosXEdit:
    case kPosYEdit:
    case kPosZEdit:
        field = &body.position[id - kPosXEdit];
        break;
    case kMassEdit:
        field = &body.mass;
        break;
    case kLinDampEdit:
        field = &body.linearDamping;
        break;
    case kAngDampEdit:
        field = &body.angularDamping;
        break;
    case kRestitutionEdit:
        field = &body.restitution;
        break;
    case kFrictionEdit:
        field = &body.friction;
        break;
    default:
        return;
    }
    ReadEditFloat(edit, *field, enter);
    if (*field < 0.1f && (id <= kSizeZEdit || (enter && id == kMassEdit))) {
        *field = 0.1f;
        if (enter)
            SetWindowTextA(edit, "0.1");
    }
}

std::uint16_t ReadExcludedGroups(HWND dialog) {
    char text[100]{};
    GetDlgItemTextA(dialog, kGroupTextEdit, text, sizeof text);
    std::uint16_t mask = 0;
    char* next = nullptr;
    for (char* item = strtok_s(text, " ", &next); item; item = strtok_s(nullptr, " ", &next)) {
        const long group = std::strtol(item, nullptr, 10);
        if (group >= 1 && group <= 16)
            mask |= static_cast<std::uint16_t>(1u << (group - 1));
    }
    return mask;
}

float CheckYAngleLimit(HWND hDlg, HWND hEdit, float value) {
    MMDApp* app = g_Block;
    char text[256];
    if (value <= -90.0f || value >= 90.0f) {
        if (app->state.englishUI != 0) {
            MessageBoxA(hDlg, "y-axis limit must between -90 to 90", "angle limit", 0);
        } else {
            MessageBoxA(hDlg, kMsgAngleLimitJp, kCaptionAngleLimitJp, 0);
        }
        if (value > -90.0f) {
            value = 80.0f;
            strcpy_s(text, sizeof text, "80.00");
        } else {
            value = -80.0f;
            strcpy_s(text, sizeof text, "-80.00");
        }
        SetWindowTextA(hEdit, text);
    }
    return value;
}

} // namespace

void DragPhysicsAxis(MMDApp* app, int axis, bool rotation) {
    const bool joint = app->state.physicsEditorJointPage != 0;
    const bool resize = !joint && !rotation && app->ShiftModifierActive();
    const int index = joint ? app->state.selectedJointIndex : app->state.selectedRigidIndex;
    if (index < 0 || axis < 0 || axis >= 3)
        return;

    float* values;
    int firstEdit;
    if (joint) {
        auto& joints = app->PhysicsEditor().joints;
        if (index >= static_cast<int>(joints.size()))
            return;
        values = rotation ? joints[index].rotation : joints[index].position;
        firstEdit = rotation ? kJointRotXEdit : kJointPosXEdit;
    } else {
        auto& bodies = app->PhysicsEditor().bodies;
        if (index >= static_cast<int>(bodies.size()))
            return;
        auto& body = bodies[index];
        values = rotation ? body.rotation : resize ? body.size : body.position;
        firstEdit = rotation ? kRotXEdit : resize ? kSizeXEdit : kPosXEdit;
    }

    float& value = values[axis];
    const ViewportDragScalar step = rotation ? 0.01f : 0.05f;
    value = static_cast<float>(value - (app->MouseY() - app->PreviousMouseY()) * step);
    if (resize && value < 0.1f)
        value = 0.1f;
    const ViewportDragScalar display =
        rotation ? ViewportDragScalar(value) / kPiShort * 180 : value;
    char text[64];
    sprintf_s(text, joint && !rotation ? "%5.4f" : "%3.2f", display);
    SetDlgItemTextA(app->FrameCopyOrPhysicsDialog(), firstEdit + axis, text);
}

LRESULT CALLBACK PhysicsEditSubclassProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    MMDApp* app = g_Block;
    if (msg != WM_KEYDOWN || wParam != VK_RETURN)
        return CallWindowProcA(app->FrameCopyEditProc(), hWnd, msg, wParam, lParam);

    app->MessageSeen() = 1;
    HWND hDlg = app->FrameCopyOrPhysicsDialog();
    const int id = GetDlgCtrlID(hWnd);
    auto& editor = app->PhysicsEditor();
    if (id == kGroupTextEdit)
        return CallWindowProcA(app->FrameCopyEditProc(), hWnd, msg, wParam, lParam);
    if (id <= kBodyPageLast) {
        const int index = app->state.selectedRigidIndex;
        if (index < 0 || index >= static_cast<int>(editor.bodies.size()))
            return 0;
        auto& body = editor.bodies[index];
        if (id == kBodyNameEdit)
            RenameRecord(hDlg, hWnd, kBodyListCombo, body.name);
        else
            ReadBodyValue(hWnd, id, body, true);
        return 0;
    }
    const int index = app->state.selectedJointIndex;
    if (index < 0 || index >= static_cast<int>(editor.joints.size()))
        return 0;
    auto& jt = editor.joints[index];
    if (id == kJointNameEdit) {
        RenameRecord(hDlg, hWnd, kJointListCombo, jt.name);
        return 0;
    }
    if (hWnd == GetDlgItem(hDlg, kJointPosXEdit)) {
        ReadEditFloat(hWnd, jt.position[0]);
        return 0;
    }
    if (hWnd == GetDlgItem(hDlg, kJointPosYEdit)) {
        ReadEditFloat(hWnd, jt.position[1]);
        return 0;
    }
    if (hWnd == GetDlgItem(hDlg, kJointPosZEdit)) {
        ReadEditFloat(hWnd, jt.position[2]);
        return 0;
    }
    if (hWnd == GetDlgItem(hDlg, kJointRotXEdit)) {
        ReadEditDegrees(hWnd, jt.rotation[0]);
        return 0;
    }
    if (hWnd == GetDlgItem(hDlg, kJointRotYEdit)) {
        ReadEditDegrees(hWnd, jt.rotation[1]);
        return 0;
    }
    if (hWnd == GetDlgItem(hDlg, kJointRotZEdit)) {
        ReadEditDegrees(hWnd, jt.rotation[2]);
        return 0;
    }
    if (hWnd == GetDlgItem(hDlg, kLinUpperXEdit)) {
        ReadEditFloat(hWnd, jt.limits[0]);
        return 0;
    }
    if (hWnd == GetDlgItem(hDlg, kLinUpperYEdit)) {
        ReadEditFloat(hWnd, jt.limits[1]);
        return 0;
    }
    if (hWnd == GetDlgItem(hDlg, kLinUpperZEdit)) {
        ReadEditFloat(hWnd, jt.limits[2]);
        return 0;
    }
    if (hWnd == GetDlgItem(hDlg, kLinLowerXEdit)) {
        ReadEditFloat(hWnd, jt.limits[3]);
        return 0;
    }
    if (hWnd == GetDlgItem(hDlg, kLinLowerYEdit)) {
        ReadEditFloat(hWnd, jt.limits[4]);
        return 0;
    }
    if (hWnd == GetDlgItem(hDlg, kLinLowerZEdit)) {
        ReadEditFloat(hWnd, jt.limits[5]);
        return 0;
    }
    if (hWnd == GetDlgItem(hDlg, kAngUpperXEdit)) {
        ReadEditDegrees(hWnd, jt.limits[6]);
        return 0;
    }
    if (hWnd == GetDlgItem(hDlg, kAngUpperZEdit)) {
        ReadEditDegrees(hWnd, jt.limits[8]);
        return 0;
    }
    if (hWnd == GetDlgItem(hDlg, kAngLowerXEdit)) {
        ReadEditDegrees(hWnd, jt.limits[9]);
        return 0;
    }
    if (hWnd == GetDlgItem(hDlg, kAngLowerZEdit)) {
        ReadEditDegrees(hWnd, jt.limits[11]);
        return 0;
    }
    if (hWnd == GetDlgItem(hDlg, kSpringLinXEdit)) {
        ReadEditFloat(hWnd, jt.springs[0]);
        return 0;
    }
    if (hWnd == GetDlgItem(hDlg, kSpringLinYEdit)) {
        ReadEditFloat(hWnd, jt.springs[1]);
        return 0;
    }
    if (hWnd == GetDlgItem(hDlg, kSpringLinZEdit)) {
        ReadEditFloat(hWnd, jt.springs[2]);
        return 0;
    }
    if (hWnd == GetDlgItem(hDlg, kSpringAngXEdit)) {
        ReadEditFloat(hWnd, jt.springs[3]);
        return 0;
    }
    if (hWnd == GetDlgItem(hDlg, kSpringAngYEdit)) {
        ReadEditFloat(hWnd, jt.springs[4]);
        return 0;
    }
    if (hWnd == GetDlgItem(hDlg, kSpringAngZEdit)) {
        ReadEditFloat(hWnd, jt.springs[5]);
        return 0;
    }

    if (hWnd == GetDlgItem(hDlg, kAngUpperYEdit)) {
        char text[256];
        GetWindowTextA(hWnd, text, 256);
        float value = static_cast<float>(atof(text));
        value = CheckYAngleLimit(hDlg, hWnd, value);
        jt.limits[7] = value / 180.0f * kPiShort;
        return 0;
    }
    if (hWnd == GetDlgItem(hDlg, kAngLowerYEdit)) {
        char text[256];
        GetWindowTextA(hWnd, text, 256);
        float value = static_cast<float>(atof(text));
        value = CheckYAngleLimit(hDlg, hWnd, value);
        jt.limits[10] = value / 180.0f * kPiShort;
        return 0;
    }
    return CallWindowProcA(app->FrameCopyEditProc(), hWnd, msg, wParam, lParam);
}

namespace {
bool InitPhysicsModelDialog(HWND hDlg) {
    auto* app = g_Block;
    auto* model = app->SelectedModel();
    if (!model || model->rigidCount > kMaxEditRecords || model->jointCount > kMaxEditRecords ||
        (model->rigidCount && !model->rigidTable) || (model->jointCount && !model->jointTable))
        return false;
    auto& editor = app->PhysicsEditor();
    auto& bodies = editor.bodies;
    auto& joints = editor.joints;
    try {
        bodies.resize(kMaxEditRecords);
        joints.resize(kMaxEditRecords);
    } catch (const std::bad_alloc&) {
        editor.ReleaseRecords();
        return false;
    }
    for (auto& body : bodies)
        SetBodyComboIndex(body, -1);
    for (auto& joint : joints)
        joint.constraint = -1;
    EnableWindow(GetDlgItem(app->state.hwnd, panel::kPlayButton), FALSE);
    for (int id = kJointPageFirst; id <= kJointPageLast; ++id)
        ShowWindow(GetDlgItem(hDlg, id), SW_HIDE);
    CheckRadioButton(hDlg, kBodyPageRadio, kJointPageRadio, kBodyPageRadio);
    g_Block->state.physicsEditorJointPage = 0;

    SendMessageA(GetDlgItem(hDlg, kBodyListCombo), CB_RESETCONTENT, 0, 0);
    for (std::uint32_t i = 0; i < model->rigidCount; ++i) {
        Rigid& dst = bodies[i];
        dst = model->rigidTable[i];
        if (model->rigidTable[i].staticFlag != 0)
            dst.mode = 0;
        else if (model->rigidTable[i].kinematicFlag != 0)
            dst.mode = 2;
        else
            dst.mode = 1;
        dst.noCollapse = static_cast<std::uint16_t>(~dst.noCollapse);
        const LPARAM name = reinterpret_cast<LPARAM>(dst.name);
        SendMessageA(GetDlgItem(hDlg, kBodyListCombo), CB_ADDSTRING, 0, name);
        SendMessageA(GetDlgItem(hDlg, kBodyACombo), CB_ADDSTRING, 0, name);
        SendMessageA(GetDlgItem(hDlg, kBodyBCombo), CB_ADDSTRING, 0, name);
        SetBodyComboIndex(dst, static_cast<int>(i));
    }
    for (std::uint32_t i = 0; i < model->jointCount; ++i) {
        Joint& dst = joints[i];
        dst = model->jointTable[i];
        SendMessageA(GetDlgItem(hDlg, kJointListCombo), CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(dst.name));
        dst.constraint = static_cast<int>(i);
    }

    SendMessageA(GetDlgItem(hDlg, kBodyListCombo), CB_SETCURSEL, 0, 0);
    SendMessageA(GetDlgItem(hDlg, kJointListCombo), CB_SETCURSEL, 0, 0);
    SendMessageA(GetDlgItem(hDlg, kBodyACombo), CB_SETCURSEL, 0, 0);
    SendMessageA(GetDlgItem(hDlg, kBodyBCombo), CB_SETCURSEL, 0, 0);

    SendMessageA(GetDlgItem(hDlg, kBoneCombo), CB_RESETCONTENT, 0, 0);
    if (app->state.englishUI != 0) {
        SendMessageA(GetDlgItem(hDlg, kBoneCombo), CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>("none"));
    } else {
        SendMessageW(GetDlgItem(hDlg, kBoneCombo), CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(L"\x306A\x3057"));
    }
    mdl::BoneRecord* bones = model->boneTable;
    for (std::uint32_t b = 0; b < model->boneCount; ++b) {
        const char* name = app->state.englishUI != 0 ? bones[b].nameEn : bones[b].name;
        SendMessageA(GetDlgItem(hDlg, kBoneCombo), CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
        SendMessageA(GetDlgItem(hDlg, kPivotBoneCombo), CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(name));
    }

    SendMessageA(GetDlgItem(hDlg, kGroupCombo), CB_RESETCONTENT, 0, 0);
    char text[8];
    for (int n = 1; n <= 15; ++n) {
        sprintf_s(text, sizeof text, "%d", n);
        SendMessageA(GetDlgItem(hDlg, kGroupCombo), CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(text));
    }
    SendMessageA(GetDlgItem(hDlg, kGroupCombo), CB_ADDSTRING, 0,
                 reinterpret_cast<LPARAM>(app->state.englishUI != 0 ? "16(F)" : kGroup16Jp));

    for (std::uint32_t b = 0; b < model->boneCount; ++b) {
        bones[b].trans[0] = bones[b].trans[1] = bones[b].trans[2] = 0.0f;
        bones[b].rotQuat[0] = bones[b].rotQuat[1] = bones[b].rotQuat[2] = 0.0f;
        bones[b].rotQuat[3] = 1.0f;
    }

    app->state.selectedRigidIndex = model->rigidCount ? 0 : -1;
    app->state.selectedJointIndex = model->jointCount ? 0 : -1;
    ApplyBodyRecordToEdits(hDlg, app->state.selectedRigidIndex);
    ApplyJointRecordToEdits(hDlg, app->state.selectedJointIndex);
    return true;
}

void CollectBodyEdits(MMDApp* app) {
    const int index = app->state.selectedRigidIndex;
    if (index < 0 || index >= kMaxEditRecords)
        return;
    auto& body = app->PhysicsEditor().bodies[index];
    HWND dialog = app->FrameCopyOrPhysicsDialog();
    GetDlgItemTextA(dialog, kBodyNameEdit, body.name, sizeof body.name);
    for (int id = kSizeXEdit; id <= kFrictionEdit; ++id)
        ReadBodyValue(GetDlgItem(dialog, id), id, body, false);
    body.noCollapse = ReadExcludedGroups(dialog);
}

void AddRigidBody(HWND hDlg) {
    MMDApp* app = g_Block;
    auto& bodies = app->PhysicsEditor().bodies;

    int slot = 0;
    while (slot < kMaxEditRecords && BodyComboIndex(bodies[slot]) >= 0)
        ++slot;

    if (slot == kMaxEditRecords)
        return;
    Rigid& rb = bodies[slot];
    sprintf_s(rb.name, sizeof rb.name, "BODY_%d", slot);
    const LRESULT comboIndex = SendMessageA(GetDlgItem(hDlg, kBodyListCombo), CB_ADDSTRING, 0,
                                            reinterpret_cast<LPARAM>(rb.name));
    SendMessageA(GetDlgItem(hDlg, kBodyACombo), CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(rb.name));
    SendMessageA(GetDlgItem(hDlg, kBodyBCombo), CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(rb.name));
    SetBodyComboIndex(rb, static_cast<int>(comboIndex));
    SendMessageA(GetDlgItem(hDlg, kBodyListCombo), CB_SETCURSEL, comboIndex, 0);

    rb.boneIndex = 0;
    rb.mode = 0;
    rb.kinematicFlag = 0;
    rb.group = 0;
    rb.mass = 1.0f;
    rb.linearDamping = 0.5f;
    rb.angularDamping = 0.5f;
    rb.restitution = 0.0f;
    rb.friction = 0.5f;
    rb.shape = 0;
    rb.position[0] = rb.position[1] = rb.position[2] = 0.0f;
    rb.rotation[0] = rb.rotation[1] = rb.rotation[2] = 0.0f;
    rb.size[0] = rb.size[1] = rb.size[2] = 2.0f;

    app->state.selectedRigidIndex = slot;
    ApplyBodyRecordToEdits(hDlg, slot);
}

void CollectJointEdits(MMDApp* app) {
    if (app->state.selectedJointIndex == -1)
        return;
    Joint& jt = app->PhysicsEditor().joints[app->state.selectedJointIndex];
    HWND hDlg = app->FrameCopyOrPhysicsDialog();
    char text[256];

    GetWindowTextA(GetDlgItem(hDlg, kJointNameEdit), text, 100);
    strcpy_s(jt.name, sizeof jt.name, text);

    ReadEditFloat(GetDlgItem(hDlg, kJointPosXEdit), jt.position[0]);
    ReadEditFloat(GetDlgItem(hDlg, kJointPosYEdit), jt.position[1]);
    ReadEditFloat(GetDlgItem(hDlg, kJointPosZEdit), jt.position[2]);
    ReadEditDegrees(GetDlgItem(hDlg, kJointRotXEdit), jt.rotation[0]);
    ReadEditDegrees(GetDlgItem(hDlg, kJointRotYEdit), jt.rotation[1]);
    ReadEditDegrees(GetDlgItem(hDlg, kJointRotZEdit), jt.rotation[2]);
    ReadEditFloat(GetDlgItem(hDlg, kLinUpperXEdit), jt.limits[0]);
    ReadEditFloat(GetDlgItem(hDlg, kLinUpperYEdit), jt.limits[1]);
    ReadEditFloat(GetDlgItem(hDlg, kLinUpperZEdit), jt.limits[2]);
    ReadEditFloat(GetDlgItem(hDlg, kLinLowerXEdit), jt.limits[3]);
    ReadEditFloat(GetDlgItem(hDlg, kLinLowerYEdit), jt.limits[4]);
    ReadEditFloat(GetDlgItem(hDlg, kLinLowerZEdit), jt.limits[5]);

    ReadEditDegrees(GetDlgItem(hDlg, kAngUpperXEdit), jt.limits[6]);
    {
        GetWindowTextA(GetDlgItem(hDlg, kAngUpperYEdit), text, 10);
        float value = static_cast<float>(atof(text));
        value = CheckYAngleLimit(hDlg, GetDlgItem(hDlg, kAngUpperYEdit), value);
        jt.limits[7] = value / 180.0f * kPiShort;
    }
    ReadEditDegrees(GetDlgItem(hDlg, kAngUpperZEdit), jt.limits[8]);
    ReadEditDegrees(GetDlgItem(hDlg, kAngLowerXEdit), jt.limits[9]);
    {
        GetWindowTextA(GetDlgItem(hDlg, kAngLowerYEdit), text, 10);
        float value = static_cast<float>(atof(text));
        value = CheckYAngleLimit(hDlg, GetDlgItem(hDlg, kAngLowerYEdit), value);
        jt.limits[10] = value / 180.0f * kPiShort;
    }
    ReadEditDegrees(GetDlgItem(hDlg, kAngLowerZEdit), jt.limits[11]);

    ReadEditFloat(GetDlgItem(hDlg, kSpringLinXEdit), jt.springs[0]);
    ReadEditFloat(GetDlgItem(hDlg, kSpringLinYEdit), jt.springs[1]);
    ReadEditFloat(GetDlgItem(hDlg, kSpringLinZEdit), jt.springs[2]);
    ReadEditFloat(GetDlgItem(hDlg, kSpringAngXEdit), jt.springs[3]);
    ReadEditFloat(GetDlgItem(hDlg, kSpringAngYEdit), jt.springs[4]);
    ReadEditFloat(GetDlgItem(hDlg, kSpringAngZEdit), jt.springs[5]);
}

void AddJoint(HWND hDlg) {
    MMDApp* app = g_Block;
    auto& bodies = app->PhysicsEditor().bodies;
    auto& joints = app->PhysicsEditor().joints;

    int liveBodies = 0;
    for (int i = 0; i < kMaxEditRecords; ++i)
        if (BodyComboIndex(bodies[i]) >= 0)
            ++liveBodies;
    if (liveBodies == 0) {
        if (app->state.englishUI != 0) {
            MessageBoxA(hDlg, "There is no Body.\nPlease add body first.", "add joint", 0);
        } else {
            MessageBoxA(hDlg, kMsgNoBodyJp, kCaptionAddJointJp, 0);
        }
        return;
    }

    int slot = 0;
    while (slot < kMaxEditRecords && joints[slot].constraint >= 0)
        ++slot;

    if (slot == kMaxEditRecords)
        return;
    Joint& jt = joints[slot];
    sprintf_s(jt.name, sizeof jt.name, "JOINT_%d", slot);
    const LRESULT comboIndex = SendMessageA(GetDlgItem(hDlg, kJointListCombo), CB_ADDSTRING, 0,
                                            reinterpret_cast<LPARAM>(jt.name));
    jt.constraint = static_cast<int>(comboIndex);
    SendMessageA(GetDlgItem(hDlg, kJointListCombo), CB_SETCURSEL, comboIndex, 0);

    jt.rigidA = 0;
    jt.rigidB = 0;
    jt.position[0] = jt.position[1] = jt.position[2] = 0.0f;
    jt.rotation[0] = jt.rotation[1] = jt.rotation[2] = 0.0f;
    for (float& limit : jt.limits)
        limit = 0.0f;
    for (float& spring : jt.springs)
        spring = 0.0f;

    app->state.selectedJointIndex = slot;
    ApplyJointRecordToEdits(hDlg, slot);
}

void UpdateShapeControls(HWND hDlg, int shape, int idx) {
    MMDApp* app = g_Block;
    const bool english = app->state.englishUI != 0;
    auto& bodies = app->PhysicsEditor().bodies;
    char text[256];

    if (shape == 0) {
        CheckRadioButton(hDlg, kShapeSphereRadio, kShapeCapsuleRadio, kShapeSphereRadio);
        SetWindowTextA(GetDlgItem(hDlg, kSizeXLabel), english ? "radius" : kLabelRadiusJp);
        ShowWindow(GetDlgItem(hDlg, kSizeYLabel), SW_HIDE);
        ShowWindow(GetDlgItem(hDlg, kSizeYEdit), SW_HIDE);
        ShowWindow(GetDlgItem(hDlg, kSizeZLabel), SW_HIDE);
        ShowWindow(GetDlgItem(hDlg, kSizeZEdit), SW_HIDE);
        if (idx != -1) {
            sprintf_s(text, sizeof text, "%3.2f", bodies[idx].size[0]);
            SetWindowTextA(GetDlgItem(hDlg, kSizeXEdit), text);
        } else {
            SetWindowTextA(GetDlgItem(hDlg, kSizeXEdit), "");
        }
        return;
    }
    if (shape == 1) {
        CheckRadioButton(hDlg, kShapeSphereRadio, kShapeCapsuleRadio, kShapeBoxRadio);
        SetWindowTextA(GetDlgItem(hDlg, kSizeXLabel), english ? "width" : kLabelWidthJp);
        SetWindowTextA(GetDlgItem(hDlg, kSizeYLabel), english ? "height" : kLabelHeightJp);
        SetWindowTextA(GetDlgItem(hDlg, kSizeZLabel), english ? "depth" : kLabelDepthJp);
        ShowWindow(GetDlgItem(hDlg, kSizeYLabel), SW_SHOW);
        ShowWindow(GetDlgItem(hDlg, kSizeYEdit), SW_SHOW);
        ShowWindow(GetDlgItem(hDlg, kSizeZLabel), SW_SHOW);
        ShowWindow(GetDlgItem(hDlg, kSizeZEdit), SW_SHOW);
        if (idx >= 0 && idx < kMaxEditRecords) {
            sprintf_s(text, sizeof text, "%3.2f", bodies[idx].size[0]);
            SetWindowTextA(GetDlgItem(hDlg, kSizeXEdit), text);
            sprintf_s(text, sizeof text, "%3.2f", bodies[idx].size[1]);
            SetWindowTextA(GetDlgItem(hDlg, kSizeYEdit), text);
            sprintf_s(text, sizeof text, "%3.2f", bodies[idx].size[2]);
            SetWindowTextA(GetDlgItem(hDlg, kSizeZEdit), text);
        }
        return;
    }
    CheckRadioButton(hDlg, kShapeSphereRadio, kShapeCapsuleRadio, kShapeCapsuleRadio);
    SetWindowTextA(GetDlgItem(hDlg, kSizeXLabel), english ? "radius" : kLabelRadiusJp);
    SetWindowTextA(GetDlgItem(hDlg, kSizeYLabel), english ? "height" : kLabelHeightJp);
    ShowWindow(GetDlgItem(hDlg, kSizeYLabel), SW_SHOW);
    ShowWindow(GetDlgItem(hDlg, kSizeYEdit), SW_SHOW);
    ShowWindow(GetDlgItem(hDlg, kSizeZLabel), SW_HIDE);
    ShowWindow(GetDlgItem(hDlg, kSizeZEdit), SW_HIDE);
    if (idx >= 0 && idx < kMaxEditRecords) {
        sprintf_s(text, sizeof text, "%3.2f", bodies[idx].size[0]);
        SetWindowTextA(GetDlgItem(hDlg, kSizeXEdit), text);
        sprintf_s(text, sizeof text, "%3.2f", bodies[idx].size[1]);
        SetWindowTextA(GetDlgItem(hDlg, kSizeYEdit), text);
    }
}

void FlipPhysicsDialogPage(HWND hDlg, int bodyPage) {
    if (bodyPage != 0) {
        for (int id = kJointPageFirst; id <= kJointPageLast; ++id)
            ShowWindow(GetDlgItem(hDlg, id), SW_HIDE);
        for (int id = kBodyPageFirst; id <= kBodyPageLast; ++id)
            ShowWindow(GetDlgItem(hDlg, id), SW_SHOW);
        g_Block->state.physicsEditorJointPage = 0;
    } else {
        for (int id = kBodyPageFirst; id <= kBodyPageLast; ++id)
            ShowWindow(GetDlgItem(hDlg, id), SW_HIDE);
        for (int id = kJointPageFirst; id <= kJointPageLast; ++id)
            ShowWindow(GetDlgItem(hDlg, id), SW_SHOW);
        g_Block->state.physicsEditorJointPage = 1;
    }
}

void PickPivotBone(HWND hDlg) {
    MMDApp* app = g_Block;
    mdl::ModelRecord* model = app->SelectedModel();
    const int sel =
        static_cast<int>(SendMessageA(GetDlgItem(hDlg, kPivotBoneCombo), CB_GETCURSEL, 0, 0));
    Joint& jt = app->PhysicsEditor().joints[app->state.selectedJointIndex];
    const mdl::BoneRecord& bone = model->boneTable[sel];
    jt.position[0] = bone.position[0];
    jt.position[1] = bone.position[1];
    jt.position[2] = bone.position[2];
    char text[256];
    for (int axis = 0; axis < 3; ++axis) {
        sprintf_s(text, sizeof text, "%5.4f", jt.position[axis]);
        SetWindowTextA(GetDlgItem(hDlg, kJointPosXEdit + axis), text);
    }
}

void ApplyBodyRecordToEdits(HWND hDlg, int idx) {
    MMDApp* app = g_Block;
    auto& bodies = app->PhysicsEditor().bodies;
    char text[256];

    if (idx == -1) {
        for (int id = kBodyNameEdit; id <= kBoneAlignCheckbox; ++id)
            EnableWindow(GetDlgItem(hDlg, id), FALSE);
        SetWindowTextA(GetDlgItem(hDlg, kBodyNameEdit), "");
        SendMessageA(GetDlgItem(hDlg, kBoneCombo), CB_SETCURSEL, 1, 0);
        SendMessageA(GetDlgItem(hDlg, kGroupCombo), CB_SETCURSEL, 0, 0);
        UpdateShapeControls(hDlg, 0, -1);
        for (int id = kPosXEdit; id <= kFrictionEdit; ++id)
            SetWindowTextA(GetDlgItem(hDlg, id), "");
        CheckRadioButton(hDlg, kPhysicalRadio, kBoneFollowRadio, kBoneFollowRadio);
        return;
    }

    const Rigid& rb = bodies[idx];
    for (int id = kBodyNameEdit; id <= kBoneAlignCheckbox; ++id)
        EnableWindow(GetDlgItem(hDlg, id), TRUE);
    SetWindowTextA(GetDlgItem(hDlg, kBodyNameEdit), rb.name);
    SendMessageA(GetDlgItem(hDlg, kBoneCombo), CB_SETCURSEL, rb.boneIndex + 1, 0);
    SendMessageA(GetDlgItem(hDlg, kGroupCombo), CB_SETCURSEL, rb.group, 0);
    UpdateShapeControls(hDlg, rb.shape, idx);

    for (int axis = 0; axis < 3; ++axis) {
        sprintf_s(text, sizeof text, "%3.2f", rb.position[axis]);
        SetWindowTextA(GetDlgItem(hDlg, kPosXEdit + axis), text);
        sprintf_s(text, sizeof text, "%3.2f",
                  ViewportDragScalar(rb.rotation[axis]) / kPiShort * 180);
        SetWindowTextA(GetDlgItem(hDlg, kRotXEdit + axis), text);
    }
    sprintf_s(text, sizeof text, "%4.3f", rb.mass);
    SetWindowTextA(GetDlgItem(hDlg, kMassEdit), text);
    sprintf_s(text, sizeof text, "%4.3f", rb.linearDamping);
    SetWindowTextA(GetDlgItem(hDlg, kLinDampEdit), text);
    sprintf_s(text, sizeof text, "%4.3f", rb.angularDamping);
    SetWindowTextA(GetDlgItem(hDlg, kAngDampEdit), text);
    sprintf_s(text, sizeof text, "%4.3f", rb.restitution);
    SetWindowTextA(GetDlgItem(hDlg, kRestitutionEdit), text);
    sprintf_s(text, sizeof text, "%4.3f", rb.friction);
    SetWindowTextA(GetDlgItem(hDlg, kFrictionEdit), text);

    text[0] = '\0';
    char group[16];
    for (int bit = 0; bit < 16; ++bit) {
        sprintf_s(group, sizeof group, "%d ", bit + 1);
        if ((rb.noCollapse & (1u << bit)) != 0)
            strcat_s(text, sizeof text, group);
    }
    SetWindowTextA(GetDlgItem(hDlg, kGroupTextEdit), text);

    if (rb.mode != 0) {
        CheckRadioButton(hDlg, kPhysicalRadio, kBoneFollowRadio, kPhysicalRadio);
        EnableWindow(GetDlgItem(hDlg, kBoneAlignCheckbox), TRUE);
    } else {
        CheckRadioButton(hDlg, kPhysicalRadio, kBoneFollowRadio, kBoneFollowRadio);
        SendMessageA(GetDlgItem(hDlg, kBoneAlignCheckbox), BM_SETCHECK, 0, 0);
        EnableWindow(GetDlgItem(hDlg, kBoneAlignCheckbox), FALSE);
    }
    SendMessageA(GetDlgItem(hDlg, kBoneAlignCheckbox), BM_SETCHECK, rb.mode == 2 ? 1 : 0, 0);
}

void ApplyJointRecordToEdits(HWND hDlg, int idx) {
    MMDApp* app = g_Block;
    auto& bodies = app->PhysicsEditor().bodies;
    auto& joints = app->PhysicsEditor().joints;
    char text[256];

    if (idx == -1) {
        for (int id = kDeleteJointButton; id <= kAngUpperZEdit; ++id)
            EnableWindow(GetDlgItem(hDlg, id), FALSE);
        SendMessageA(GetDlgItem(hDlg, kBodyACombo), CB_SETCURSEL, 0, 0);
        SendMessageA(GetDlgItem(hDlg, kBodyBCombo), CB_SETCURSEL, 0, 0);
        SendMessageA(GetDlgItem(hDlg, kPivotBoneCombo), CB_SETCURSEL, -1, 0);
        for (int id = kJointPosXEdit; id <= kAngUpperZEdit; ++id)
            SetWindowTextA(GetDlgItem(hDlg, id), "");
        return;
    }

    const Joint& jt = joints[idx];
    for (int id = kDeleteJointButton; id <= kAngUpperZEdit; ++id)
        EnableWindow(GetDlgItem(hDlg, id), TRUE);
    SetWindowTextA(GetDlgItem(hDlg, kJointNameEdit), jt.name);
    SendMessageA(GetDlgItem(hDlg, kBodyACombo), CB_SETCURSEL, BodyComboIndex(bodies[jt.rigidA]), 0);
    SendMessageA(GetDlgItem(hDlg, kBodyBCombo), CB_SETCURSEL, BodyComboIndex(bodies[jt.rigidB]), 0);

    for (int axis = 0; axis < 3; ++axis) {
        sprintf_s(text, sizeof text, "%5.4f", jt.position[axis]);
        SetWindowTextA(GetDlgItem(hDlg, kJointPosXEdit + axis), text);
        sprintf_s(text, sizeof text, "%3.2f", jt.rotation[axis] / kPiShort * 180.0f);
        SetWindowTextA(GetDlgItem(hDlg, kJointRotXEdit + axis), text);
    }
    const int kLinearUpperEdits[3] = {kLinUpperXEdit, kLinUpperYEdit, kLinUpperZEdit};
    const int kLinearLowerEdits[3] = {kLinLowerXEdit, kLinLowerYEdit, kLinLowerZEdit};
    for (int axis = 0; axis < 3; ++axis) {
        sprintf_s(text, sizeof text, "%3.2f", jt.limits[axis]);
        SetWindowTextA(GetDlgItem(hDlg, kLinearUpperEdits[axis]), text);
        sprintf_s(text, sizeof text, "%3.2f", jt.limits[3 + axis]);
        SetWindowTextA(GetDlgItem(hDlg, kLinearLowerEdits[axis]), text);
    }
    const int kAngUpperEdits[3] = {kAngUpperXEdit, kAngUpperYEdit, kAngUpperZEdit};
    const int kAngLowerEdits[3] = {kAngLowerXEdit, kAngLowerYEdit, kAngLowerZEdit};
    for (int axis = 0; axis < 3; ++axis) {
        sprintf_s(text, sizeof text, "%3.2f", jt.limits[6 + axis] / kPiShort * 180.0f);
        SetWindowTextA(GetDlgItem(hDlg, kAngUpperEdits[axis]), text);
        sprintf_s(text, sizeof text, "%3.2f", jt.limits[9 + axis] / kPiShort * 180.0f);
        SetWindowTextA(GetDlgItem(hDlg, kAngLowerEdits[axis]), text);
    }
    for (int axis = 0; axis < 3; ++axis) {
        sprintf_s(text, sizeof text, "%3.2f", jt.springs[axis]);
        SetWindowTextA(GetDlgItem(hDlg, kSpringLinXEdit + axis), text);
        sprintf_s(text, sizeof text, "%3.2f", jt.springs[3 + axis]);
        SetWindowTextA(GetDlgItem(hDlg, kSpringAngXEdit + axis), text);
    }
}

void CommitPhysicsEdits(HWND hDlg) {
    (void)hDlg;
    MMDApp* app = g_Block;
    mdl::ModelRecord* model = app->SelectedModel();
    PhysicsScene* scene = app->Physics();
    auto& bodies = app->PhysicsEditor().bodies;
    auto& joints = app->PhysicsEditor().joints;
    using d3dx::D3DXMATRIXF;

    for (std::uint32_t i = 0; i < model->jointCount; ++i)
        RemovePhysJointByUid(scene, model->jointTable[i].constraint);
    ::operator delete(model->jointTable);
    model->jointTable = nullptr;
    for (std::uint32_t i = 0; i < model->rigidCount; ++i)
        RemovePhysRigidBody(scene, model->rigidTable[i].body);
    ::operator delete(model->rigidTable);
    model->rigidTable = nullptr;

    int liveBodies = 0;
    for (int i = 0; i < kMaxEditRecords; ++i)
        if (BodyComboIndex(bodies[i]) >= 0)
            ++liveBodies;
    model->rigidCount = static_cast<std::uint32_t>(liveBodies);
    model->rigidTable =
        static_cast<Rigid*>(::operator new(sizeof(Rigid) * (liveBodies > 0 ? liveBodies : 1)));
    std::memset(model->rigidTable, 0, sizeof(Rigid) * static_cast<std::size_t>(liveBodies));

    mdl::BoneRecord* bones = model->boneTable;
    for (std::uint32_t b = 0; b < model->boneCount; ++b)
        bones[b].hasRigidBody = 0;

    int bodyIndex = 0;
    for (int i = 0; i < kMaxEditRecords; ++i) {
        if (BodyComboIndex(bodies[i]) < 0)
            continue;
        Rigid& ed = bodies[i];
        ed.noCollapse = static_cast<std::uint16_t>(~ed.noCollapse);
        Rigid& dst = model->rigidTable[bodyIndex];
        std::memcpy(&dst, &ed, sizeof(Rigid));

        D3DXMATRIXF mat, tmp;
        d3dx::Api::rotZ(&mat, ed.rotation[2]);
        d3dx::Api::rotX(&tmp, ed.rotation[0]);
        d3dx::Api::multiply(&mat, &mat, &tmp);
        d3dx::Api::rotY(&tmp, ed.rotation[1]);
        d3dx::Api::multiply(&mat, &mat, &tmp);
        d3dx::Api::translation(&tmp, ed.position[0], ed.position[1], ed.position[2]);
        d3dx::Api::multiply(&mat, &mat, &tmp);
        const mdl::BoneRecord& linkedBone = bones[ed.boneIndex < 0 ? 0 : ed.boneIndex];
        d3dx::Api::translation(&tmp, linkedBone.position[0], linkedBone.position[1],
                               linkedBone.position[2]);
        d3dx::Api::multiply(&mat, &mat, &tmp);
        D3DXMATRIXF boneInit;
        std::memcpy(&boneInit, linkedBone.matInit, sizeof(boneInit));
        d3dx::Api::multiply(&mat, &mat, &boneInit);

        RigidBodyCreationResult bodyOut{};
        CreateRigidBody(scene, bodyOut, ed.shape, ed.size[0], ed.size[1], ed.size[2], &mat.m[0][0],
                        ed.mode, ed.mass, ed.linearDamping, ed.angularDamping, ed.restitution,
                        ed.friction, static_cast<char>(ed.group), ed.noCollapse);
        dst.bodyId = bodyOut.id;
        dst.body = bodyOut.body;
        SetBodyComboIndex(ed, bodyIndex);
        if (ed.mode > 0 && ed.boneIndex >= 0)
            bones[ed.boneIndex].hasRigidBody = 1;

        D3DXMATRIXF inv, t2;
        d3dx::Api::translation(&inv, -linkedBone.position[0], -linkedBone.position[1],
                               -linkedBone.position[2]);
        d3dx::Api::translation(&t2, -ed.position[0], -ed.position[1], -ed.position[2]);
        d3dx::Api::multiply(&inv, &inv, &t2);
        d3dx::Api::rotY(&t2, -ed.rotation[1]);
        d3dx::Api::multiply(&inv, &inv, &t2);
        d3dx::Api::rotX(&t2, -ed.rotation[0]);
        d3dx::Api::multiply(&inv, &inv, &t2);
        d3dx::Api::rotZ(&t2, -ed.rotation[2]);
        d3dx::Api::multiply(&inv, &inv, &t2);
        std::memcpy(dst.invTransform, &inv, sizeof(inv));

        ++bodyIndex;
    }

    int liveJoints = 0;
    for (int i = 0; i < kMaxEditRecords; ++i)
        if (joints[i].constraint >= 0)
            ++liveJoints;
    model->jointCount = static_cast<std::uint32_t>(liveJoints);
    model->jointTable =
        static_cast<Joint*>(::operator new(sizeof(Joint) * (liveJoints > 0 ? liveJoints : 1)));
    std::memset(model->jointTable, 0, sizeof(Joint) * static_cast<std::size_t>(liveJoints));

    int jointIndex = 0;
    for (int i = 0; i < kMaxEditRecords; ++i) {
        if (joints[i].constraint < 0)
            continue;
        Joint& ed = joints[i];
        ed.rigidA = BodyComboIndex(bodies[ed.rigidA]);
        ed.rigidB = BodyComboIndex(bodies[ed.rigidB]);
        Joint& dst = model->jointTable[jointIndex];
        std::memcpy(&dst, &ed, sizeof(Joint));

        CreatePhysJoint(scene, *model, dst);
        ++jointIndex;
    }
}

} // namespace

INT_PTR CALLBACK PhysicsModelDlgProc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam) {
    MMDApp* app = g_Block;
    if (msg == WM_INITDIALOG) {
        if (app->state.floatingWindow != 0)
            SetWindowPos(hDlg, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE);
        HWND nameEdit = GetDlgItem(hDlg, kBodyNameEdit);
        app->FrameCopyEditProc() =
            reinterpret_cast<WNDPROC>(GetWindowLongPtrA(nameEdit, GWLP_WNDPROC));
        SetWindowLongPtrA(nameEdit, GWLP_WNDPROC,
                          reinterpret_cast<LONG_PTR>(PhysicsEditSubclassProc));
        for (int id = kSizeXEdit; id <= kFrictionEdit; ++id)
            SetWindowLongPtrA(GetDlgItem(hDlg, id), GWLP_WNDPROC,
                              reinterpret_cast<LONG_PTR>(PhysicsEditSubclassProc));
        for (int id = kJointPosXEdit; id <= kAngUpperZEdit; ++id)
            SetWindowLongPtrA(GetDlgItem(hDlg, id), GWLP_WNDPROC,
                              reinterpret_cast<LONG_PTR>(PhysicsEditSubclassProc));
        SetWindowLongPtrA(GetDlgItem(hDlg, kJointNameEdit), GWLP_WNDPROC,
                          reinterpret_cast<LONG_PTR>(PhysicsEditSubclassProc));
        if (!InitPhysicsModelDialog(hDlg))
            DestroyWindow(hDlg);
        return 0;
    }
    if (msg == WM_DESTROY) {
        app->PhysicsEditor().ReleaseRecords();
        app->FrameCopyOrPhysicsDialog() = nullptr;
        EnableWindow(GetDlgItem(app->state.hwnd, panel::kMainComboModel), TRUE);
        EnableWindow(GetDlgItem(app->state.hwnd, panel::kPlayButton), TRUE);
        return 0;
    }
    if (msg != WM_COMMAND)
        return 0;

    app->MessageSeen() = 1;

    const HWND hCtrl = reinterpret_cast<HWND>(lParam);
    auto& bodies = app->PhysicsEditor().bodies;
    auto& joints = app->PhysicsEditor().joints;

    const int control = LOWORD(wParam);
    if (bodies.empty() || joints.empty())
        return 0;
    if (control >= kDeleteBodyButton && control <= kBoneAlignCheckbox &&
        app->state.selectedRigidIndex < 0)
        return 0;
    if (control >= kDeleteJointButton && control <= kAngUpperZEdit &&
        app->state.selectedJointIndex < 0)
        return 0;
    switch (control) {
    case kAddBodyButton:
        CollectBodyEdits(app);
        AddRigidBody(hDlg);
        return 0;
    case kAddJointButton:
        CollectJointEdits(app);
        AddJoint(hDlg);
        return 0;
    case kDeleteBodyButton: {
        const int sel =
            static_cast<int>(SendMessageA(GetDlgItem(hDlg, kBodyListCombo), CB_GETCURSEL, 0, 0));
        SendMessageA(GetDlgItem(hDlg, kBodyListCombo), CB_DELETESTRING, sel, 0);
        SendMessageA(GetDlgItem(hDlg, kBodyACombo), CB_DELETESTRING, sel, 0);
        SendMessageA(GetDlgItem(hDlg, kBodyBCombo), CB_DELETESTRING, sel, 0);
        for (int i = 0; i < kMaxEditRecords; ++i) {
            if (joints[i].constraint >= 0 && (joints[i].rigidA == app->state.selectedRigidIndex ||
                                              joints[i].rigidB == app->state.selectedRigidIndex)) {
                SendMessageA(GetDlgItem(hDlg, kJointListCombo), CB_DELETESTRING,
                             joints[i].constraint, 0);
                for (int m = 0; m < kMaxEditRecords; ++m)
                    if (joints[m].constraint > joints[i].constraint)
                        --joints[m].constraint;
                joints[i].constraint = -1;
            }
        }
        SetBodyComboIndex(bodies[app->state.selectedRigidIndex], -1);
        for (int n = 0; n < kMaxEditRecords; ++n)
            if (BodyComboIndex(bodies[n]) > sel)
                SetBodyComboIndex(bodies[n], BodyComboIndex(bodies[n]) - 1);
        if (SendMessageA(GetDlgItem(hDlg, kBodyListCombo), CB_GETCOUNT, 0, 0) != 0) {
            if (BodyComboIndex(bodies[0]) == 0)
                app->state.selectedRigidIndex = 0;
        } else {
            app->state.selectedRigidIndex = -1;
        }
        SendMessageA(GetDlgItem(hDlg, kBodyListCombo), CB_SETCURSEL, 0, 0);
        ApplyBodyRecordToEdits(hDlg, app->state.selectedRigidIndex);
        if (SendMessageA(GetDlgItem(hDlg, kJointListCombo), CB_GETCOUNT, 0, 0) != 0) {
            if (joints[0].constraint == 0)
                app->state.selectedJointIndex = 0;
        } else {
            app->state.selectedJointIndex = -1;
        }
        SendMessageA(GetDlgItem(hDlg, kJointListCombo), CB_SETCURSEL, 0, 0);
        ApplyJointRecordToEdits(hDlg, app->state.selectedJointIndex);
        return 0;
    }
    case kDeleteJointButton: {
        const int sel =
            static_cast<int>(SendMessageA(GetDlgItem(hDlg, kJointListCombo), CB_GETCURSEL, 0, 0));
        SendMessageA(GetDlgItem(hDlg, kJointListCombo), CB_DELETESTRING, sel, 0);
        joints[app->state.selectedJointIndex].constraint = -1;
        for (int i = 0; i < kMaxEditRecords; ++i)
            if (joints[i].constraint > sel)
                --joints[i].constraint;
        if (SendMessageA(GetDlgItem(hDlg, kJointListCombo), CB_GETCOUNT, 0, 0) != 0) {
            if (joints[0].constraint == 0)
                app->state.selectedJointIndex = 0;
        } else {
            app->state.selectedJointIndex = -1;
        }
        SendMessageA(GetDlgItem(hDlg, kJointListCombo), CB_SETCURSEL, 0, 0);
        ApplyJointRecordToEdits(hDlg, app->state.selectedJointIndex);
        return 0;
    }
    case kCopyBodyButton:
        CollectBodyEdits(app);
        app->PhysicsEditor().copiedBody = bodies[app->state.selectedRigidIndex];
        return 0;
    case kPasteBodyButton: {
        Rigid& rb = bodies[app->state.selectedRigidIndex];
        const Rigid& src = app->PhysicsEditor().copiedBody;
        rb.boneIndex = src.boneIndex;
        rb.mode = src.mode;
        rb.kinematicFlag = src.kinematicFlag;
        rb.mass = src.mass;
        rb.linearDamping = src.linearDamping;
        rb.angularDamping = src.angularDamping;
        for (int axis = 0; axis < 3; ++axis) {
            rb.position[axis] = src.position[axis];
            rb.rotation[axis] = src.rotation[axis];
            rb.size[axis] = src.size[axis];
        }
        rb.shape = src.shape;
        ApplyBodyRecordToEdits(hDlg, app->state.selectedRigidIndex);
        return 0;
    }
    case kCopyJointButton:
        CollectJointEdits(app);
        app->PhysicsEditor().copiedJoint = joints[app->state.selectedJointIndex];
        return 0;
    case kPasteJointButton: {
        Joint& jt = joints[app->state.selectedJointIndex];
        const Joint& src = app->PhysicsEditor().copiedJoint;
        jt.rigidA = src.rigidA;
        jt.rigidB = src.rigidB;
        jt.position[0] = src.position[0];
        jt.position[1] = src.position[1];
        jt.position[2] = src.position[2];
        jt.rotation[0] = src.rotation[0];
        jt.rotation[1] = src.rotation[1];
        jt.rotation[2] = src.rotation[2];
        for (int f = 0; f < 12; ++f)
            jt.limits[f] = src.limits[f];
        for (int f = 0; f < 6; ++f)
            jt.springs[f] = src.springs[f];
        ApplyJointRecordToEdits(hDlg, app->state.selectedJointIndex);
        return 0;
    }
    case kShapeSphereRadio:
    case kShapeBoxRadio:
    case kShapeCapsuleRadio: {
        auto& body = bodies[app->state.selectedRigidIndex];
        body.shape = static_cast<std::uint8_t>(LOWORD(wParam) - kShapeSphereRadio);
        UpdateShapeControls(hDlg, body.shape, app->state.selectedRigidIndex);
        return 0;
    }
    case kPhysicalRadio:
    case kBoneFollowRadio:
    case kBoneAlignCheckbox: {
        auto& body = bodies[app->state.selectedRigidIndex];
        if (LOWORD(wParam) == kBoneAlignCheckbox) {
            if (body.mode)
                body.mode = body.mode == 2 ? 1 : 2;
        } else {
            const bool dynamic = LOWORD(wParam) == kPhysicalRadio;
            EnableWindow(GetDlgItem(hDlg, kBoneAlignCheckbox), dynamic);
            body.mode =
                dynamic ? (IsDlgButtonChecked(hDlg, kBoneAlignCheckbox) == BST_CHECKED ? 2 : 1) : 0;
        }
        body.kinematicFlag = body.mode == 2;
        return 0;
    }
    case kBodyPageRadio:
        CollectJointEdits(app);
        FlipPhysicsDialogPage(hDlg, 1);
        return 0;
    case kJointPageRadio:
        CollectBodyEdits(app);
        FlipPhysicsDialogPage(hDlg, 0);
        return 0;
    default:
        break;
    }

    if (control == IDOK || control == IDCANCEL) {
        SeekSelectedModelToCurrentFrame(app);
        if (control == IDOK) {
            CollectBodyEdits(app);
            CollectJointEdits(app);
            CommitPhysicsEdits(hDlg);
        }
        DestroyWindow(hDlg);
        if (control == IDOK)
            RemindEnhancedModelSave(*app);
        return control == IDOK;
    }
    if (HIWORD(wParam) != CBN_SELCHANGE)
        return 0;
    if (hCtrl == GetDlgItem(hDlg, kBodyListCombo)) {
        CollectBodyEdits(app);
        const int sel =
            static_cast<int>(SendMessageA(GetDlgItem(hDlg, kBodyListCombo), CB_GETCURSEL, 0, 0));
        for (int idx = 0; idx < kMaxEditRecords; ++idx) {
            if (BodyComboIndex(bodies[idx]) == sel) {
                ApplyBodyRecordToEdits(hDlg, idx);
                app->state.selectedRigidIndex = idx;
            }
        }
        return 0;
    }
    if (hCtrl == GetDlgItem(hDlg, kJointListCombo)) {
        CollectJointEdits(app);
        const int sel =
            static_cast<int>(SendMessageA(GetDlgItem(hDlg, kJointListCombo), CB_GETCURSEL, 0, 0));
        for (int idx = 0; idx < kMaxEditRecords; ++idx) {
            if (joints[idx].constraint == sel) {
                ApplyJointRecordToEdits(hDlg, idx);
                app->state.selectedJointIndex = idx;
            }
        }
        return 0;
    }
    if (hCtrl == GetDlgItem(hDlg, kBodyACombo)) {
        const int sel =
            static_cast<int>(SendMessageA(GetDlgItem(hDlg, kBodyACombo), CB_GETCURSEL, 0, 0));
        for (int idx = 0; idx < kMaxEditRecords; ++idx) {
            if (BodyComboIndex(bodies[idx]) == sel)
                joints[app->state.selectedJointIndex].rigidA = idx;
        }
        return 0;
    }
    if (hCtrl == GetDlgItem(hDlg, kBodyBCombo)) {
        const int sel =
            static_cast<int>(SendMessageA(GetDlgItem(hDlg, kBodyBCombo), CB_GETCURSEL, 0, 0));
        for (int idx = 0; idx < kMaxEditRecords; ++idx) {
            if (BodyComboIndex(bodies[idx]) == sel)
                joints[app->state.selectedJointIndex].rigidB = idx;
        }
        return 0;
    }
    if (hCtrl == GetDlgItem(hDlg, kBoneCombo)) {
        bodies[app->state.selectedRigidIndex].boneIndex =
            static_cast<int>(SendMessageA(GetDlgItem(hDlg, kBoneCombo), CB_GETCURSEL, 0, 0) &
                             0xFFFF) -
            1;
        return 0;
    }
    if (hCtrl == GetDlgItem(hDlg, kGroupCombo)) {
        bodies[app->state.selectedRigidIndex].group = static_cast<std::uint8_t>(
            SendMessageA(GetDlgItem(hDlg, kGroupCombo), CB_GETCURSEL, 0, 0));
        return 0;
    }
    if (hCtrl == GetDlgItem(hDlg, kPivotBoneCombo)) {
        PickPivotBone(hDlg);
        return 0;
    }
    return 0;
}

} // namespace mikudancestudio
