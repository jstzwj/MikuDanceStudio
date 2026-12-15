// ===========================================================================
// Misc dialog bodies: frame-control apply, reorder fill, accessory-edit init, physics ON/OFF apply
// ===========================================================================
// Split out of src/window/command_view_menu.cpp (the menu-251..302 command
// family) so the dialog's helper bodies can be ported independently.
// Every function keeps its original x86 VA; behaviour notes live in the
// per-function comments.  The x64 confirmation addresses (MikuMikuDance
// v932x64) are recorded per function:
//   ApplyCameraFrameScaleAdd  ->  sub_7FF7CB4BC330   (called by camera dialog proc sub_7FF7CB478860, x86 0x43DAD0)
//   ApplyBoneFrameScaleAdd ->  sub_7FF7CB4BC9C0   (called by bone dialog proc sub_7FF7CB4789D0, x86 0x43E000)
//   SnapshotSelectedKeysForUndo ->  sub_7FF7CB4EEBD0   (bone apply's pre-loop undo registration)
//   ApplyMorphScaleAdd  ->  sub_7FF7CB4BD120   (called by dialog proc sub_7FF7CB478B40)
//   ApplyPhysicsOnOff  ->  sub_7FF7CB4BED40   (called by dialog proc sub_7FF7CB4BEC00)
// =========================================================================//
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <commctrl.h>
#include <commdlg.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <new>

#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/global_key_layout.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "../model/bone_edit_history.hpp"

