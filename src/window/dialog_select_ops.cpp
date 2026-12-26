#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "outside_parent.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include "../model/bone_rotation.hpp"
#include "../model/external_parent.hpp"

#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/model.hpp"
#include "../model/model_order.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "../model/selected_keys.hpp"

namespace mikudancestudio {
namespace {

constexpr int kSourceBone = panel::kBoneNameCombo;
constexpr int kParentModel = panel::kMorphNameCombo;
constexpr int kParentBone = panel::kGroupNameCombo;
constexpr int kRegisterPose = 630;
constexpr int kRegisterBindings = 632;
constexpr int kFirstReadout = 688;
constexpr int kNone = 0;
constexpr int kFirstModel = 2;

const char kJpRoot[] = "\x83\x8b\x81\x5b\x83\x67";
const char kJpNone[] = "\x82\xc8\x82\xb5";
const char kJpGround[] = "\x92\x6e\x96\xca";

int Selection(HWND dialog, int id) {
    return static_cast<int>(SendDlgItemMessageA(dialog, id, CB_GETCURSEL, 0, 0));
}

void AddChoice(HWND combo, const char* name, int index) {
    const auto row = SendMessageA(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
    if (row >= 0)
        SendMessageA(combo, CB_SETITEMDATA, row, index);
}

void SelectChoice(HWND combo, int index) {
    const int count = static_cast<int>(SendMessageA(combo, CB_GETCOUNT, 0, 0));
    for (int i = 0; i < count; ++i) {
        if (SendMessageA(combo, CB_GETITEMDATA, i, 0) == index) {
            SendMessageA(combo, CB_SETCURSEL, i, 0);
            return;
        }
    }
}

enum class PoseUse {
    Preview,
    Register
};

struct RelativePose {
    D3DXMATRIX matrix;
    D3DXVECTOR3 translation;
};

bool ComputeRelativePose(const MMDApp& app, const mdl::BoneOrderEntry& binding, PoseUse use,
                         RelativePose& pose) {
    const auto& model = *app.SelectedModel();
    if (binding.boneIndex < 0 || static_cast<unsigned>(binding.boneIndex) >= model.boneCount)
        return false;
    const auto& bone = model.boneTable[binding.boneIndex];
    pose.matrix = d3dx::LoadMatrix(bone.matInit);
    D3DXMATRIX inverse{};
    if (binding.linkedModel >= 0) {
        if (binding.linkedModel >= kModelSlotCount)
            return false;
        const auto* target = app.ModelSlot(binding.linkedModel);
        if (!target || static_cast<unsigned>(binding.linkedBone) >= target->boneCount)
            return false;
        const auto& parent = target->boneTable[binding.linkedBone];
        const auto* transform = use == PoseUse::Preview ? parent.matInit : parent.matExtra;
        inverse = ExternalParentMatrix(parent, transform, &bone);
        D3DXMatrixInverse(&inverse, nullptr, &inverse);
        D3DXMatrixMultiply(&pose.matrix, &pose.matrix, &inverse);
    } else if (binding.linkedModel == -1 && bone.parent >= 0) {
        const auto parent = d3dx::LoadMatrix(model.boneTable[bone.parent].matInit);
        D3DXMatrixInverse(&inverse, nullptr, &parent);
        D3DXMatrixMultiply(&pose.matrix, &pose.matrix, &inverse);
    }

    const D3DXVECTOR3 pivot{bone.position[0], bone.position[1], bone.position[2]};
    D3DXVECTOR4 position;
    D3DXVec3Transform(&position, &pivot, &pose.matrix);
    pose.translation = {position.x - pivot.x, position.y - pivot.y, position.z - pivot.z};
    return true;
}

} // namespace

INT_PTR CALLBACK OutsideParentDialog::DialogProc(HWND dialog, UINT message, WPARAM command,
                                                 LPARAM data) {
    if (message == WM_INITDIALOG) {
        SetWindowLongPtrA(dialog, DWLP_USER, data);
        reinterpret_cast<OutsideParentDialog*>(data)->Initialize(dialog);
    } else if (message == WM_COMMAND) {
        auto* editor = reinterpret_cast<OutsideParentDialog*>(GetWindowLongPtrA(dialog, DWLP_USER));
        if (editor)
            editor->Command(LOWORD(command), HIWORD(command));
    }
    return FALSE;
}

void OutsideParentDialog::Command(int id, int notification) {
    switch (id) {
    case IDCANCEL:
        // Closing also completes a session that has already registered keys.
        EndDialog(dialog_, IDOK);
        break;
    case panel::kBonePrevButton:
    case panel::kBoneNextButton: {
        const int next = Selection(dialog_, kSourceBone) + (id == panel::kBoneNextButton ? 1 : -1);
        if (next >= 0 && next < static_cast<int>(bindings_.size())) {
            SendDlgItemMessageA(dialog_, kSourceBone, CB_SETCURSEL, next, 0);
            SelectSource();
        }
        break;
    }
    case kRegisterPose:
        RegisterPose();
        break;
    case kRegisterBindings:
        RegisterBindings();
        break;
    default:
        if (notification != CBN_SELCHANGE)
            return;
        if (id == kSourceBone)
            SelectSource();
        else if (id == kParentModel)
            PopulateTargetBones(false);
        else if (id == kParentBone)
            SelectTargetBone();
    }
}

void OutsideParentDialog::Initialize(HWND dialog) {
    dialog_ = dialog;
    registered_ = false;
    const auto& model = *app_.SelectedModel();
    bindings_ = mdl::CopyBoneBindings(model.boneOrderTable, model.boneOrderCount);
    const bool english = app_.state.englishUI != 0;
    const HWND source = GetDlgItem(dialog, kSourceBone);
    const HWND parents = GetDlgItem(dialog, kParentModel);
    SendMessageA(source, CB_RESETCONTENT, 0, 0);
    SendMessageA(parents, CB_RESETCONTENT, 0, 0);
    AddChoice(source, english ? "root" : kJpRoot, -1);
    int selected = bindings_.size() > 1 ? 1 : 0;
    for (std::size_t i = 1; i < bindings_.size(); ++i) {
        const int index = bindings_[i].boneIndex;
        const auto& bone = model.boneTable[index];
        AddChoice(source, english ? bone.nameEn : bone.name, index);
        if (model.selectedBone == index)
            selected = static_cast<int>(i);
    }
    SendMessageA(source, CB_SETCURSEL, selected, 0);
    AddChoice(parents, english ? "non" : kJpNone, -1);
    AddChoice(parents, english ? "ground" : kJpGround, -2);
    ForEachOrderedModel(app_, ModelOrder::Calculation,
                        [&](int slot, const mdl::ModelRecord& target) {
                            const char* name = english ? target.nameEn : target.name;
                            char current[256];
                            if (slot == app_.SelectedModelSlot()) {
                                sprintf_s(current, "(%s)", name);
                                name = current;
                            }
                            AddChoice(parents, name, slot);
                        });
    SelectSource();
}

mdl::BoneOrderEntry* OutsideParentDialog::CurrentBinding() {
    const int row = Selection(dialog_, kSourceBone);
    return row >= 0 && row < static_cast<int>(bindings_.size()) ? &bindings_[row] : nullptr;
}

void OutsideParentDialog::SelectSource() {
    if (const auto* entry = CurrentBinding()) {
        SelectChoice(GetDlgItem(dialog_, kParentModel), entry->linkedModel);
        PopulateTargetBones(true);
    }
}

void OutsideParentDialog::PopulateTargetBones(bool restore) {
    auto* entry = CurrentBinding();
    const int row = Selection(dialog_, kParentModel);
    if (!entry || row < 0)
        return;

    const HWND combo = GetDlgItem(dialog_, kParentBone);
    SendMessageA(combo, CB_RESETCONTENT, 0, 0);
    if (row < kFirstModel) {
        entry->linkedModel = row == kNone ? -1 : -2;
        entry->linkedBone = 0;
        AddChoice(combo, "------", 0);
        SendMessageA(combo, CB_SETCURSEL, 0, 0);
    } else {
        const auto slot = SendDlgItemMessageA(dialog_, kParentModel, CB_GETITEMDATA, row, 0);
        if (slot < 0 || slot >= kModelSlotCount || !app_.ModelSlot(slot))
            return;
        entry->linkedModel = static_cast<int>(slot);
        const auto& model = *app_.ModelSlot(entry->linkedModel);
        for (unsigned i = 0; i < model.boneCount; ++i) {
            const auto& bone = model.boneTable[i];
            if (bone.type < mdl::BoneType::InertTip || bone.type == mdl::BoneType::FixedAxis)
                AddChoice(combo, app_.state.englishUI ? bone.nameEn : bone.name, i);
        }
        if (restore) {
            SelectChoice(combo, entry->linkedBone);
        } else {
            SendMessageA(combo, CB_SETCURSEL, 0, 0);
            entry->linkedBone = 0;
        }
    }
    Preview();
}

void OutsideParentDialog::SelectTargetBone() {
    auto* entry = CurrentBinding();
    const int row = Selection(dialog_, kParentBone);
    if (!entry || row < 0)
        return;
    const auto bone = SendDlgItemMessageA(dialog_, kParentBone, CB_GETITEMDATA, row, 0);
    if (bone < 0)
        return;
    entry->linkedBone = static_cast<int>(bone);
    Preview();
}

void OutsideParentDialog::FinishRegistration(bool pose) {
    app_.LastRegisteredFrame() =
        std::max(app_.LastRegisteredFrame(), app_.SelectedModel()->maxFrame);
    PanelPaint(&app_);
    if (pose)
        SelectionReeval(&app_);
    registered_ = true;
}

void OutsideParentDialog::RegisterBindings() {
    auto& model = *app_.SelectedModel();
    app_.SceneModified() = 1;
    mdl::ClearModelKeySelection(model);
    std::copy(bindings_.begin(), bindings_.end(), model.boneOrderTable);
    RegisterDisplayKeyCurrent(&model, app_.CurrentFrame());
    FinishRegistration(false);
}

void OutsideParentDialog::RegisterPose() {
    const auto* rec = CurrentBinding();
    RelativePose pose;
    if (!rec || !ComputeRelativePose(app_, *rec, PoseUse::Register, pose))
        return;

    auto* model = app_.SelectedModel();
    auto& bone = model->boneTable[rec->boneIndex];
    bone.trans[0] = pose.translation.x;
    bone.trans[1] = pose.translation.y;
    bone.trans[2] = pose.translation.z;
    pose.matrix._41 = pose.matrix._42 = pose.matrix._43 = 0.0f;
    D3DXQUATERNION rotation;
    D3DXQuaternionRotationMatrix(&rotation, &pose.matrix);
    bone_rotation::StoreRotation(bone.rotQuat, rotation);

    app_.SceneModified() = 1;
    std::fill_n(model->boneSelection, model->boneCount, 0);
    model->boneSelection[rec->boneIndex] = 1;
    RegisterSelectedBoneKeys(model, app_.CurrentFrame(), app_.PlaybackPhysicsMode());
    FinishRegistration(true);
}

void OutsideParentDialog::Preview() {
    const auto* rec = CurrentBinding();
    RelativePose pose;
    if (!rec || !ComputeRelativePose(app_, *rec, PoseUse::Preview, pose)) {
        for (int i = 0; i < 6; ++i)
            SetDlgItemTextA(dialog_, kFirstReadout + i, "------");
        EnableWindow(GetDlgItem(dialog_, kRegisterPose), FALSE);
        return;
    }
    const auto& m = pose.matrix;
    float values[6] = {pose.translation.x, pose.translation.y, pose.translation.z};
    float& pitch = values[3];
    float& roll = values[4];
    float& yaw = values[5];
#if defined(_M_X64)
    yaw = atan2f(m.m[0][1], m.m[1][1]);
    pitch = asinf(-m.m[2][1]);
    roll = atan2f(m.m[2][0], m.m[2][2]);
    const float c = cosf(pitch);
#else
    yaw = static_cast<float>(
        std::atan2(static_cast<double>(m.m[0][1]), static_cast<double>(m.m[1][1])));
    pitch = static_cast<float>(std::asin(-static_cast<double>(m.m[2][1])));
    roll = static_cast<float>(
        std::atan2(static_cast<double>(m.m[2][0]), static_cast<double>(m.m[2][2])));
    const float c = static_cast<float>(std::cos(static_cast<double>(pitch)));
#endif
    constexpr float kEulerEpsilon = 0.000001f;
    if (std::fabs(static_cast<double>(c)) < kEulerEpsilon) {
        yaw += m.m[0][1] <= 0.0f ? -3.141592f : 3.141592f;
        roll += m.m[2][0] <= 0.0f ? -3.141592f : 3.141592f;
    }
    for (auto* angle : {&pitch, &roll, &yaw})
        if (std::fabs(*angle) < kEulerEpsilon)
            *angle = 0.0f;
    constexpr float kPiDeg = 3.141592025756836f;
#if defined(_M_X64)
    pitch = static_cast<float>(pitch / kPiDeg) * 180.0f;
    roll = static_cast<float>(roll / -kPiDeg) * 180.0f;
    yaw = static_cast<float>(yaw / -kPiDeg) * 180.0f;
#else
    pitch = static_cast<float>(static_cast<double>(pitch) / kPiDeg * 180.0);
    roll = static_cast<float>(-static_cast<double>(roll) / kPiDeg * 180.0);
    yaw = static_cast<float>(180.0 * (-static_cast<double>(yaw) / kPiDeg));
#endif
    for (auto* angle : {&pitch, &roll, &yaw})
        if (std::fabs(*angle) < 1e-7f)
            *angle = 0.0f;

    for (int i = 0; i < 6; ++i) {
        char text[0x100];
        sprintf_s(text, 0x100, "%f", values[i]);
        SetWindowTextA(GetDlgItem(dialog_, kFirstReadout + i), text);
    }
    EnableWindow(GetDlgItem(dialog_, kRegisterPose), TRUE);
}

} // namespace mikudancestudio
