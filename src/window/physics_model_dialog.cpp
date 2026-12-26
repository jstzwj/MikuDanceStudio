#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <algorithm>
#include <new>
#include "enhanced_model_messages.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>

#include "../model/model_physics.hpp"
#include "../app/pump_input.hpp"

#include "mikudancestudio/global_key_layout.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/panel_controls.hpp"

namespace mikudancestudio {

namespace {
void ApplyBodyRecordToEdits(HWND hDlg, int idx);
void ApplyJointRecordToEdits(HWND hDlg, int idx);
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
constexpr int kLinLowerXEdit = 747;
constexpr int kSpringLinXEdit = 748;
constexpr int kJointRotXEdit = 754;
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

void ReadEditFloat(HWND hWnd, float& field, bool enter) {
    char text[256];
    GetWindowTextA(hWnd, text, enter ? 256 : 10);
    field = static_cast<float>(atof(text));
}
void ReadEditDegrees(HWND hWnd, float& field, bool enter) {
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

enum class JointValue {
    position,
    angle,
    distance,
    spring
};

template <class Record, class Visit> void VisitJointFields(Record& joint, Visit visit) {
    constexpr int limits[] = {kLinUpperXEdit, kLinUpperYEdit, kLinUpperZEdit, kLinLowerXEdit,
                              kLinLowerYEdit, kLinLowerZEdit, kAngUpperXEdit, kAngUpperYEdit,
                              kAngUpperZEdit, kAngLowerXEdit, kAngLowerYEdit, kAngLowerZEdit};
    for (int i = 0; i < 3; ++i)
        visit(kJointPosXEdit + i, joint.position[i], JointValue::position);
    for (int i = 0; i < 3; ++i)
        visit(kJointRotXEdit + i, joint.rotation[i], JointValue::angle);
    for (int i = 0; i < 12; ++i)
        visit(limits[i], joint.limits[i], i < 6 ? JointValue::distance : JointValue::angle);
    for (int i = 0; i < 6; ++i)
        visit(kSpringLinXEdit + i, joint.springs[i], JointValue::spring);
}

float ReadJointYLimit(HWND dialog, HWND edit) {
    float degrees;
    ReadEditFloat(edit, degrees, false);
    if (degrees <= -90 || degrees >= 90) {
        if (g_Block->EnglishUI())
            MessageBoxA(dialog, "y-axis limit must between -90 to 90", "angle limit", MB_OK);
        else
            MessageBoxA(dialog, kMsgAngleLimitJp, kCaptionAngleLimitJp, MB_OK);
        degrees = degrees > 0 ? 80.f : -80.f;
        SetWindowTextA(edit, degrees > 0 ? "80.00" : "-80.00");
    }
    return static_cast<float>(ViewportDragScalar(degrees) / 180 * kPiShort);
}

void ReadJointFields(HWND dialog, Joint& joint, int confirmedId = 0) {
    const bool enter = confirmedId != 0;
    VisitJointFields(joint, [&](int id, float& field, JointValue type) {
        if (enter && id != confirmedId)
            return;
        HWND edit = GetDlgItem(dialog, id);
        if (!enter && (id == kAngUpperYEdit || id == kAngLowerYEdit))
            field = ReadJointYLimit(dialog, edit);
        else if (type == JointValue::angle)
            ReadEditDegrees(edit, field, enter);
        else
            ReadEditFloat(edit, field, enter);
    });
}

void ShowJointField(HWND dialog, int id, float field, JointValue type) {
    char text[64];
    const auto value =
        type == JointValue::angle ? ViewportDragScalar(field) / kPiShort * 180 : field;
    sprintf_s(text, type == JointValue::position ? "%5.4f" : "%3.2f", value);
    SetDlgItemTextA(dialog, id, text);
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
    ReadJointFields(hDlg, jt, id);
    return 0;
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
        body.bodyId = -1;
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
        dst.bodyId = static_cast<int>(i);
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
    while (slot < kMaxEditRecords && bodies[slot].bodyId >= 0)
        ++slot;

    if (slot == kMaxEditRecords)
        return;
    Rigid& rb = bodies[slot];
    rb.jpText = rb.enText = nullptr;
    rb.body = nullptr;
    sprintf_s(rb.name, sizeof rb.name, "BODY_%d", slot);
    const LRESULT comboIndex = SendMessageA(GetDlgItem(hDlg, kBodyListCombo), CB_ADDSTRING, 0,
                                            reinterpret_cast<LPARAM>(rb.name));
    SendMessageA(GetDlgItem(hDlg, kBodyACombo), CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(rb.name));
    SendMessageA(GetDlgItem(hDlg, kBodyBCombo), CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(rb.name));
    rb.bodyId = static_cast<int>(comboIndex);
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
    auto& joint = app->PhysicsEditor().joints[app->state.selectedJointIndex];
    HWND dialog = app->FrameCopyOrPhysicsDialog();
    GetDlgItemTextA(dialog, kJointNameEdit, joint.name, sizeof joint.name);
    ReadJointFields(dialog, joint);
}

void AddJoint(HWND hDlg) {
    MMDApp* app = g_Block;
    auto& bodies = app->PhysicsEditor().bodies;
    auto& joints = app->PhysicsEditor().joints;

    if (std::none_of(bodies.begin(), bodies.end(),
                     [](const Rigid& body) { return body.bodyId >= 0; })) {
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
    jt.jpText = jt.enText = nullptr;
    sprintf_s(jt.name, sizeof jt.name, "JOINT_%d", slot);
    const LRESULT comboIndex = SendMessageA(GetDlgItem(hDlg, kJointListCombo), CB_ADDSTRING, 0,
                                            reinterpret_cast<LPARAM>(jt.name));
    jt.constraint = static_cast<int>(comboIndex);
    SendMessageA(GetDlgItem(hDlg, kJointListCombo), CB_SETCURSEL, comboIndex, 0);

    jt.rigidA = jt.rigidB = 0;
    std::fill_n(jt.position, 3, 0.f);
    std::fill_n(jt.rotation, 3, 0.f);
    std::fill_n(jt.limits, 12, 0.f);
    std::fill_n(jt.springs, 6, 0.f);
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

void SwitchPhysicsPage(HWND dialog, bool joints) {
    auto& app = *g_Block;
    if (joints)
        CollectBodyEdits(&app);
    else
        CollectJointEdits(&app);
    for (int id = kBodyPageFirst; id <= kJointPageLast; ++id)
        ShowWindow(GetDlgItem(dialog, id), ((id >= kJointPageFirst) == joints) ? SW_SHOW : SW_HIDE);
    app.state.physicsEditorJointPage = joints;
}

void PickPivotBone(HWND dialog, int row) {
    auto& app = *g_Block;
    auto* model = app.SelectedModel();
    if (!model || row < 0 || static_cast<unsigned>(row) >= model->boneCount)
        return;
    auto& joint = app.PhysicsEditor().joints[app.state.selectedJointIndex];
    const auto& bone = model->boneTable[row];
    for (int axis = 0; axis < 3; ++axis) {
        joint.position[axis] = bone.position[axis];
        ShowJointField(dialog, kJointPosXEdit + axis, joint.position[axis], JointValue::position);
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

void ApplyJointRecordToEdits(HWND dialog, int slot) {
    auto& editor = g_Block->PhysicsEditor();
    for (int id = kDeleteJointButton; id <= kAngUpperZEdit; ++id)
        EnableWindow(GetDlgItem(dialog, id), slot >= 0);
    if (slot < 0) {
        SendDlgItemMessageA(dialog, kBodyACombo, CB_SETCURSEL, 0, 0);
        SendDlgItemMessageA(dialog, kBodyBCombo, CB_SETCURSEL, 0, 0);
        SendDlgItemMessageA(dialog, kPivotBoneCombo, CB_SETCURSEL, -1, 0);
        for (int id = kJointPosXEdit; id <= kAngUpperZEdit; ++id)
            SetDlgItemTextA(dialog, id, "");
        return;
    }
    const auto& joint = editor.joints[slot];
    SetDlgItemTextA(dialog, kJointNameEdit, joint.name);
    const auto bodyRow = [&](int index) {
        return index >= 0 && index < kMaxEditRecords ? editor.bodies[index].bodyId : -1;
    };
    SendDlgItemMessageA(dialog, kBodyACombo, CB_SETCURSEL, bodyRow(joint.rigidA), 0);
    SendDlgItemMessageA(dialog, kBodyBCombo, CB_SETCURSEL, bodyRow(joint.rigidB), 0);
    VisitJointFields(joint, [&](int id, float value, JointValue type) {
        ShowJointField(dialog, id, value, type);
    });
}

template <class Record>
int FindSlot(const std::vector<Record>& records, std::int32_t Record::* index, int row) {
    const auto entry = std::find_if(records.begin(), records.end(),
                                    [&](const Record& record) { return record.*index == row; });
    return entry == records.end() ? -1 : static_cast<int>(entry - records.begin());
}

void ChangePhysicsSelection(HWND dialog, HWND combo, int control) {
    const int row = static_cast<int>(SendMessageA(combo, CB_GETCURSEL, 0, 0));
    if (row < 0)
        return;
    auto& app = *g_Block;
    auto& editor = app.PhysicsEditor();
    auto& bodyIndex = app.state.selectedRigidIndex;
    auto& jointIndex = app.state.selectedJointIndex;
    switch (control) {
    case kBodyListCombo:
        CollectBodyEdits(&app);
        bodyIndex = FindSlot(editor.bodies, &Rigid::bodyId, row);
        ApplyBodyRecordToEdits(dialog, bodyIndex);
        break;
    case kJointListCombo:
        CollectJointEdits(&app);
        jointIndex = FindSlot(editor.joints, &Joint::constraint, row);
        ApplyJointRecordToEdits(dialog, jointIndex);
        break;
    case kBodyACombo:
    case kBodyBCombo: {
        const int slot = FindSlot(editor.bodies, &Rigid::bodyId, row);
        if (slot >= 0 && jointIndex >= 0) {
            auto& joint = editor.joints[jointIndex];
            (control == kBodyACombo ? joint.rigidA : joint.rigidB) = slot;
        }
        break;
    }
    case kBoneCombo:
        if (bodyIndex >= 0)
            editor.bodies[bodyIndex].boneIndex = row - 1;
        break;
    case kGroupCombo:
        if (bodyIndex >= 0)
            editor.bodies[bodyIndex].group = static_cast<std::uint8_t>(row);
        break;
    case kPivotBoneCombo:
        if (jointIndex >= 0)
            PickPivotBone(dialog, row);
        break;
    }
}

void RemoveJoint(HWND dialog, Joint& joint, int row) {
    SendDlgItemMessageA(dialog, kJointListCombo, CB_DELETESTRING, row, 0);
    joint.constraint = -1;
    for (auto& other : g_Block->PhysicsEditor().joints)
        if (other.constraint > row)
            --other.constraint;
}

void RemovePhysicsSelection(HWND dialog, bool removeBody) {
    auto& app = *g_Block;
    auto& editor = app.PhysicsEditor();
    auto& bodyIndex = app.state.selectedRigidIndex;
    auto& jointIndex = app.state.selectedJointIndex;
    // MMD reselects row zero but changes the active slot only when slot zero owns it.
    auto selectFirst = [&](int combo, int firstRow, int& slot) {
        if (!SendDlgItemMessageA(dialog, combo, CB_GETCOUNT, 0, 0))
            slot = -1;
        else if (firstRow == 0)
            slot = 0;
        SendDlgItemMessageA(dialog, combo, CB_SETCURSEL, 0, 0);
    };
    if (removeBody) {
        const int row =
            static_cast<int>(SendDlgItemMessageA(dialog, kBodyListCombo, CB_GETCURSEL, 0, 0));
        if (row < 0)
            return;
        for (int combo : {kBodyListCombo, kBodyACombo, kBodyBCombo})
            SendDlgItemMessageA(dialog, combo, CB_DELETESTRING, row, 0);
        for (auto& joint : editor.joints)
            if (joint.constraint >= 0 && (joint.rigidA == bodyIndex || joint.rigidB == bodyIndex))
                RemoveJoint(dialog, joint, joint.constraint);
        editor.bodies[bodyIndex].bodyId = -1;
        for (auto& other : editor.bodies)
            if (other.bodyId > row)
                --other.bodyId;
        selectFirst(kBodyListCombo, editor.bodies.front().bodyId, bodyIndex);
        ApplyBodyRecordToEdits(dialog, bodyIndex);
    } else {
        const int row =
            static_cast<int>(SendDlgItemMessageA(dialog, kJointListCombo, CB_GETCURSEL, 0, 0));
        if (row < 0)
            return;
        RemoveJoint(dialog, editor.joints[jointIndex], row);
    }
    selectFirst(kJointListCombo, editor.joints.front().constraint, jointIndex);
    ApplyJointRecordToEdits(dialog, jointIndex);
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
    case kDeleteBodyButton:
    case kDeleteJointButton:
        RemovePhysicsSelection(hDlg, control == kDeleteBodyButton);
        return 0;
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
        std::copy_n(src.position, 3, jt.position);
        std::copy_n(src.rotation, 3, jt.rotation);
        std::copy_n(src.limits, 12, jt.limits);
        std::copy_n(src.springs, 6, jt.springs);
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
    case kJointPageRadio:
        SwitchPhysicsPage(hDlg, control == kJointPageRadio);
        return 0;
    default:
        break;
    }

    if (control == IDOK || control == IDCANCEL) {
        SeekSelectedModelToCurrentFrame(app);
        if (control == IDOK) {
            CollectBodyEdits(app);
            CollectJointEdits(app);
            auto* model = app->SelectedModel();
            if (!model || !ApplyModelPhysics(*model, app->PhysicsEditor())) {
                MessageBeep(MB_ICONWARNING);
                return TRUE;
            }
        }
        DestroyWindow(hDlg);
        if (control == IDOK)
            RemindEnhancedModelSave(*app);
        return control == IDOK;
    }
    if (HIWORD(wParam) == CBN_SELCHANGE && hCtrl && hCtrl == GetDlgItem(hDlg, control))
        ChangePhysicsSelection(hDlg, hCtrl, control);
    return 0;
}

} // namespace mikudancestudio