namespace mikudancestudio {

// ===========================================================================
// 0x0043DAD0 - case-242 camera "frame control" apply (x64 sub_7FF7CB4BC330)
// ===========================================================================
// Reads the 16 edits 686..701 as eight (scale, add) pairs and applies each
// pair to every selected camera key (camera track app+0x374, 84-byte
// CameraKey records, 10000 of them, gated on the +0x48 selection byte):
//   pair  field                add conversion
//   0     eye.x    (+0x10)     -
//   1     eye.y    (+0x14)     -
//   2     eye.z    (+0x18)     -
//   3     target.x (+0x1C)     * -3.141592 / 180
//   4     target.y (+0x20)     *  3.141592 / 180
//   5     target.z (+0x24)     *  3.141592 / 180
//   6     distance (+0x0C)     -
//   7     fov      (+0x44 int) -
// A pair is skipped when scale == 1.0 and add == 0.0 (the dialog's default
// prefill).  Tail: camera seek (x64 sub_7FF7CB479C30 == the ported 0x42E640
// ReloadModels), PostViewRefresh, dirty 0xA0B0D = 1.
// =========================================================================//
void ApplyCameraFrameScaleAdd(MMDApp* app, HWND hDlg) { // VA 0x0043DAD0
    float scale[8];
    float add[8];
    char buf[20];
    for (int pair = 0; pair < 8; ++pair) {
        GetWindowTextA(GetDlgItem(hDlg, panel::kCamMulPosXScaleEdit + 2 * pair), buf, 20);
        scale[pair] = static_cast<float>(atof(buf));
        GetWindowTextA(GetDlgItem(hDlg, panel::kCamMulPosXOffsetEdit + 2 * pair), buf, 20);
        add[pair] = static_cast<float>(atof(buf));
    }
    // degree -> radian on the three target-angle adds (target.x negated)
    add[3] = static_cast<float>(add[3] * -3.141592) / 180.0f;
    add[4] = static_cast<float>(add[4] * 3.141592) / 180.0f;
    add[5] = static_cast<float>(add[5] * 3.141592) / 180.0f;

    mdl::CameraKey* keys = app->CameraKeys();
    for (std::size_t i = 0; i < mdl::kTimelineKeyCapacity; ++i) {
        mdl::CameraKey& key = keys[i];
        if (key.selected == 0)
            continue;
        if (scale[0] != 1.0f || add[0] != 0.0f)
            key.eye[0] = static_cast<float>(scale[0] * key.eye[0]) + add[0];
        if (scale[1] != 1.0f || add[1] != 0.0f)
            key.eye[1] = static_cast<float>(scale[1] * key.eye[1]) + add[1];
        if (scale[2] != 1.0f || add[2] != 0.0f)
            key.eye[2] = static_cast<float>(scale[2] * key.eye[2]) + add[2];
        if (scale[3] != 1.0f || add[3] != 0.0f)
            key.target[0] = static_cast<float>(scale[3] * key.target[0]) + add[3];
        if (scale[4] != 1.0f || add[4] != 0.0f)
            key.target[1] = static_cast<float>(scale[4] * key.target[1]) + add[4];
        if (scale[5] != 1.0f || add[5] != 0.0f)
            key.target[2] = static_cast<float>(scale[5] * key.target[2]) + add[5];
        if (scale[6] != 1.0f || add[6] != 0.0f)
            key.distance = static_cast<float>(scale[6] * key.distance) + add[6];
        if (scale[7] != 1.0f || add[7] != 0.0f)
            key.fov = static_cast<int>(static_cast<float>(
                static_cast<float>(static_cast<float>(key.fov) * scale[7]) + add[7]));
    }
    ReloadModels(app);    // 0x42E640 (x64 sub_7FF7CB479C30)
    PostViewRefresh(app); // 0x40D130 (x64 sub_7FF7CB440DD0)
    app->SceneModified() = 1;
}

// ===========================================================================
// 0x0043E000 - case-251 bone "frame control" apply (x64 sub_7FF7CB4BC9C0)
// ===========================================================================
// Reads the 12 edits 686..697 as six (scale, add) pairs and applies them to
// every allocated bone key of the current model (model slot app+0x13E0,
// bone-key table model+0x2790, 600000 60-byte records, gate = allocated
// byte +56):
//   pair  edits   field
//   0     686/687 position.x (+0x1C)
//   1     688/689 position.y (+0x20)
//   2     690/691 position.z (+0x24)
//   3     692/693 euler X angle (add enters as +deg * pi / 180)
//   4     694/695 euler Y angle (add enters as -deg * pi / 180)
//   5     696/697 euler Z angle (add enters as -deg * pi / 180)
// A position pair is skipped when scale == 1.0 and add == 0.0.  Before the
// loop the original registers the bone undo snapshot
// (SnapshotSelectedKeysForUndo) unconditionally - even when every pair
// is the identity.
// The rotation block runs when any rotation scale != 1.0 or converted
// add != 0.0: it builds the key quaternion's matrix (quat at +0x28) and
// decomposes it as Rz*Rx*Ry, the same extraction as the select-dialog
// display twin sub_7FF7CB4BB3E0 (RefreshSelectNavDisplay in
// dialog_select_ops.cpp):
//   z = atan2f(_12, _22); x = asinf(-_32); y = atan2f(_31, _33)
//   gimbal patch when |cosf(x)| < 1e-6 (x64 0x7FF7CB4BCF3B..F84):
//     z += _12 > 0 ? +3.141592 : -3.141592
//     y += _31 > 0 ? +3.141592 : -3.141592
// then scales + adds each angle (z takes pair 5, x pair 3, y pair 4),
// rebuilds Rz * Rx * Ry (rotZ, mul rotX, mul rotY) and writes the
// quaternion back via D3DXQuaternionRotationMatrix.
// =========================================================================//
void ApplyBoneFrameScaleAdd(MMDApp* app, HWND hDlg) { // VA 0x0043E000
    mdl::ModelRecord* model = app->ModelSlot(app->state.slotIdx);
    if (model == nullptr)
        return;


    float scale[6];
    float add[6];
    char buf[20];
    for (int pair = 0; pair < 6; ++pair) {
        GetWindowTextA(GetDlgItem(hDlg, panel::kBoneMulPosXScaleEdit + 2 * pair), buf, 20);
        scale[pair] = static_cast<float>(atof(buf));
        GetWindowTextA(GetDlgItem(hDlg, panel::kBoneMulPosXOffsetEdit + 2 * pair), buf, 20);
        add[pair] = static_cast<float>(atof(buf));
    }
    // degree -> radian on the three rotation adds (X positive, Y/Z negated)
    add[3] = static_cast<float>(add[3] * 3.141592) / 180.0f;
    add[4] = static_cast<float>(add[4] * -3.141592) / 180.0f;
    add[5] = static_cast<float>(add[5] * -3.141592) / 180.0f;

    SnapshotSelectedKeysForUndo(model, app->state.currentFrame);

    mdl::BoneKey* keys = model->boneKeys;
    d3dx::D3DXMATRIXF quatMatrix{};
    d3dx::D3DXMATRIXF rotation{};
    d3dx::D3DXMATRIXF axis{};
    for (std::size_t i = 0; i < mdl::kBoneKeyCapacity; ++i) {
        mdl::BoneKey& key = keys[i];
        if (key.allocated == 0)
            continue;
        if (scale[0] != 1.0f || add[0] != 0.0f)
            key.position[0] = static_cast<float>(scale[0] * key.position[0]) + add[0];
        if (scale[1] != 1.0f || add[1] != 0.0f)
            key.position[1] = static_cast<float>(scale[1] * key.position[1]) + add[1];
        if (scale[2] != 1.0f || add[2] != 0.0f)
            key.position[2] = static_cast<float>(scale[2] * key.position[2]) + add[2];
        if (scale[3] != 1.0f || scale[4] != 1.0f || scale[5] != 1.0f || add[3] != 0.0f ||
            add[4] != 0.0f || add[5] != 0.0f) {
            d3dx::Api::matrixRotationQuaternion(&quatMatrix, key.rotation);
            float zAngle = atan2f(quatMatrix.m[0][1], quatMatrix.m[1][1]);
            float xAngle = asinf(-quatMatrix.m[2][1]);
            float yAngle = atan2f(quatMatrix.m[2][0], quatMatrix.m[2][2]);
            if (1e-6f > fabsf(cosf(xAngle))) { // gimbal lock
                zAngle += quatMatrix.m[0][1] > 0.0f ? 3.141592f : -3.141592f;
                yAngle += quatMatrix.m[2][0] > 0.0f ? 3.141592f : -3.141592f;
            }
            d3dx::Api::rotZ(&rotation, zAngle * scale[5] + add[5]);
            d3dx::Api::rotX(&axis, xAngle * scale[3] + add[3]);
            d3dx::Api::multiply(&rotation, &rotation, &axis);
            d3dx::Api::rotY(&axis, yAngle * scale[4] + add[4]);
            d3dx::Api::multiply(&rotation, &rotation, &axis);
            d3dx::Api::quatFromMatrix(key.rotation, &rotation);
        }
    }
    PanelPaint(app);        // 0x414610 (x64 sub_7FF7CB480EA0)
    SelectionReeval(app);
    SeekModelFrame(*model, app->state.currentFrame,
                   app->state.playbackPhysicsMode); // 0x4B4260 (x64 0x4EBD90)
    app->SceneModified() = 1;                       // x64 0xA1B31 dirty byte
    PostViewRefresh(app);                           // 0x40D130 (x64 sub_7FF7CB440DD0)
}

// ===========================================================================
// 0x0043E680 - case-252 "frame control" apply (x64 sub_7FF7CB4BD120)
// ===========================================================================
// Reads the (scale, add) pair from edits 686/687 and, when it is not the
// identity (1.0 / 0.0), scales+shifts every allocated morph key of the
// current model (morphKeys table, 20000 20-byte records, value +0x0C,
// allocated byte +0x10).  Tail: PanelPaint, curve-panel repaint
// (x64 sub_7FF7CB482BB0), model frame seek SeekModelFrame(model, currentFrame,
// playbackPhysicsMode) (x64 sub_7FF7CB4EBD90), facial/IK panel refresh
// (x64 sub_7FF7CB4ED750), dirty 0xA0B0D = 1.
// =========================================================================//
void ApplyMorphScaleAdd(MMDApp* app, HWND hDlg) { // VA 0x0043E680
    mdl::ModelRecord* model = app->ModelSlot(app->state.slotIdx);
    if (model == nullptr)
        return;

    char buf[20];
    GetWindowTextA(GetDlgItem(hDlg, panel::kMorphMulScaleEdit), buf, 20);
    const float scale = static_cast<float>(atof(buf));
    GetWindowTextA(GetDlgItem(hDlg, panel::kMorphMulOffsetEdit), buf, 20);
    const float add = static_cast<float>(atof(buf));

    if (scale != 1.0f || add != 0.0f) {
        mdl::MorphKey* keys = model->morphKeys;
        for (std::size_t i = 0; i < mdl::kMorphKeyCapacity; ++i) {
            if (keys[i].allocated != 0)
                keys[i].value = static_cast<float>(scale * keys[i].value) + add;
        }
    }
    PanelPaint(app);        // 0x414610 (x64 sub_7FF7CB480EA0)
    SelectionReeval(app);
    SeekModelFrame(*model, app->state.currentFrame,
                   app->state.playbackPhysicsMode); // 0x4B4260 (x64 0x4EBD90)
    SyncModelEditControls(model);                   // x64 sub_7FF7CB4ED750
    app->SceneModified() = 1;
}

// 0x00412330 ApplyGravityTrack (gravity-track apply + physics dialog refresh) is
// ported in src/model/track_apply.cpp.

void ApplyPhysicsOnOff(int on) {
    auto* app = g_Block;
    auto* model = app ? app->SelectedModel() : nullptr;
    if (!model || !model->boneTable || !model->boneKeys)
        return;

    // Preserve bone order and the order of keys within each track.
    mdl::KeySlots marked;
    for (std::uint32_t bone = 0; bone < model->boneCount; ++bone) {
        if (!model->boneTable[bone].hasRigidBody)
            continue;
        auto slot = bone;
        do {
            const auto& key = model->boneKeys[slot];
            if (key.allocated)
                marked.push_back(slot);
            slot = key.next;
        } while (slot);
    }
    if (marked.empty())
        return;

    SnapshotBoneKeys(*model, app->CurrentFrame(), marked, app->state.hwnd);
    for (const auto slot : marked)
        model->boneKeys[slot].physicsDisabled = on != 0;
    PanelPaint(app);
    SeekModelFrame(*model, app->CurrentFrame(), app->PlaybackPhysicsMode());
}

} // namespace mikudancestudio
