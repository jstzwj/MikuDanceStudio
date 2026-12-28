#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/d3d_wrapper.hpp"
#include "mikudancestudio/global_key_layout.hpp"
#include "mikudancestudio/menu_commands.h"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "../src/app/pump_input.hpp"
#include "../src/window/outside_parent.hpp"
#include "d3d9_device_fixture.hpp"

#include <commctrl.h>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#if defined(_M_IX86)
#include <float.h>
#endif
#include <memory>
#include <vector>

namespace mds = mikudancestudio;
namespace mdl = mikudancestudio::mdl;
namespace {
HWND cursorWindow;
POINT requestedCursor;
int failures, paints;
int aviRefreshes, pictureRefreshes;
void Check(bool ok, const char* message) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        ++failures;
    }
}
HWND Child(HWND parent, int id, const char* cls = "EDIT", DWORD style = 0) {
    HWND window = CreateWindowExA(0, cls, "", WS_CHILD | style, 0, 0, 1, 1, parent,
                                  reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                  GetModuleHandleA(nullptr), nullptr);
    if (!window)
        std::abort();
    return window;
}
void Add(HWND combo, const char* text) {
    SendMessageA(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text));
}
void Pick(HWND parent, int id, int index) {
    SendDlgItemMessageA(parent, id, CB_SETCURSEL, index, 0);
}
bool TextIs(HWND parent, int id, const char* expected) {
    char text[100]{};
    GetDlgItemTextA(parent, id, text, sizeof text);
    const bool equal = std::strcmp(text, expected) == 0;
    if (!equal)
        std::fprintf(stderr, "control %d: expected %s, got %s\n", id, expected, text);
    return equal;
}
bool NumberNear(HWND parent, int id, float expected) {
    char text[100]{};
    GetDlgItemTextA(parent, id, text, sizeof text);
    return std::fabs(std::atof(text) - expected) < 0.00002;
}
bool PositionNear(const float* actual, float x, float y, float z) {
    return std::fabs(actual[0] - x) < 0.00002f && std::fabs(actual[1] - y) < 0.00002f &&
           std::fabs(actual[2] - z) < 0.00002f;
}
struct Fixture {
    std::unique_ptr<mds::MMDApp> app = std::make_unique<mds::MMDApp>();
    std::unique_ptr<mds::D3DRenderer> renderer = std::make_unique<mds::D3DRenderer>();
    std::unique_ptr<mdl::ModelRecord> model = std::make_unique<mdl::ModelRecord>();
    std::array<mdl::BoneRecord, 3> bones{};
    std::array<unsigned char, 3> selected{}, edited{};
    std::array<std::int32_t, 3> heads{0, 1, 2};
    std::vector<mdl::BoneKey> keys{mdl::kBoneKeyCapacity};
    std::vector<mdl::MorphKey> morphKeys{mdl::kMorphKeyCapacity};
    std::vector<mdl::DisplayKey> displayKeys{mdl::kDisplayKeyCapacity};
    std::array<mdl::MorphRecord, 5> morphs{};
    std::array<std::int32_t, 5> morphRows{};
    std::array<mdl::FrameGroup, 4> faces{};
    HWND window = CreateWindowExA(0, "STATIC", "", WS_POPUP, 0, 0, 900, 900, nullptr, nullptr,
                                  GetModuleHandleA(nullptr), nullptr);
    HBITMAP bitmap = CreateBitmap(128, 128, 1, 32, nullptr);
    HBITMAP spare = CreateBitmap(128, 128, 1, 32, nullptr);
    HDC dc = CreateCompatibleDC(nullptr);
    HGDIOBJ previous;
    Fixture() {
        if (!window || !bitmap || !spare || !dc)
            std::abort();
        std::memset(&app->state, 0, sizeof app->state);
        previous = SelectObject(dc, bitmap);
        app->CurveDC() = dc;
        app->PanelDC() = dc;
        app->state.bmpPanelSpare = spare;
        app->Renderer() = renderer.get();
        renderer->screenHeight = 900;
        app->MainWindow() = window;
        app->SidebarWidth() = 300;
        app->state.slotIdx = 7;
        app->ModelSlot(7) = model.get();
        app->CameraParentModel() = -1;
        mds::g_Block = app.get();
        model->hwnd = window;
        model->boneCount = 3;
        model->boneTable = bones.data();
        model->boneSelection = selected.data();
        model->bonePhysicsState = edited.data();
        model->boneTimelineRows = heads.data();
        model->boneKeys = keys.data();
        model->morphKeys = morphKeys.data();
        model->displayKeys = displayKeys.data();
        model->morphs = morphs.data();
        model->morphTimelineRows = morphRows.data();
        model->displayFrames = faces.data();
        model->selectedBone = 2;
        model->UndoCursor() = model->LatestUndoCursor() = mdl::kUndoHistoryDepth - 1;
        for (int i = 0; i < 3; ++i) {
            bones[i].parent = -1;
            bones[i].rotQuat[3] = bones[i].ikBackup[6] = keys[i].rotation[3] = 1;
            bones[i].trans[0] = 10.0f + i;
            edited[i] = static_cast<unsigned char>(i + 2);
            bones[i].matInit[0] = bones[i].matInit[5] = bones[i].matInit[10] =
                bones[i].matInit[15] = 1;
        }
        for (int id = mds::panel::kReadoutPosXEdit; id <= mds::panel::kReadoutDistEdit; ++id)
            Child(window, id);
        for (int id :
             {mds::panel::kCurveCopyButton, mds::panel::kCurvePasteButton,
              mds::panel::kCurveLinearButton, mds::panel::kUndoButton, mds::panel::kRedoButton})
            Child(window, id, "BUTTON");
        HWND combo = Child(window, mds::panel::kInterpCurveCombo, "COMBOBOX", CBS_DROPDOWNLIST);
        for (int i = 0; i < 7; ++i)
            Add(combo, "channel");
        Pick(window, mds::panel::kInterpCurveCombo, 0);
        paints = 0;
    }
    ~Fixture() {
        app->ReleaseTimelineSelectionRecords();
        for (auto& ring : model->undoRings)
            for (auto& slot : ring.slots) {
                ::operator delete(slot.bonePose);
                ::operator delete(slot.keySnapshots);
            }
        SelectObject(dc, previous);
        DeleteObject(bitmap);
        DeleteObject(spare);
        DeleteDC(dc);
        DestroyWindow(window);
        mds::g_Block = nullptr;
    }
    mdl::UndoRecord& Undo() { return model->undoRings[0].slots[model->UndoCursor()]; }
    void Click(int x, int y) {
        app->MouseX() = x;
        app->MouseY() = y;
        mds::HandleLButtonDown(app.get());
    }
};
}

namespace mikudancestudio {
INT_PTR CALLBACK PhysicsModelDlgProc(HWND, UINT, WPARAM, LPARAM);
LRESULT CALLBACK PhysicsEditSubclassProc(HWND, UINT, WPARAM, LPARAM);
LRESULT CALLBACK EditSubclassProc(HWND, UINT, WPARAM, LPARAM);

// Exercise the real edit/selection/undo code without requiring a D3D device.
void PanelPaint(MMDApp*) {
    ++paints;
}

void SetClientCursorPosition(HWND window, POINT point) {
    cursorWindow = window;
    requestedCursor = point;
}
void AviBgOverlayRefresh(MMDApp*) { ++aviRefreshes; }
void PicBgOverlayRefresh(MMDApp*) { ++pictureRefreshes; }
}

namespace {
void TestModelDialogActivity() {
    Fixture f;
    auto& app = *f.app;
    constexpr std::uint32_t tickLow = 8, tickHigh = 2;
    const auto resetState = [&] {
        app.MessageSeen() = 3;
        app.TimeNowLow() = tickLow;
        app.TimeNowHigh() = tickHigh;
    };
    const auto checkState = [&](std::uint32_t expected, const char* message) {
        Check(app.MessageSeen() == expected && app.TimeNowLow() == tickLow &&
                  app.TimeNowHigh() == tickHigh, message);
    };

    const auto checkCommand = [&](DLGPROC proc, HWND edit, const char* message) {
        resetState();
        proc(f.window, WM_NULL, 0, 0);
        checkState(3, "Unrelated dialog messages preserve activity and frame time");
        proc(f.window, WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(edit), EN_CHANGE),
             reinterpret_cast<LPARAM>(edit));
        checkState(1, message);
    };
    checkCommand(mds::EnglishNameDlgProc, Child(f.window, mds::panel::kModelNameEnEdit),
                 "English name commands restart rendering and preserve frame time");
    constexpr int bodyPositionX = 712;
    HWND edit = Child(f.window, bodyPositionX);
    checkCommand(mds::PhysicsModelDlgProc, edit,
                 "Physics model commands restart rendering and preserve frame time");

    auto& body = app.PhysicsEditor().bodies.emplace_back();
    app.FrameCopyOrPhysicsDialog() = f.window;
    SetWindowTextA(edit, "2.5");
    app.FrameCopyEditProc() = reinterpret_cast<WNDPROC>(GetWindowLongPtrA(edit, GWLP_WNDPROC));
    resetState();
    mds::PhysicsEditSubclassProc(edit, WM_KEYUP, VK_RETURN, 0);
    mds::PhysicsEditSubclassProc(edit, WM_KEYDOWN, VK_SHIFT, 0);
    checkState(3, "Only an Enter keydown marks the physics edit active");
    mds::PhysicsEditSubclassProc(edit, WM_KEYDOWN, VK_RETURN, 0);
    checkState(1, "Confirming a physics edit restarts rendering and preserves frame time");
    Check(body.position[0] == 2.5f, "Enter commits the edited rigid body position");
}

void TestCurves() {
    Fixture f;
    std::vector<mdl::CameraKey> camera{mdl::kTimelineKeyCapacity};
    f.app->CameraKeys() = camera.data();
    for (bool cameraMode : {true, false}) {
        f.app->CameraMode() = cameraMode;
        const int channels = cameraMode ? 6 : 4;
        for (auto point :
             {mds::InterpolationControlPoint::First, mds::InterpolationControlPoint::Second}) {
            for (int channel : {2, channels}) {
                camera.assign(camera.size(), {});
                std::fill(f.keys.begin(), f.keys.end(), mdl::BoneKey{});
                camera.front().selected = camera.back().selected = 1;
                f.keys.front().allocated = f.keys.back().allocated = 1;
                f.app->DraggedInterpolationPoint() = point;
                Pick(f.window, mds::panel::kInterpCurveCombo, channel);
                f.app->MouseX() = 48;
                f.app->MouseY() = 822; // y = 900 - 822 - 8 = 70
                mds::DragInterpolationControlPoint(f.app.get());
                for (int c = 0; c < channels; ++c) {
                    const int group = point == mds::InterpolationControlPoint::First ? 0 : 2;
                    const bool changed = channel == channels || channel == c;
                    for (int g = 0; g < 4; ++g) {
                        const int expected = changed && g == group       ? 40
                                             : changed && g == group + 1 ? 70
                                                                         : 0;
                        if (cameraMode) {
                            Check(
                                camera.front().interpolation[g][c] == expected &&
                                    camera.back().interpolation[g][c] == expected &&
                                    camera[1].interpolation[g][c] == 0,
                                "camera drag respects group, channel, selection and final pool slot");
                        } else {
                            Check(
                                f.keys.front().interpolation[g * 4 + c] == expected &&
                                    f.keys.back().interpolation[g * 4 + c] == expected &&
                                    f.keys[1].interpolation[g * 4 + c] == 0,
                                "bone drag respects group, channel, selection and final pool slot");
                        }
                    }
                }
                mds::SelectionReeval(f.app.get());
                Check(IsWindowEnabled(GetDlgItem(f.window, mds::panel::kCurveCopyButton)),
                      "matching selected curves enable copying after repaint");
                if (cameraMode)
                    camera.back().interpolation[0][2] = 17;
                else
                    f.keys.back().interpolation[2] = 17;
                mds::SelectionReeval(f.app.get());
                Check(!IsWindowEnabled(GetDlgItem(f.window, mds::panel::kCurveCopyButton)),
                      "different curves in final pool slot disable copying");
            }
        }
    }
    f.app->CameraMode() = 1;
    camera.assign(camera.size(), {});
    auto& last = camera.back();
    last.frame = 123;
    last.fov = 38;
    last.parentModel = 7;
    last.selected = 1;
    last.interpolation[2][2] = 200;
    last.interpolation[3][2] = 240;
    const auto before = last;
    Pick(f.window, mds::panel::kInterpCurveCombo, 2);
    f.app->DraggedInterpolationPoint() = mds::InterpolationControlPoint::First;
    f.app->MouseX() = -50;
    f.app->MouseY() = 999;
    const auto pen = GetCurrentObject(f.dc, OBJ_PEN);
    const auto brush = GetCurrentObject(f.dc, OBJ_BRUSH);
    mds::DragInterpolationControlPoint(f.app.get());
    Check(GetCurrentObject(f.dc, OBJ_PEN) == pen && GetCurrentObject(f.dc, OBJ_BRUSH) == brush,
          "curve preview restores the drawing objects");
    Check(last.interpolation[0][2] == 0 && last.interpolation[1][2] == 0 &&
              f.app->state.curveHandles[1].x == 200 &&
              f.app->state.curveHandles[1].y == 143,
          "curve drag clamps at zero and reads the opposite point as signed bytes");
    f.app->DraggedInterpolationPoint() = mds::InterpolationControlPoint::Second;
    f.app->MouseX() = 999;
    f.app->MouseY() = -50;
    mds::DragInterpolationControlPoint(f.app.get());
    Check(last.interpolation[2][2] == 127 && last.interpolation[3][2] == 127,
          "curve drag clamps both coordinates at 127");
    auto actual = last;
    std::memcpy(actual.interpolation, before.interpolation, sizeof actual.interpolation);
    Check(std::memcmp(&actual, &before, sizeof before) == 0,
          "camera curve drag preserves every non-interpolation field");
    last.selected = 0;
    mds::SelectionReeval(f.app.get());
    Check(!IsWindowEnabled(GetDlgItem(f.window, mds::panel::kCurveLinearButton)) &&
              !IsWindowEnabled(GetDlgItem(f.window, mds::panel::kCurvePasteButton)),
          "empty curve selection disables linear and preset application");

    last.selected = 1;
    const auto unchanged = last;
    const auto clipboard = f.app->state.curveClipboard;
    f.app->SceneModified() = 0;
    HWND combo = GetDlgItem(f.window, mds::panel::kInterpCurveCombo);
    SendMessageA(combo, CB_SETCURSEL, static_cast<WPARAM>(-1), 0);
    mds::CommandDispatch(combo, MAKEWPARAM(mds::panel::kInterpCurveCombo, CBN_SELCHANGE));
    f.app->MouseX() = f.app->MouseY() = 45;
    mds::DragInterpolationControlPoint(f.app.get());
    for (int id : {mds::panel::kCurveCopyButton, mds::panel::kCurvePasteButton,
                   mds::panel::kCurveLinearButton}) {
        const bool enabled = id != mds::panel::kCurvePasteButton || clipboard.HasCurve();
        Check((IsWindowEnabled(GetDlgItem(f.window, id)) != FALSE) == enabled,
              "preview command availability without a channel");
        mds::CommandDispatch(nullptr, MAKEWPARAM(id, BN_CLICKED));
    }
    Check(!std::memcmp(&last, &unchanged, sizeof last) &&
              !std::memcmp(&clipboard, &f.app->state.curveClipboard, sizeof clipboard) &&
              !f.app->SceneModified(),
          "a missing channel leaves the selected key and clipboard intact");
    const auto& handles = f.app->state.curveHandles;
    Check(f.app->state.curveHandlesVisible && handles[0].x == 0 && handles[0].y == 127 &&
              handles[1].x == 0 && handles[1].y == 127,
          "a missing channel preserves the last camera slot preview");
    f.app->CameraKeys() = nullptr;
}

void TestCommandModelBoundary() {
    Fixture f;
    f.app->ModelSlot(7) = nullptr;
    f.app->SetSelectedModelSlot(mds::kModelSlotCount - 1);
    f.app->SelectedModel() = f.model.get();
    f.model->physicsMode = 2;
    f.model->morphCount = 5;
    f.model->selectedMorphs[0] = 1;
    f.morphs[1].value = .625f;
    f.app->CurrentFrame() = 37;
    f.keys.front().allocated = f.keys.back().allocated = 2;
    f.morphKeys.front().allocated = f.morphKeys.back().allocated = 2;
    f.displayKeys.front().allocated = f.displayKeys.back().allocated = 2;
    mds::CommandDispatch(nullptr, MAKEWPARAM(mds::panel::kRegisterMorphButton0, BN_CLICKED));
    const unsigned key = f.morphKeys[1].next;
    Check(
        key == 5 && f.morphKeys[key].frame == 37 && f.morphKeys[key].value == .625f &&
            f.morphKeys[key].allocated == 1 && f.keys.front().allocated == 0 &&
            f.keys.back().allocated == 0 && f.morphKeys.front().allocated == 0 &&
            f.morphKeys.back().allocated == 0 && f.displayKeys.front().allocated == 0 &&
            f.displayKeys.back().allocated == 0 && f.app->SceneModified() == 1 &&
            f.app->LastRegisteredFrame() == 37 && paints == 1,
        "morph command clears all three full pools, registers the sparse selected model, then paints");

    const int registerButtons[] = {
        mds::panel::kRegisterMorphButton0, mds::panel::kRegisterMorphButton1,
        mds::panel::kRegisterMorphButton2, mds::panel::kRegisterMorphButton3};
    for (int lane = 0; lane < 4; ++lane)
        f.model->selectedMorphs[lane] = lane + 1;
    for (int lane = 1; lane < 4; ++lane) {
        f.app->CurrentFrame() = 37 + lane;
        mds::CommandDispatch(nullptr, registerButtons[lane]);
        const auto index = f.morphKeys[lane + 1].next;
        Check(index != 0 && f.morphKeys[index].frame == 37 + lane,
              "each register button targets its own morph row");
    }

    HWND scope = Child(f.window, mds::panel::kRegisterScopeCombo, "COMBOBOX", CBS_DROPDOWNLIST);
    for (int i = 0; i < 4; ++i)
        Add(scope, "scope");
    Pick(f.window, mds::panel::kRegisterScopeCombo, 3);
    mds::CommandDispatch(scope, MAKEWPARAM(mds::panel::kRegisterScopeCombo, CBN_SELCHANGE));
    Check(f.model->frameRegistrationSelection == 3,
          "scope notification updates the model selected by slot rather than combo ordinal");

    f.bones[2].trans[0] = 14;
    f.edited[2] = 7;
    f.selected[2] = 3;
    mds::CommandDispatch(nullptr, MAKEWPARAM(mds::panel::kResetPositionXButton, BN_CLICKED));
    const auto& undo = f.Undo();
    Check(f.bones[2].trans[0] == 0 && f.edited[2] == 1 && f.selected[2] == 3 &&
              undo.operation == mdl::UndoOperation::BonePose && undo.bonePose[0].boneIndex == 2 &&
              undo.bonePose[0].position[0] == 14 && undo.bonePose[0].poseEdited == 7,
          "position reset snapshots the pre-edit pose flag before zeroing and marking the bone");
}

void TestModeButtonLanguage() {
    Fixture f;
    const auto id = static_cast<INT_PTR>(mds::panel::kModelEditToggle);
    HWND button = CreateWindowW(L"BUTTON", L"", WS_CHILD, 0, 0, 60, 18, f.window,
                                reinterpret_cast<HMENU>(id), GetModuleHandleW(nullptr), nullptr);
    Check(button != nullptr, "create Unicode mode button");
    const auto toggleLanguage = [&](const wchar_t* expected) {
        mds::CommandDispatch(nullptr, MDS_CMD_TOGGLE_UI_LANGUAGE);
        wchar_t caption[32]{};
        GetWindowTextW(button, caption, static_cast<int>(std::size(caption)));
        Check(std::wcscmp(caption, expected) == 0, "language menu shows the target editing mode");
    };
    f.app->EnglishUI() = 0;
    f.app->CameraMode() = 1;
    toggleLanguage(L"To model");
    toggleLanguage(L"モデル編");
    f.app->CameraMode() = 0;
    toggleLanguage(L"camera");
    toggleLanguage(L"カメラ編");
}

void TestModelSwitchBoundary() {
    Fixture f;
    auto oldModel = std::make_unique<mdl::ModelRecord>();
    auto renderer = std::make_unique<mds::D3DRenderer>();
    std::array<std::int32_t, 5> morphRows{};
    renderer->screenHeight = 900;
    f.app->Renderer() = renderer.get();
    f.app->ModelSlot(7) = nullptr;
    f.app->ModelSlot(mds::kModelSlotCount - 1) = f.model.get();
    f.app->ModelSlot(0) = oldModel.get();
    f.app->SetSelectedModelSlot(0);
    f.model->comboSelIndex = 1;
    f.model->morphTimelineRows = morphRows.data();
    std::fill(std::begin(f.model->selectedMorphs), std::end(f.model->selectedMorphs), -1);
    f.model->skeletonCalibration = {7, 8, 9, 10};
    f.model->edgeScale = 1.25f;
    f.model->undoDirty = 1;
    oldModel->skeletonCalibration = {3, 4, 5, 6};
    f.app->state.coordinateSystem = mds::ViewportCoordinates::Accessory;
    HWND combo = Child(f.window, mds::panel::kMainComboModel, "COMBOBOX", CBS_DROPDOWNLIST);
    Add(combo, "camera/light/accessory");
    Add(combo, "model in last slot");
    Pick(f.window, mds::panel::kMainComboModel, 1);
    HWND option = CreateWindowExA(0, "STATIC", "", WS_POPUP, 0, 0, 1, 1, f.window, nullptr,
                                  GetModuleHandleA(nullptr), nullptr);
    if (!option)
        std::abort();
    f.app->EdgeThicknessDialog() = option;
    Child(option, mds::panel::kEdgeThicknessEdit, "EDIT", ES_AUTOHSCROLL);
    HWND slider = Child(option, mds::panel::kEdgeThicknessSlider, TRACKBAR_CLASSA);
    SendMessageA(slider, TBM_SETRANGEMAX, FALSE, 200);
    mds::ApplyModelComboSelection(f.app.get());
    Check(f.app->SelectedModel() == f.model.get() &&
              f.app->SelectedModelSlot() == mds::kModelSlotCount - 1 &&
              f.model->skeletonCalibration.legLength == -1 &&
              f.model->skeletonCalibration.heightScale == 90 &&
              f.model->skeletonCalibration.heightOffset == 11.5f &&
              f.model->skeletonCalibration.legIkXOffset == 1 &&
              oldModel->skeletonCalibration.heightOffset == 5 &&
              f.app->state.coordinateSystem == mds::ViewportCoordinates::Local &&
              f.app->EditMode() == mds::ViewportEditMode::Bone,
          "model switch maps combo order to sparse slot and resets only the selected calibration");
    Check(TextIs(option, mds::panel::kEdgeThicknessEdit, "1.25") &&
              SendMessageA(slider, TBM_GETPOS, 0, 0) == 125 &&
              IsWindowEnabled(GetDlgItem(f.window, mds::panel::kUndoButton)) &&
              !IsWindowEnabled(GetDlgItem(f.window, mds::panel::kRedoButton)),
          "model switch refreshes the open edge dialog and undo buttons from the new model");
    DestroyWindow(option);
    f.app->EdgeThicknessDialog() = nullptr;
    f.app->Renderer() = nullptr;
}

void TestTimelineUndo() {
    Fixture f;
    f.keys[1].next = 4;
    f.keys[4].previous = 1;
    f.keys[2].next = 6;
    f.keys[6].previous = 2;
    f.keys[4].frame = 20;
    f.keys[6].frame = 50;
    f.keys[4].rotation[3] = f.keys[6].rotation[3] = 1;
    f.keys[4].allocated = f.keys[6].allocated = 1;
    f.displayKeys[0].visible = 1;
    f.displayKeys[0].next = 1;
    f.displayKeys[1].frame = 30;
    f.displayKeys[1].allocated = 1;
    f.morphKeys.back().frame = 80;
    f.morphKeys.back().allocated = 1;
    f.app->state.rowHitBone[200] = 4;
    f.Click(120, 170);
    Check(f.app->TimelineSelectionRecords(mds::TimelineSelectionBand::ModelBone).size() == 2 &&
              f.app->TimelineSelectionRecords(mds::TimelineSelectionBand::ModelDisplay).size() == 1 &&
              f.app->TimelineSelectionRecords(mds::TimelineSelectionBand::ModelMorph).size() == 1 &&
              f.app->DraggingTimelineKeys() == 1 && paints == 1,
          "clicking an already selected bone key captures the bone drag band");
    Check(f.Undo().operation == mdl::UndoOperation::BoneKeys && f.Undo().recordCount == 2,
          "drag snapshots selected key slots once before changing frames");
    for (int i = 0; i < 3; ++i)
        Check(f.Undo().bonePose[i].boneIndex == i &&
                  f.Undo().bonePose[i].position[0] == 10.0f + i &&
                  f.Undo().bonePose[i].poseEdited == i + 2,
              "drag undo retains each bone index, pose and independent edit marker");
    mds::HandleMouseMove(133, 170);
    Check(f.keys[4].frame == 21 && f.keys[6].frame == 51 && f.displayKeys[1].frame == 31 &&
              f.morphKeys.back().frame == 81 && f.model->maxFrame == 81 &&
              f.app->LastRegisteredFrame() == 81 && paints == 2 && f.model->UndoCursor() == 0,
          "mouse drag remaps selected keys and maxima without creating a second undo record");
    mds::HandleLButtonUp(f.app.get());
    Check(!f.app->TimelineDragActive() && !f.app->DraggingTimelineKeys() &&
              f.app->TimelineSelectionRecords(mds::TimelineSelectionBand::ModelBone).empty() &&
              f.app->TimelineSelectionRecords(mds::TimelineSelectionBand::ModelMorph).empty() &&
              f.app->TimelineSelectionRecords(mds::TimelineSelectionBand::ModelDisplay).empty(),
          "mouse release frees the drag records and ends the gesture");
    mds::HandleMouseMove(146, 170);
    Check(f.keys[4].frame == 21 && f.model->UndoCursor() == 0,
          "moving after release leaves the drag and history unchanged");
    for (int i = 0; i < 3; ++i) {
        f.bones[i].trans[0] = 900;
        f.edited[i] = 9;
    }
    std::int32_t frame = 99;
    mds::UndoModelEdit(f.model.get(), frame);
    for (int i = 0; i < 3; ++i)
        Check(
            f.bones[i].trans[0] == 10.0f + i && f.edited[i] == i + 2,
            "undoing timeline drag restores all distinct bones rather than overwriting bone zero");
    Check(f.keys[4].frame == 20 && f.keys[6].frame == 50,
          "timeline drag undo restores both key frames");
}

void TestTimelineCollision() {
    Fixture f;
    // Key indices run against frame order, with an unselected key at frame 8.
    f.keys[1].next = 6;
    f.keys[6].previous = 1;
    f.keys[6].frame = 2;
    f.keys[6].next = 4;
    f.keys[4].previous = 6;
    f.keys[4].frame = 4;
    f.keys[4].next = 5;
    f.keys[5].previous = 4;
    f.keys[5].frame = 8;
    f.keys[1].allocated = f.keys[6].allocated = f.keys[4].allocated = 1;
    f.keys[6].rotation[3] = f.keys[4].rotation[3] = f.keys[5].rotation[3] = 1;
    f.app->state.rowHitBone[4 * 200 + 1] = 4;
    f.Click(152, 180);
    mds::HandleMouseMove(164, 180);
    Check(f.keys[6].frame == 2 && f.keys[4].frame == 4, "partial frame motion truncates");
    mds::HandleMouseMove(230, 180);
    Check(f.keys[6].frame == 6 && f.keys[4].frame == 7 && f.keys[5].frame == 8,
          "rightwards drag moves the later key first");
    mds::HandleMouseMove(74, 180);
    Check(f.keys[1].frame == 0 && f.keys[6].frame == 1 && f.keys[4].frame == 2,
          "leftwards drag moves the earlier key first and keeps the root fixed");
    mds::HandleMouseMove(152, 180);
    Check(f.keys[6].frame == 2 && f.keys[4].frame == 4 && f.model->UndoCursor() == 0,
          "return to anchor restores the initial spacing without another undo");
    mds::HandleLButtonUp(f.app.get());
}

void TestMorphRows() {
    Fixture f;
    f.model->physicsMode = 2;
    f.model->morphCount = static_cast<std::uint32_t>(f.morphs.size());
    f.model->facialFrameCount = 4;
    strcpy_s(f.morphs[0].name, "other");
    const int combos[] = {mds::panel::kMorphCombo0, mds::panel::kMorphCombo1,
                          mds::panel::kMorphCombo2, mds::panel::kMorphCombo3};
    const int sliders[] = {mds::panel::kMorphSlider0, mds::panel::kMorphSlider1,
                           mds::panel::kMorphSlider2, mds::panel::kMorphSlider3};
    const int edits[] = {mds::panel::kMorphEdit0, mds::panel::kMorphEdit1, mds::panel::kMorphEdit2,
                         mds::panel::kMorphEdit3};
    const int next[] = {mds::panel::kMorphNextButton0, mds::panel::kMorphNextButton1,
                        mds::panel::kMorphNextButton2, mds::panel::kMorphNextButton3};
    for (int lane = 0; lane < 4; ++lane) {
        auto& morph = f.morphs[lane + 1];
        morph.panel = static_cast<mdl::MorphPanel>(lane + 1);
        f.morphs[0].panel = morph.panel;
        sprintf_s(morph.name, "jp%d", lane);
        sprintf_s(morph.nameEn, "english%d", lane);
        morph.value = 0.29f;
        f.faces[lane].targetIndex = lane + 1;
        HWND combo = Child(f.window, combos[lane], "COMBOBOX", CBS_DROPDOWNLIST);
        Add(combo, "other");
        Add(combo, lane % 2 == 0 ? morph.name : morph.nameEn);
        Child(f.window, sliders[lane], TRACKBAR_CLASSA);
        HWND edit = Child(f.window, edits[lane]);
        constexpr int positionAt029 = sizeof(void*) == 8 ? 29 : 28;
        const auto selectFromCombo = [&](int item) {
            Pick(f.window, combos[lane], item);
            mds::CommandDispatch(combo, MAKEWPARAM(combos[lane], CBN_SELCHANGE));
        };
        const auto weightShown = [&] {
            return SendDlgItemMessageA(f.window, sliders[lane], TBM_GETPOS, 0, 0) == positionAt029 &&
                   TextIs(f.window, edits[lane], "0.2900");
        };
        selectFromCombo(0);
        mds::CommandDispatch(nullptr, MAKEWPARAM(next[lane], BN_CLICKED));
        Check(weightShown(), "the category arrow shows the selected weight");
        selectFromCombo(0);
        selectFromCombo(1);
        Check(f.model->selectedMorphs[lane] == lane + 1 && f.faces[lane].selected && weightShown(),
              "selecting the same morph by name shows the same weight and selects its timeline row");
        selectFromCombo(0);
        f.selected[0] = 1;
        f.model->boneListRowRecord[0] = -2 - lane;
        f.Click(30, 170);
        Check(f.faces[lane].selected == 1 && f.model->selectedMorphs[lane] == lane + 1 &&
                  f.selected[0] == 0 && f.edited[0] == 2 && f.model->UndoCursor() == 29 &&
                  SendDlgItemMessageA(f.window, combos[lane], CB_GETCURSEL, 0, 0) == 1 &&
                  weightShown(),
              "ordinary morph row selects its panel and synchronizes JP/EN combo, slider and edit");

        const auto enterWeight = [&](const char* text, float weight, int position) {
            SetWindowTextA(edit, text);
            mds::EditSubclassProc(edit, WM_KEYDOWN, VK_RETURN, 0);
            Check(morph.value == weight &&
                      SendDlgItemMessageA(f.window, sliders[lane], TBM_GETPOS, 0, 0) == position,
                  "pressing Enter stores the typed morph weight and updates its slider");
        };
        enterWeight("0.01", 0.01f, sizeof(void*) == 8 ? 1 : 0);
        enterWeight("0.29", 0.29f, positionAt029);
    }
    f.model->boneListRowRecord[0] = -999;
    const int beforeEmptyRow = paints;
    f.Click(30, 170);
    Check(paints == beforeEmptyRow, "empty name row skips the track panel rebuild");
    Check(f.faces[3].selected == 0 && f.model->selectedMorphs[3] == 4,
          "empty row sentinel clears selection without selecting morph 998");
}

void TestArrowRepeat() {
    Fixture f;
    f.model->boneCount = 0;
    auto& app = *f.app;
    const mds::KeyboardInputContext input{f.window, true};
    auto& state = app.state;
    const auto tick = [&] { mds::ConsumeArrowKeyNavigation(&app, input); };
    app.WindowLayoutReady() = 1;
    state.rightKeyState = mds::key::Pressed;
    tick();
    Check(app.CurrentFrame() == 1 && state.keyRepeatTimer == 0, "right steps immediately");
    state.rightKeyState = mds::key::Held;
    state.deltaTime = 0.4f;
    tick();
    Check(app.CurrentFrame() == 1 && state.keyRepeatTimer == 0.4f, "repeat waits past 0.4s");
    state.deltaTime = 0.01f;
    tick();
    tick();
    Check(app.CurrentFrame() == 3 && !app.WindowLayoutReady(), "right repeats every tick");
    state.rightKeyState = mds::key::Released;
    tick();
    Check(app.WindowLayoutReady(), "right release restores layout");
    state.rightKeyState = mds::key::Up;
    state.leftKeyState = mds::key::Pressed;
    tick();
    Check(app.CurrentFrame() == 2 && state.keyRepeatTimer == 0, "left restarts the shared timer");
    state.leftKeyState = mds::key::Held;
    state.deltaTime = 0.5f;
    state.ctrlModifierState = mds::key::Held;
    tick();
    state.ctrlModifierState = mds::key::Released;
    mds::ConsumeArrowKeyNavigation(&app, {f.window, false});
    app.PlaybackActive() = 1;
    tick();
    Check(app.CurrentFrame() == 2 && state.keyRepeatTimer == 0,
          "Ctrl, edit focus and playback suspend arrow repeat");
    app.PlaybackActive() = 0;
    tick();
    Check(app.CurrentFrame() == 1 && app.WindowLayoutReady(), "left repeat keeps layout enabled");
}

void TestMorphSlidersOnFrameStep() {
    Fixture f;
    const int sliders[] = {mds::panel::kMorphSlider0, mds::panel::kMorphSlider1,
                           mds::panel::kMorphSlider2, mds::panel::kMorphSlider3};
    const int edits[] = {mds::panel::kMorphEdit0, mds::panel::kMorphEdit1,
                         mds::panel::kMorphEdit2, mds::panel::kMorphEdit3};
    f.model->boneCount = 0;
    f.model->morphCount = static_cast<std::uint32_t>(f.morphs.size());
    for (int lane = 0; lane < 4; ++lane) {
        Child(f.window, sliders[lane], TRACKBAR_CLASSA);
        Child(f.window, edits[lane]);
        const int index = lane + 1;
        f.model->selectedMorphs[lane] = index;
        auto& first = f.morphKeys[index];
        first.next = f.model->morphCount + lane;
        first.value = 0.29f;
        auto& second = f.morphKeys[first.next];
        second.frame = 1;
        second.previous = index;
        second.value = first.value;
    }

    constexpr int position = sizeof(void*) == 8 ? 29 : 28;
    for (bool forward : {true, false}) {
        mds::StepFrame(f.app.get(), forward);
        Check(f.app->CurrentFrame() == (forward ? 1 : 0), "step between adjacent morph keys");
        for (int lane = 0; lane < 4; ++lane) {
            Check(SendDlgItemMessageA(f.window, sliders[lane], TBM_GETPOS, 0, 0) == position &&
                      TextIs(f.window, edits[lane], "0.2900"),
                  "frame stepping displays the native slider position for the keyed morph weight");
        }
    }
}

void TestMorphCategoryArrows() {
    Fixture f;
    // Interleave categories so combo order differs from the model's morph index.
    // The final eye entry also exercises wrapping across the end of the array.
    std::array<mdl::MorphRecord, 10> morphs{};
    const int categories[] = {0, 2, 1, 4, 3, 1, 3, 4, 0, 2};
    const int first[] = {2, 1, 4, 3}, last[] = {5, 9, 6, 7};
    const int combos[] = {mds::panel::kMorphCombo0, mds::panel::kMorphCombo1,
                          mds::panel::kMorphCombo2, mds::panel::kMorphCombo3};
    const int sliders[] = {mds::panel::kMorphSlider0, mds::panel::kMorphSlider1,
                           mds::panel::kMorphSlider2, mds::panel::kMorphSlider3};
    const int edits[] = {mds::panel::kMorphEdit0, mds::panel::kMorphEdit1, mds::panel::kMorphEdit2,
                         mds::panel::kMorphEdit3};
    const int previous[] = {mds::panel::kMorphPreviousButton0, mds::panel::kMorphPreviousButton1,
                            mds::panel::kMorphPreviousButton2, mds::panel::kMorphPreviousButton3};
    const int next[] = {mds::panel::kMorphNextButton0, mds::panel::kMorphNextButton1,
                        mds::panel::kMorphNextButton2, mds::panel::kMorphNextButton3};
    f.model->morphs = morphs.data();
    f.model->morphCount = static_cast<int>(morphs.size());
    f.model->physicsMode = 2;
    for (int i = 0; i < static_cast<int>(morphs.size()); ++i) {
        morphs[i].panel = static_cast<mdl::MorphPanel>(categories[i]);
        morphs[i].value = i / 16.0f;
    }
    for (int lane = 0; lane < 4; ++lane) {
        HWND combo = Child(f.window, combos[lane], "COMBOBOX", CBS_DROPDOWNLIST);
        Add(combo, "first");
        Add(combo, "last");
        morphs[last[lane]].value = 0.29f;
        Child(f.window, sliders[lane], TRACKBAR_CLASSA);
        Child(f.window, edits[lane]);
        f.model->selectedMorphs[lane] = first[lane];
        Pick(f.window, combos[lane], 0);
    }
    for (int lane = 0; lane < 4; ++lane) {
        const auto check = [&](int index, int cursor) {
            constexpr int sliderAt029 = sizeof(void*) == 8 ? 29 : 28;
            const int expectedPosition =
                cursor == 1 ? sliderAt029 : static_cast<int>(morphs[index].value * 100);
            Check(f.model->selectedMorphs[lane] == index &&
                      SendDlgItemMessageA(f.window, combos[lane], CB_GETCURSEL, 0, 0) == cursor &&
                      SendDlgItemMessageA(f.window, sliders[lane], TBM_GETPOS, 0, 0) ==
                          expectedPosition &&
                      NumberNear(f.window, edits[lane], morphs[index].value),
                  "category arrows keep the model index, combo, slider and value synchronized");
            if (cursor == 1)
                Check(TextIs(f.window, edits[lane], "0.2900"),
                      "show the original four-decimal weight");
            for (int other = 0; other < 4; ++other)
                if (other != lane)
                    Check(f.model->selectedMorphs[other] == first[other],
                          "category arrows preserve the other categories");
        };
        int expectedCursor = 0;
        for (int command : {next[lane], next[lane], previous[lane], previous[lane]}) {
            mds::CommandDispatch(nullptr, MAKEWPARAM(command, BN_CLICKED));
            expectedCursor ^= 1;
            check(expectedCursor ? last[lane] : first[lane], expectedCursor);
        }
    }
    for (int lane = 0; lane < 4; ++lane) {
        // The original stops after a full circle without updating the controls
        // when this category has only one entry.
        morphs[last[lane]].panel = mdl::MorphPanel::system;
        SendDlgItemMessageA(f.window, combos[lane], CB_DELETESTRING, 1, 0);
        SendDlgItemMessageA(f.window, sliders[lane], TBM_SETPOS, TRUE, 73);
        SetDlgItemTextA(f.window, edits[lane], "unchanged");
        for (int command : {previous[lane], next[lane]}) {
            mds::CommandDispatch(nullptr, MAKEWPARAM(command, BN_CLICKED));
            Check(f.model->selectedMorphs[lane] == first[lane] &&
                      SendDlgItemMessageA(f.window, combos[lane], CB_GETCURSEL, 0, 0) == 0 &&
                      SendDlgItemMessageA(f.window, sliders[lane], TBM_GETPOS, 0, 0) == 73 &&
                      TextIs(f.window, edits[lane], "unchanged"),
                  "a single morph preserves controls after a full-circle search");
        }
    }
    for (int index : {-1, 0}) {
        f.model->selectedMorphs[0] = index;
        f.model->physicsMode = 0;
        for (int command : {previous[0], next[0]}) {
            mds::CommandDispatch(nullptr, MAKEWPARAM(command, BN_CLICKED));
            Check(f.model->selectedMorphs[0] == index && TextIs(f.window, edits[0], "unchanged"),
                  "unset selection and the PMD base morph retain the original early return");
        }
    }
}

void TestNumericCommitAndReadout() {
    Fixture f;
    f.selected[0] = f.selected[2] = 1;
    for (int axis = 0; axis < 3; ++axis) {
        const int id = mds::panel::kReadoutPosXEdit + axis;
        SetDlgItemTextA(f.window, id, "42.5");
        const float before = f.bones[2].trans[axis];
        mds::CommitEditControlTail(f.app.get(), GetDlgItem(f.window, id));
        Check(f.bones[2].trans[axis] == 42.5f && f.edited[2] == 1 && f.edited[0] == 2 &&
                  f.Undo().operation == mdl::UndoOperation::BonePose && f.Undo().recordCount == 2 &&
                  f.Undo().bonePose[0].boneIndex == 0 && f.Undo().bonePose[1].boneIndex == 2 &&
                  f.Undo().bonePose[1].position[axis] == before &&
                  f.Undo().bonePose[1].poseEdited == 4,
              "numeric commit snapshots selected bones before changing only the active bone");
        std::int32_t frame = 0;
        mds::UndoModelEdit(f.model.get(), frame);
        Check(f.bones[2].trans[axis] == before && f.edited[2] == 4,
              "numeric commit undo restores the pose and pending edit marker");
    }
    for (int axis = 0; axis < 3; ++axis) {
        mds::PostViewRefresh(f.app.get());
        const int id = mds::panel::kReadoutRotXEdit + axis;
        SetDlgItemTextA(f.window, id, "90");
        mds::CommitEditControlTail(f.app.get(), GetDlgItem(f.window, id));
        const float sign = axis == 0 ? 1.0f : -1.0f;
        Check(
            std::fabs(f.bones[2].rotQuat[axis] - sign * 0.70710678f) < 0.000001f &&
                std::fabs(f.bones[2].rotQuat[3] - 0.70710678f) < 0.000001f && f.edited[2] == 1 &&
                f.Undo().bonePose[1].rotation[3] == 1,
            "rotation commit preserves Euler axis signs and snapshots before quaternion composition");
        std::int32_t frame = 0;
        mds::UndoModelEdit(f.model.get(), frame);
        Check(f.bones[2].rotQuat[3] == 1 && f.bones[2].rotQuat[axis] == 0 && f.edited[2] == 4,
              "rotation undo restores the original quaternion and edit marker");
    }
    f.app->PlaybackPhysicsMode() = 3;
    f.bones[2].ikBackup[0] = 72;
    for (int flag : {0, 1, 2, 3}) {
        f.bones[2].hasRigidBody = static_cast<unsigned char>(flag);
        mds::PostViewRefresh(f.app.get());
        Check(TextIs(f.window, mds::panel::kReadoutPosXEdit, flag & 1 ? "72.00" : "12.00"),
              "physics readout uses the original raw bit gate and correct backup pose");
    }
    f.app->CameraMode() = 1;
    const std::uint32_t angleBits = 0x3C00ADFB;
    float angle;
    std::memcpy(&angle, &angleBits, sizeof angle);
    f.app->CameraPitch() = -angle;
    f.app->CameraYaw() = f.app->CameraRoll() = angle;
    mds::PostViewRefresh(f.app.get());
#if defined(_M_X64)
    const char* expected = "0.4"; // Original divss/mulss, not double arithmetic.
#else
    const char* expected = "0.5"; // Original x87 result goes straight to printf's double slot.
#endif
    Check(TextIs(f.window, mds::panel::kReadoutRotXEdit, expected),
          "camera pitch retains each architecture's division and float store");
    Check(TextIs(f.window, mds::panel::kReadoutRotYEdit, expected) &&
              TextIs(f.window, mds::panel::kReadoutRotZEdit, expected),
          "camera readouts retain each architecture's original rounding stages");
}

void TestLightDirectionEdits() {
    Fixture f;
    constexpr int positionAt029 = sizeof(void*) == 8 ? 29 : 28;
    struct Input {
        const char* text;
        float direction;
        int position;
    };
    const Input inputs[] = {
        {"0.29", 0.29f, positionAt029},
        {"-0.29", -0.29f, -positionAt029},
        {"0.01", 0.01f, sizeof(void*) == 8 ? 1 : 0},
        {"-0.299", -0.299f, -29},
    };
    for (int axis = 0; axis < 3; ++axis) {
        HWND edit = Child(f.window, mds::panel::kLightDirEditX + axis);
        HWND slider = Child(f.window, mds::panel::kLightDirSliderX + axis, TRACKBAR_CLASSA);
        SendMessageA(slider, TBM_SETRANGE, FALSE, MAKELPARAM(-100, 100));
        for (const Input& input : inputs) {
            SetWindowTextA(edit, input.text);
            mds::EditSubclassProc(edit, WM_KEYDOWN, VK_RETURN, 0);
            Check(f.app->LightDirection()[axis] == input.direction,
                  "Enter stores the typed light direction on the selected axis");
            Check(SendMessageA(slider, TBM_GETPOS, 0, 0) == input.position,
                  "the light direction slider truncates at the native precision");
        }
    }
}

void TestGravityNoiseOnFrameStep() {
    Fixture f;
    mdl::GravityKey keys[3]{};
    keys[0].next = 1;
    keys[1].frame = 2;
    keys[1].next = 2;
    keys[1].noiseEnabled = 0x80;
    keys[2].frame = 4;
    keys[2].previous = 1;
    f.app->ModelSlot(f.app->SelectedModelSlot()) = nullptr;
    f.app->CameraMode() = 1;
    f.app->GravityKeys() = keys;
    HWND dialog = f.app->GravitySettingDialog() = Child(f.window, 0, "STATIC");
    Child(dialog, mds::panel::kGravityNoiseCheckbox, "BUTTON", BS_AUTOCHECKBOX);
    HWND amount = Child(dialog, mds::panel::kGravityNoiseEdit);

    const unsigned char guard[] = {0x12, 0x34, 0x56};
    for (bool forward : {true, false}) {
        for (int step = 1; step <= 5; ++step) {
            const int frame = forward ? step : 5 - step;
            const bool enabled = frame >= 2 && frame < 4;
            std::memcpy(f.app->state.pad368.b, guard, sizeof guard);
            mds::StepFrame(f.app.get(), forward);
            Check(f.app->GravityNoiseEnabled() == (enabled ? 0x80 : 0),
                  "stepping applies the noise flag byte from the most recent gravity key");
            Check(std::memcmp(f.app->state.pad368.b, guard, sizeof guard) == 0,
                  "applying a gravity key writes only the noise flag byte");
            Check(IsDlgButtonChecked(dialog, mds::panel::kGravityNoiseCheckbox) ==
                      (enabled ? BST_CHECKED : BST_UNCHECKED),
                  "the gravity noise checkbox follows the effective key");
            Check((IsWindowEnabled(amount) != FALSE) == enabled,
                  "the gravity noise amount is editable while noise is on");
        }
    }
}

void TestGravityNoiseAmountOnFrameStep() {
    Fixture f;
    mdl::GravityKey keys[2]{};
    keys[0].next = 1;
    keys[0].noiseEnabled = keys[1].noiseEnabled = 1;
    f.app->ModelSlot(f.app->SelectedModelSlot()) = nullptr;
    f.app->CameraMode() = 1;
    f.app->GravityKeys() = keys;
    HWND dialog = f.app->GravitySettingDialog() = Child(f.window, 0, "STATIC");
    Child(dialog, mds::panel::kGravityNoiseEdit);

    const auto checkStep = [&](int frame, bool forward, int expected) {
        f.app->CurrentFrame() = forward ? frame - 1 : frame + 1;
        mds::StepFrame(f.app.get(), forward);
        Check(f.app->GravityNoise() == expected, "frame stepping applies the native noise amount");
        BOOL valid = FALSE;
        const UINT shown = GetDlgItemInt(dialog, mds::panel::kGravityNoiseEdit, &valid, TRUE);
        Check(valid && static_cast<int>(shown) == expected,
              "the gravity dialog shows the effective noise amount");
    };
    const auto checkAmounts = [&](int ascending, int descending, int midpoint, int wideDelta) {
        keys[1].frame = 10;
        keys[0].noise = 0;
        keys[1].noise = 10;
        checkStep(7, true, ascending);
        checkStep(10, true, 10);
        keys[0].noise = 10;
        keys[1].noise = 0;
        checkStep(7, false, descending);
        checkStep(11, false, 0);
        keys[1].frame = (1u << 24) + 1;
        keys[0].noise = 0;
        keys[1].noise = 2;
        checkStep(1 << 23, true, midpoint);
        keys[1].frame = 2;
        keys[1].noise = (1 << 24) + 3;
        checkStep(1, true, wideDelta);
    };
#if defined(_M_IX86)
    const unsigned saved = _controlfp(0, 0);
    _controlfp(_PC_24, _MCW_PC);
    checkAmounts(7, 3, 0, 8388610);
    _controlfp(_PC_53, _MCW_PC);
    checkAmounts(6, 4, 0, 8388609);
    _controlfp(_PC_64, _MCW_PC);
    checkAmounts(6, 4, 0, 8388609);
    _controlfp(saved, _MCW_PC);
#else
    checkAmounts(7, 3, 1, 8388610);
#endif
}

void TestGravityKeyInterpolationOnFrameStep() {
    Fixture f;
    mdl::GravityKey keys[] = {
        {0, 0, 1, 9.8f, {1.0f, -1.0f, 0.2f}},
        {3, 0, 0, 0.1f, {0.1f, -0.1f, -0.1f}},
    };
    f.app->ModelSlot(f.app->SelectedModelSlot()) = nullptr;
    f.app->CameraMode() = 1;
    f.app->GravityKeys() = keys;
    HWND dialog = f.app->GravitySettingDialog() = Child(f.window, 0, "STATIC");
    HWND slider = Child(dialog, mds::panel::kGravityDirXSlider, TRACKBAR_CLASSA);
    SendMessageA(slider, TBM_SETRANGE, FALSE, MAKELPARAM(-100, 100));

    struct Sample {
        std::uint32_t magnitude, direction[3];
        int sliderX;
    };
    const auto check = [&](const Sample& expected) {
        for (bool forward : {true, false}) {
            f.app->CurrentFrame() = forward ? 1 : 3;
            mds::StepFrame(f.app.get(), forward);
            Check(std::memcmp(&f.app->GravityMagnitude(), &expected.magnitude, sizeof(float)) == 0,
                  "stepping to frame 2 gives the native gravity magnitude");
            Check(std::memcmp(f.app->GravityDirection(), expected.direction,
                              sizeof expected.direction) == 0,
                  "stepping to frame 2 gives the native XYZ gravity direction");
            Check(SendMessageA(slider, TBM_GETPOS, 0, 0) == expected.sliderX,
                  "the gravity X slider shows the interpolated direction");
        }
    };
    constexpr Sample single = {0x40555556, {0x3ecccccc, 0xbecccccc, 0xb2800000}, 39};
#if defined(_M_IX86)
    constexpr Sample extended = {0x40555556, {0x3ecccccd, 0xbecccccd, 0xb23bbbbc}, 40};
    const unsigned saved = _controlfp(0, 0);
    _controlfp(_PC_24, _MCW_PC);
    check(single);
    for (unsigned precision : {_PC_53, _PC_64}) {
        _controlfp(precision, _MCW_PC);
        check(extended);
    }
    _controlfp(saved, _MCW_PC);
#else
    check(single);
#endif
}

void TestGravityDirectionSliders() {
    Fixture f;
    mdl::GravityKey keys[] = {
        {0, 0, 1, 0, {}},
        {4, 0, 0, 0, {0.58f, -0.58f, 0.02f}},
    };
    f.app->ModelSlot(f.app->SelectedModelSlot()) = nullptr;
    f.app->CameraMode() = 1;
    f.app->GravityKeys() = keys;
    HWND dialog = Child(f.window, 0, "STATIC");
    for (int id = mds::panel::kGravityAccelEdit; id <= mds::panel::kGravityNoiseEdit; ++id)
        Child(dialog, id);
    HWND sliders[3];
    for (int axis = 0; axis < 3; ++axis)
        sliders[axis] = Child(dialog, mds::panel::kGravityDirXSlider + axis, TRACKBAR_CLASSA);

    const auto checkPositions = [&](std::array<int, 3> expected) {
        for (int axis = 0; axis < 3; ++axis)
            Check(SendMessageA(sliders[axis], TBM_GETPOS, 0, 0) == expected[axis],
                  "each gravity direction slider shows its native position");
    };
    const auto stepTo = [&](int frame, std::array<int, 3> expected) {
        f.app->CurrentFrame() = frame - 1;
        for (HWND slider : sliders)
            SendMessageA(slider, TBM_SETPOS, TRUE, 100);
        mds::StepFrame(f.app.get(), true);
        checkPositions(expected);
    };
#if defined(_M_IX86)
    const unsigned saved = _controlfp(0, 0);
    _controlfp(_PC_53, _MCW_PC);
    constexpr std::array<int, 3> atKey = {57, -57, 1}, halfway = {28, -28, 0};
#else
    constexpr std::array<int, 3> atKey = {58, -58, 2}, halfway = {29, -29, 1};
#endif
    f.app->GravityX() = keys[1].direction[0];
    f.app->GravityY() = keys[1].direction[1];
    f.app->GravityZ() = keys[1].direction[2];
    mds::GravitySettingDlgProc(dialog, WM_INITDIALOG, 0, 0);
    f.app->GravitySettingDialog() = dialog;
    checkPositions(atKey);
    stepTo(4, atKey);
    stepTo(2, halfway);
    stepTo(5, atKey);
    stepTo(3, {43, -43, 1});
#if defined(_M_IX86)
    _controlfp(saved, _MCW_PC);
#endif
}

void TestSelfShadowOnFrameStep() {
    Fixture f;
    mdl::SelfShadowKey keys[] = {
        {0, 0, 1, 1, {}, 0.07f},
        {10, 0, 0, 2, {}, 0.03f},
    };
    f.app->ModelSlot(f.app->SelectedModelSlot()) = nullptr;
    f.app->CameraMode() = 1;
    f.app->ShadowKeys() = keys;
    HWND slider = Child(f.window, mds::panel::kSelfShadowRangeSlider, TRACKBAR_CLASSA);
    SendMessageA(slider, TBM_SETRANGE, FALSE, MAKELPARAM(0, 9999));
    Child(f.window, mds::panel::kSelfShadowRangeEdit);
    for (int id : {mds::panel::kEditOffCheckbox, mds::panel::kEditMode1Checkbox,
                   mds::panel::kEditMode2Checkbox})
        Child(f.window, id, "BUTTON", BS_RADIOBUTTON);

    const auto step = [&](bool forward, const mdl::SelfShadowKey& expected, int range) {
        mds::StepFrame(f.app.get(), forward);
        Check(f.app->SelfShadowMode() == expected.mode &&
                  f.app->ShadowDistance() == expected.distance,
              "frame stepping applies the most recent self-shadow mode and distance");
        for (int mode = 0; mode <= 2; ++mode)
            Check(IsDlgButtonChecked(f.window, mds::panel::kEditOffCheckbox + mode) ==
                      (mode == expected.mode ? BST_CHECKED : BST_UNCHECKED),
                  "the self-shadow buttons show the active mode");
        Check(SendMessageA(slider, TBM_GETPOS, 0, 0) == range &&
                  GetDlgItemInt(f.window, mds::panel::kSelfShadowRangeEdit, nullptr, FALSE) ==
                      static_cast<UINT>(range),
              "the self-shadow slider and edit show the active range");
    };
    f.app->CurrentFrame() = 8;
    step(true, keys[0], 3000);
    step(true, keys[1], 7000);
    step(true, keys[1], 7000);
    step(false, keys[1], 7000);
    step(false, keys[0], 3000);
    f.app->CurrentFrame() = 100;
    step(false, keys[1], 7000);

#if defined(_M_IX86)
    const unsigned saved = _controlfp(0, 0);
    _controlfp(_PC_53, _MCW_PC);
#endif
    constexpr float halfway = 0.050005f;
    const auto setDistance = [&](float distance, int position, const char* text) {
        mds::SetSelfShadowDistanceControls(f.window, distance);
        Check(SendMessageA(slider, TBM_GETPOS, 0, 0) == position,
              "self-shadow distance sets the initial slider position");
        Check(TextIs(f.window, mds::panel::kSelfShadowRangeEdit, text),
              "self-shadow distance sets the initial edit text");
    };
    setDistance(0.01125f, 8875, "8875");
    setDistance(halfway, 5000, "5000");
    setDistance(std::nextafter(halfway, 1.0f), 4999, "4999");
    keys[0].distance = halfway;
    keys[1].distance = std::nextafter(halfway, 1.0f);
    f.app->CurrentFrame() = 8;
    step(true, keys[0], 5000);
    step(true, keys[1], 4999);
    keys[1].distance = halfway;
    step(true, keys[1], 5000);
    keys[1].distance = std::nextafter(halfway, 0.0f);
    step(false, keys[1], 5000);
#if defined(_M_IX86)
    keys[1].distance = 0.060005f;
    step(true, keys[1], 3999);
    _controlfp(_PC_24, _MCW_PC);
    step(false, keys[1], 4000);
    _controlfp(saved, _MCW_PC);
#endif
}

void TestSelfShadowPlayback() {
    auto app = std::make_unique<mds::MMDApp>();
    app->state = {};
    mdl::SelfShadowKey keys[] = {
        {0, 0, 1, 1, {}, 0.07f},
        {30, 0, 0, 2, {}, 0.03f},
    };
    app->CameraMode() = 1;
    app->ShadowKeys() = keys;
    app->ShadowTrackActive() = 1;
    const auto play = [&](float seconds, int index, bool active) {
        app->PlaybackCursorSeconds() = seconds;
        mds::PlaybackPoseAdvance(app.get(), 0);
        Check(app->SelfShadowMode() == keys[index].mode &&
                  app->ShadowDistance() == keys[index].distance &&
                  (app->ShadowTrackActive() != 0) == active,
              "playback holds the previous shadow key and retires the track past the last key");
    };
    play(0.0f, 0, true);
    play(0.75f, 0, true);
    play(1.0f, 1, true);
    play(1.25f, 1, false);
    app->ShadowKeys() = nullptr;
}

void TestSelfShadowDistanceEdit() {
    Fixture f;
    HWND edit = Child(f.window, mds::panel::kSelfShadowRangeEdit);
    HWND slider = Child(f.window, mds::panel::kSelfShadowRangeSlider, TRACKBAR_CLASSA);
    SendMessageA(slider, TBM_SETRANGE, FALSE, MAKELPARAM(0, 9999));
    const auto enter = [&](const char* text, float distance, int position) {
        SetWindowTextA(edit, text);
        mds::EditSubclassProc(edit, WM_KEYDOWN, VK_RETURN, 0);
        Check(f.app->ShadowDistance() == distance, "Enter stores the native self-shadow distance");
        Check(SendMessageA(slider, TBM_GETPOS, 0, 0) == position,
              "Enter truncates the typed self-shadow range for the slider");
    };
    enter("0.4", 0x1.999566p-4f, 0);
    enter("9999.999", 0x1.a36e2ep-24f, 9999);

    SendMessageA(slider, TBM_SETPOS, TRUE, 8875);
    f.app->SceneModified() = 0;
    mds::HandleHScroll(slider, TB_THUMBTRACK);
    Check(f.app->ShadowDistance() == 0.01125f &&
              TextIs(f.window, mds::panel::kSelfShadowRangeEdit, "8875") && f.app->SceneModified(),
          "dragging the self-shadow slider updates the distance and edit");
}

void TestCameraRegistration() {
    Fixture f;
    auto& app = *f.app;
    std::vector<mdl::CameraKey> keys(mdl::kTimelineKeyCapacity);
    app.CameraKeys() = keys.data();
    const auto box = Child(f.window, mds::panel::kAutoInterpolationCheckbox, "BUTTON", BS_CHECKBOX);
    const auto defaultCurve = [](const mdl::CameraKey& key) {
        for (int row = 0; row < 4; ++row) {
            for (auto value : key.interpolation[row]) {
                if (value != (row < 2 ? 20 : 107))
                    return false;
            }
        }
        return true;
    };
    app.CurrentFrame() = 48;
    app.CameraFov() = 38.75f;
    app.CameraPosition()[1] = 6.5f;
    app.CameraRotation()[2] = 0.375f;
    app.CameraParentModel() = 3;
    app.CameraParentBone() = 4;
    mds::RegisterCameraState(&app, 20);
    auto& key = keys[1];
    Check(key.frame == 20 && app.LastRegisteredFrame() == 20 && key.fov == 38 &&
              key.eye[1] == 6.5f && key.target[2] == 0.375f && key.parentModel == 3 &&
              key.parentBone == 4 && defaultCurve(key),
          "manual camera registration uses the absolute frame and default interpolation");

    key.interpolation[3][5] = 42;
    app.CameraDistance() = -55.0f;
    app.LastRegisteredFrame() = 9;
    mds::RegisterCameraState(&app, 20);
    Check(key.distance == -55.0f && key.interpolation[3][5] == 42 &&
              app.LastRegisteredFrame() == 9 && !keys[2].frame,
          "overwriting a camera key preserves its curve and the timeline extent");
    SendMessageA(box, BM_SETCHECK, BST_CHECKED, 0);
    mds::RegisterCameraState(&app, 20);
    Check(defaultCurve(key), "checked interpolation reset applies on overwrite");

    mdl::CameraClipboardRecord pasted{};
    pasted.frame = 20u - static_cast<unsigned>(app.CurrentFrame());
    pasted.interpolation[23] = 89;
    Check(mds::RegisterCameraKey(&app, pasted) && key.interpolation[3][5] == 89,
          "camera paste uses the source curve even with interpolation reset checked");
    app.CameraKeys() = nullptr;
}

void TestLightKeyInterpolation() {
    Fixture f;
    struct LightDevice : SnapshotDeviceFixture {
        LightDevice() : SnapshotDeviceFixture(nullptr) {}
        D3DLIGHT9 light{};
        HRESULT STDMETHODCALLTYPE SetLight(DWORD, const D3DLIGHT9* value) override {
            light = *value;
            return S_OK;
        }
    } device;
    mdl::LightKey keys[] = {
        {0, 0, 1, {-1.0f, 1.0f, 0.1f}, {0.75f, 0.5f, 0.875f}},
        {10, 0, 0, {1.0f, -1.0f, -0.2f}, {0.0f, 0.125f, 0.0f}},
    };
    f.app->ModelSlot(f.app->SelectedModelSlot()) = nullptr;
    f.app->CameraMode() = 1;
    f.app->LightKeys() = keys;
    HWND slider = Child(f.window, mds::panel::kLightDirSliderX, TRACKBAR_CLASSA);
    SendMessageA(slider, TBM_SETRANGE, FALSE, MAKELPARAM(-100, 100));
    const auto stepTo = [&](int frame) {
        f.app->CurrentFrame() = frame + 1;
        mds::StepFrame(f.app.get(), false);
    };
    const auto playAt = [&](float seconds) {
        device.light = {};
        f.app->PlaybackCursorSeconds() = seconds;
        f.app->LightTrackCursor() = 0;
        f.app->LightTrackActive() = 1;
        f.renderer->device = &device;
        mds::PlaybackPoseAdvance(f.app.get(), 0);
        f.renderer->device = nullptr;
    };

    struct Sample {
        int frame, sliderX;
        std::uint32_t direction[3], color[3];
    };
    const Sample samples[] = {
#if defined(_M_X64)
        {3, -39, {0xbecccccc, 0x3ecccccc, 0x3c23d708}, {0x3f066666, 0x3ec66666, 0x3f1ccccc}},
        {7, 39, {0x3ecccccc, 0xbecccccc, 0xbde147af}, {0x3e666668, 0x3e733334, 0x3e866666}},
#else
        {3, -39, {0xbecccccc, 0x3ecccccc, 0x3c23d704}, {0x3f066666, 0x3ec66666, 0x3f1ccccd}},
        {7, 39, {0x3ecccccc, 0xbecccccc, 0xbde147af}, {0x3e666667, 0x3e733334, 0x3e866667}},
#endif
    };
    for (const Sample& sample : samples) {
        stepTo(sample.frame);
        Check(std::memcmp(f.app->LightDirection(), sample.direction, sizeof sample.direction) == 0,
              "all three light directions use the native interpolation precision");
        Check(std::memcmp(f.app->LightColor(), sample.color, sizeof sample.color) == 0,
              "all three light colors use the native interpolation precision");
        Check(SendMessageA(slider, TBM_GETPOS, 0, 0) == sample.sliderX,
              "frame stepping shows the interpolated light direction on the slider");
        playAt(sample.frame / 30.0f);
        Check(std::memcmp(&device.light.Direction, sample.direction, sizeof sample.direction) == 0,
              "playback sends the native XYZ interpolation to the device");
        Check(std::memcmp(&device.light.Ambient.r, sample.color, sizeof sample.color) == 0,
              "playback sends the native RGB interpolation to the device");
    }
    for (int frame : {0, 10, 11}) {
        stepTo(frame);
        const auto& key = keys[frame == 0 ? 0 : 1];
        Check(std::memcmp(f.app->LightDirection(), key.direction, sizeof key.direction) == 0 &&
                  std::memcmp(f.app->LightColor(), key.color, sizeof key.color) == 0,
              "on a light key or past the last key the six stored components are copied exactly");
        playAt(frame / 30.0f);
        Check(std::memcmp(&device.light.Direction, key.direction, sizeof key.direction) == 0 &&
                  std::memcmp(&device.light.Ambient.r, key.color, sizeof key.color) == 0,
              "playback copies the exact and terminal light keys to the device");
    }
    keys[1].frame = (1u << 24) + 1;
    stepTo(1 << 23);
    constexpr float midpointX = sizeof(void*) == 8 ? 0.0f : -0x1p-24f;
    Check(f.app->LightDirection()[0] == midpointX,
          "large frame intervals use the native precision for division");

    keys[0].direction[0] = 0.0f;
    playAt(0.5f);
    constexpr float longIntervalX = sizeof(void*) == 8 ? 0x1.ep-21f : 0x1.dffffep-21f;
    Check(device.light.Direction.x == longIntervalX, "playback uses the full light key interval");
    keys[1].frame = 30;
    keys[0].color[0] = 0.1f;
    keys[1].color[0] = 0.3f;
    playAt(0.5f);
    Check(device.light.Direction.z == -0x1.99999cp-5f,
          "playback rounds the Z delta before interpolating the midpoint");
    Check(device.light.Ambient.r == 0x1.99999cp-3f,
          "playback rounds the red delta before interpolating the midpoint");
    keys[1].frame = 10;
    playAt(0.07775f);
    Check(device.light.Direction.x == 0x1.ddcc64p-3f,
          "playback rounds the cursor at the half-thousandth frame boundary");
}

void TestViewPresetButtons() {
    Fixture f;
    auto& app = *f.app;
    mdl::CameraKey key{};
    key.parentModel = app.SelectedModelSlot();
    key.eye[2] = 17.0f;
    app.CameraKeys() = &key;
    app.CameraParentModel() = key.parentModel;
    app.CameraParentBone() = 0;
    struct Preset {
        int button;
        std::uint32_t pitch, yaw;
    };
    const Preset presets[] = {
        {mds::panel::kViewFrontButton, 0, 0},
        {mds::panel::kViewBackButton, 0, 0x40490FD8},
        {mds::panel::kViewTopButton, 0xBFC90FF9, 0},
        {mds::panel::kViewLeftButton, 0, 0x3FC90FF9},
        {mds::panel::kViewRightButton, 0, 0xBFC90FF9},
        {mds::panel::kViewBottomButton, 0x3FC90FF9, 0},
    };
    for (const auto& preset : presets) {
        const auto click = [&] {
            mds::CommandDispatch(nullptr, MAKEWPARAM(preset.button, BN_CLICKED));
        };
        const std::uint32_t expected[] = {preset.pitch, preset.yaw, 0};
        app.CameraMode() = 1;
        app.CameraPitch() = app.CameraYaw() = app.CameraRoll() = 1.0f;
        app.CameraDistance() = 21.0f;
        click();
        Check(std::memcmp(app.CameraRotation(), expected, sizeof expected) == 0 &&
                  app.CameraDistance() == -45.0f, "camera button writes the native preset angles");

        app.CameraMode() = 0;
        app.state.followCameraEnabled = 3;
        app.CameraDistance() = 21.0f;
        app.ViewOffsetX() = 8.0f;
        app.CameraAttachmentTransformSuppressed() = 0;
        app.SelectGlobalTimelineTrack(mds::GlobalTimelineTrack::Light);
        click();
        Check(app.CameraDistance() == 21.0f && app.ViewOffsetX() == 8.0f &&
                  app.GlobalTrackSelected(mds::GlobalTimelineTrack::Camera),
              "stopped follow preserves the view and selects the camera track");

        app.state.followCameraEnabled = 2;
        app.CameraPitch() = app.CameraYaw() = app.CameraRoll() = 1.0f;
        click();
        if (preset.button == mds::panel::kViewBottomButton) {
            Check(app.CameraPositionZ() == key.eye[2] && app.CameraDistance() == key.eye[2] &&
                      app.CameraAttachmentTransformSuppressed() == 0,
                  "model bottom button reloads the keyed camera and applies its attachment");
        } else {
            const float expectedHeight = preset.button == mds::panel::kViewTopButton ? 0.0f : 10.0f;
            Check(std::memcmp(app.CameraRotation(), expected, sizeof expected) == 0 &&
                      app.CameraDistance() == -45.0f && app.ViewOffsetX() == 0.0f &&
                      app.ViewOffsetY() == expectedHeight &&
                      app.CameraAttachmentTransformSuppressed() == 0,
                  "clear follow bit applies the model preset without suppressing its attachment");
        }
    }
    app.state.followCameraEnabled = 3;
    app.PlaybackActive() = 1;
    app.CameraReferenceMode() = mds::CameraAttachmentReference::SelectedBone;
    mds::CommandDispatch(nullptr, MAKEWPARAM(mds::panel::kViewFrontButton, BN_CLICKED));
    Check(app.CameraDistance() == -45.0f && app.ViewOffsetY() == 0.0f &&
              app.CameraAttachmentTransformSuppressed() == 1,
          "a preset during playback suppresses the followed attachment and uses the selected bone height");
}

LRESULT CALLBACK ReleaseMiddleButtonOnReadout(HWND window, UINT message, WPARAM wparam,
                                              LPARAM lparam, UINT_PTR, DWORD_PTR data) {
    if (message == WM_SETTEXT)
        reinterpret_cast<mds::MMDApp*>(data)->MiddleMouseButtonState() = 2;
    return DefSubclassProc(window, message, wparam, lparam);
}

void TestViewportDragFollow() {
    Fixture f;
    auto& app = *f.app;
    app.MouseX() = 100;
    app.MouseY() = 50;
    const int selected = app.SelectedModelSlot();
    struct DragCase {
        unsigned char viewport, follow;
        int parent;
        unsigned char playing;
        bool acceptsInput, followsSelection;
    };
    const DragCase cases[] = {
        {2, 3, selected, 0, false, false},
        {3, 2, selected, 0, true, false},
        {3, 3, selected, 0, true, true},
        {1, 1, selected - 1, 0, true, false},
        {1, 1, -1, 0, true, false},
        {1, 1, selected, 1, true, false},
    };
    for (const auto& c : cases) {
        app.ViewportInputActive() = c.viewport;
        app.state.followCameraEnabled = c.follow;
        app.CameraParentModel() = c.parent;
        app.PlaybackActive() = c.playing;
        for (bool right : {true, false}) {
            auto& button = right ? app.RightMouseButtonState() : app.MiddleMouseButtonState();
            const auto drag = right ? mds::ConsumeRightButtonDrag : mds::ConsumeMiddleButtonPan;
            app.CameraYaw() = app.CameraPitch() = 0.0f;
            app.ViewOffsetX() = app.ViewOffsetY() = 0.0f;
            app.state.viewDirty = 0;
            app.WindowLayoutReady() = 0;
            SetDlgItemTextA(f.window, mds::panel::kReadoutPosXEdit, "");
            button = 3;
            drag(&app);
            const bool orbit = right && c.acceptsInput && !c.followsSelection;
            const bool pan = !right && c.acceptsInput;
            Check(app.CameraYaw() == (orbit ? -1.0f : 0.0f) &&
                      app.CameraPitch() == (orbit ? -0.5f : 0.0f),
                  "right drag orbits only when the viewport accepts input and the camera is free to orbit");
            Check(app.ViewOffsetX() == (pan ? -5.0f : 0.0f) &&
                      app.ViewOffsetY() == (pan ? 2.5f : 0.0f),
                  "middle drag pans the active model view even while following it");
            const int invalidated = c.followsSelection ? 1 : 0;
            Check(app.state.viewDirty == invalidated && app.WindowLayoutReady() == invalidated,
                  "holding a viewport button invalidates the followed selection");
            Check(TextIs(f.window, mds::panel::kReadoutPosXEdit, orbit || pan ? "12.00" : ""),
                  "only an orbit or pan updates the model readout on hold");

            app.state.viewDirty = 1;
            app.WindowLayoutReady() = 0;
            SetDlgItemTextA(f.window, mds::panel::kReadoutPosXEdit, "");
            button = 2;
            drag(&app);
            Check(app.state.viewDirty == (c.followsSelection ? 0 : 1) &&
                      app.WindowLayoutReady() == invalidated &&
                      TextIs(f.window, mds::panel::kReadoutPosXEdit, ""),
                  "release clears the followed selection's dirty flag without overwriting the readout");
            button = 0;
        }
    }

    app.PlaybackActive() = 0;
    app.CameraParentModel() = selected;
    app.ViewportInputActive() = app.state.followCameraEnabled = 3;
    app.MiddleMouseButtonState() = 3;
    app.state.viewDirty = 1;
    HWND readout = GetDlgItem(f.window, mds::panel::kReadoutPosXEdit);
    Check(SetWindowSubclass(readout, ReleaseMiddleButtonOnReadout, 1, reinterpret_cast<DWORD_PTR>(&app)) != 0,
          "install the readout callback that releases the middle button");
    mds::ConsumeMiddleButtonPan(&app);
    RemoveWindowSubclass(readout, ReleaseMiddleButtonOnReadout, 1);
    Check(app.MiddleMouseButtonState() == 2 && app.state.viewDirty == 0,
          "a release during the synchronous readout refresh is handled in the same frame");
}

void TestCameraToolPress() {
    Fixture f;
    auto& app = *f.app;
    using mds::ViewportToolAction;
    using mds::GlobalTimelineTrack;
    const POINT center{300, 200};
    app.ViewportRect() = {center.x - 100, center.y - 80, center.x + 100, center.y + 80};
    const int selected = app.SelectedModelSlot();
    struct Press {
        unsigned char viewport, follow;
        int parent;
        unsigned char playing, cameraMode;
        bool refresh, beginDrag;
    };
    const Press cases[] = {
        {1, 1, selected, 0, 0, true, false},
        {3, 3, selected, 0, 0, true, false},
        {2, 1, selected, 0, 0, false, false},
        {1, 2, selected, 0, 0, false, true},
        {1, 1, selected - 1, 0, 0, false, true},
        {1, 1, -1, 0, 0, false, true},
        {1, 1, selected, 1, 0, false, true},
        {1, 1, selected, 0, 1, false, true},
    };
    for (auto tool : {ViewportToolAction::CameraZoom, ViewportToolAction::CameraPan}) {
        RECT client{};
        GetClientRect(f.window, &client);
        const int buttonX = client.right - (tool == ViewportToolAction::CameraZoom ? 48 : 18);
        const int buttonY = app.ViewportRect().top - 12;
        for (const auto& c : cases) {
            app.ViewportInputActive() = c.viewport;
            app.CameraParentModel() = c.parent;
            app.state.followCameraEnabled = c.follow;
            app.PlaybackActive() = c.playing;
            app.CameraMode() = c.cameraMode;
            app.SelectGlobalTimelineTrack(GlobalTimelineTrack::Light);
            app.WindowLayoutReady() = app.state.viewDirty = 0;
            app.state.separateWindowMouseSeen = app.state.ignoreMouseMovesOverViewControls = 0;
            app.state.mouseJumped = 1;
            app.MouseX() = buttonX;
            app.MouseY() = buttonY;
            app.PreviousMouseX() = center.x + 14;
            app.PreviousMouseY() = center.y + 22;
            app.ViewToolDragOperation() = ViewportToolAction::None;
            app.LeftMouseButtonState() = 1;
            const int cursorCount = ShowCursor(TRUE) - 1;
            ShowCursor(FALSE);
            mds::ConsumeFrameInput(&app);
            Check(app.ViewToolDragOperation() == (c.beginDrag ? tool : ViewportToolAction::None) &&
                      app.MouseX() == (c.beginDrag ? center.x : buttonX) &&
                      app.MouseY() == (c.beginDrag ? center.y : buttonY) &&
                      app.PreviousMouseX() == center.x + (c.beginDrag ? 0 : 14) &&
                      app.PreviousMouseY() == center.y + (c.beginDrag ? 0 : 22),
                  "only a camera tool that begins dragging centers the mouse");
            Check(app.state.separateWindowMouseSeen == (c.beginDrag ? 1 : 0) &&
                      app.state.ignoreMouseMovesOverViewControls == (c.beginDrag ? 1 : 0) && app.state.mouseJumped == (c.beginDrag ? 0 : 1),
                  "starting a camera drag sets the cursor warp and mouse move flags");
            Check(app.state.viewDirty == (c.refresh ? 1 : 0) && app.WindowLayoutReady() == (c.refresh ? 1 : 0),
                  "pressing a camera tool on the followed model refreshes the selection");
            Check(app.GlobalTrackSelected(c.cameraMode ? GlobalTimelineTrack::Camera : GlobalTimelineTrack::Light),
                  "a camera tool selects the camera track only in camera mode");
            int count = ShowCursor(TRUE) - 1;
            ShowCursor(FALSE);
            Check(c.beginDrag ? count < 0 : count == cursorCount, "only a camera drag hides the cursor");
            while (count < cursorCount)
                count = ShowCursor(TRUE);
            if (c.refresh) {
                app.LeftMouseButtonState() = 2;
                mds::ConsumeFrameInput(&app);
                Check(app.state.viewDirty == 0 && app.WindowLayoutReady() == 1,
                      "releasing the followed model clears its selection refresh");
            }
        }
    }
}

void TestViewportZoom() {
    Fixture f;
    auto& app = *f.app;
    app.ViewportRect() = {10, 40, 800, 180};
    app.ViewToolDragOperation() = mds::ViewportToolAction::CameraZoom;
    app.LeftMouseButtonState() = 3;
    app.ViewportInputActive() = 1;
    auto drag = [&](int dy) {
        app.PreviousMouseY() = 50;
        app.MouseY() = 50 + dy;
        mds::ConsumeFrameInput(&app);
    };

    struct ZoomCase {
        int cameraMode, parent, shift, ctrl;
        float positionZ, distance;
    };
    const ZoomCase cases[] = {
        {1, 0, 0, 0, 22.0f, 40.0f}, {1, 0, 3, 0, 4.0f, 40.0f},
        {3, 0, 0, 3, 23.8f, 40.0f}, {1, 0, 3, 3, 4.0f, 40.0f},
        {1, -1, 0, 0, 24.0f, 38.0f}, {1, -1, 3, 0, 24.0f, 20.0f},
        {1, -1, 0, 3, 24.0f, 38.0f}, {0, 0, 3, 0, 24.0f, 20.0f},
        {2, 0, 0, 3, 24.0f, 38.0f}, {1, 0, 1, 1, 22.0f, 40.0f},
    };
    for (const auto& c : cases) {
        app.CameraMode() = static_cast<unsigned char>(c.cameraMode);
        app.CameraParentModel() = c.parent;
        app.ShiftModifierState() = c.shift;
        app.CtrlModifierState() = c.ctrl;
        app.CameraPositionZ() = 24;
        app.CameraDistance() = 40;
        drag(20);
        Check(app.CameraPositionZ() == c.positionZ && app.CameraDistance() == c.distance,
              "zoom writes the camera parameter at the rate selected by the held modifiers");
    }

    app.CameraMode() = 1;
    app.CameraParentModel() = -1;
    app.ShiftModifierState() = app.CtrlModifierState() = 0;
    app.CameraDistance() = 40;
    app.ViewportInputActive() = 0;
    app.LeftMouseButtonState() = 0;
    drag(-20);
    Check(app.CameraDistance() == 42 && TextIs(f.window, mds::panel::kReadoutDistEdit, "-42.00"),
          "the active zoom tool continues updating the distance and readout until release ends it");
    app.ViewportInputActive() = 1;
    app.LeftMouseButtonState() = 3;
    app.CameraDistance() = 1.0f;
    drag(10);
#if defined(_M_X64)
    Check(app.CameraDistance() == 0.0f, "x64 zoom rounds the scaled delta before subtracting");
#else
    Check(app.CameraDistance() == -0x1p-26f, "x86 zoom retains the scaled delta through subtraction");
#endif
    app.MouseX() = 321;
    for (bool detached : {false, true}) {
        app.FloatingWindow() = detached ? f.window : nullptr;
        const auto wndProc = detached ? mds::MicWndProc : mds::MainWndProc;
        app.CameraDistance() = 40;
        app.state.mouseJumped = app.state.separateWindowMouseSeen = 0;
        cursorWindow = nullptr;
        drag(131);
        Check(cursorWindow == f.window && requestedCursor.x == 321 && requestedCursor.y == 110 &&
                  app.MouseY() == 110 && app.PreviousMouseY() == 110 && app.CameraDistance() == 40 &&
                  app.state.ignoreMouseMovesBelowViewport == 1 && app.state.separateWindowMouseSeen == 0,
              "zoom recenters vertically and arms the vertical mouse filter");
        wndProc(f.window, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(321, 181));
        Check(app.MouseY() == 110 && app.PreviousMouseY() == 110 && app.state.ignoreMouseMovesBelowViewport == 1 &&
                  app.state.mouseJumped == 0,
              "a queued move below the viewport leaves the recentered sample intact");
        wndProc(f.window, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(321, 180));
        mds::ConsumeFrameInput(&app);
        Check(app.MouseY() == 180 && app.PreviousMouseY() == 110 && app.state.ignoreMouseMovesBelowViewport == 0 &&
                  app.state.mouseJumped == 0 && app.CameraDistance() == 33,
              "a move on the bottom edge clears the filter and zooms from the center");
    }
    app.FloatingWindow() = nullptr;
    app.CameraDistance() = 40;
    app.state.mouseJumped = 1;
    cursorWindow = nullptr;
    drag(-60);
    Check(cursorWindow == nullptr && app.CameraDistance() == 46,
          "a previously detected cursor jump suppresses recentering");

    app.CameraParentModel() = 0;
    app.CameraPositionZ() = 24;
    app.CameraDistance() = 40;
    app.ShiftModifierState() = app.CtrlModifierState() = 3;
    app.AviStream() = &f;
    app.AviFrameWidth() = 320;
    app.AviFrameHeight() = 240;
    app.AviScale() = 1;
    app.PictureBackgroundTexture() = reinterpret_cast<IDirect3DTexture9*>(&f);
    app.PictureWidth() = 100;
    app.PictureHeight() = 50;
    app.PictureScale() = 2;
    f.renderer->viewScale = 0.5f;
    drag(3);
    Check(app.AviScale() == 0.97f && app.AviOffsetX() == 4 && app.AviOffsetY() == 3 &&
              app.PictureScale() == 2 && app.CameraPositionZ() == 24 && app.CameraDistance() == 40,
          "Shift with an AVI stream zooms the video first even when Ctrl and a picture are present");
    app.AviStream() = nullptr;
    drag(10);
    Check(app.PictureScale() == 1.5f && app.PictureOffsetX() == 25 && app.PictureOffsetY() == 12 &&
              app.CameraPositionZ() == 24 && app.CameraDistance() == 40,
          "Ctrl with a picture texture zooms the picture around its center");
    app.PictureBackgroundTexture() = nullptr;
}

void TestViewportBackgroundPan() {
    Fixture f;
    auto& app = *f.app;
    app.ViewportRect() = {10, 40, 800, 180};
    app.ViewToolDragOperation() = mds::ViewportToolAction::CameraPan;
    app.ViewportInputActive() = 1;
    app.LeftMouseButtonState() = 3;
    app.CameraMode() = 1;
    app.CameraPositionX() = 12;
    app.CameraPositionY() = 8;
    app.ViewOffsetX() = 4;
    app.ViewOffsetY() = 2;
    app.AviStream() = &f;
    app.PictureBackgroundTexture() = reinterpret_cast<IDirect3DTexture9*>(&f);
    app.AviScale() = 2;
    app.PictureScale() = 3;
    app.AviOffsetX() = app.PictureOffsetX() = 7;
    app.AviOffsetY() = app.PictureOffsetY() = 9;
    f.renderer->viewScale = 0.25f;
    aviRefreshes = pictureRefreshes = 0;
    auto drag = [&](int dx, int dy) {
        app.PreviousMouseX() = 200;
        app.PreviousMouseY() = 100;
        app.MouseX() = 200 + dx;
        app.MouseY() = 100 + dy;
        mds::ConsumeFrameInput(&app);
    };

    app.ShiftModifierState() = app.CtrlModifierState() = 3;
    app.AviBackgroundEnabled() = 2;
    app.PictureBackgroundEnabled() = 1;
    drag(10, -4);
    Check(app.AviOffsetX() == 57 && app.AviOffsetY() == -11 &&
              app.PictureOffsetX() == 7 && app.PictureOffsetY() == 9 &&
              aviRefreshes == 0 && pictureRefreshes == 0 &&
              TextIs(f.window, mds::panel::kReadoutPosXEdit, "12.00"),
          "Shift and Ctrl pan the loaded AVI first and update the readout even with the overlay hidden");
    app.AviBackgroundEnabled() = 1;
    drag(-2, 3);
    Check(app.AviOffsetX() == 47 && app.AviOffsetY() == 4 && aviRefreshes == 1,
          "dragging a visible AVI accumulates both offsets and refreshes the overlay");

    app.ShiftModifierState() = 1;
    app.PictureBackgroundEnabled() = 2;
    drag(-3, 7);
    Check(app.PictureOffsetX() == 4 && app.PictureOffsetY() == 17 &&
              aviRefreshes == 1 && pictureRefreshes == 1,
          "held Ctrl pans the picture at view scale and truncates the signed deltas before adding");
    app.ShiftModifierState() = 3;
    app.AviStream() = nullptr;
    app.CameraMode() = 0;
    app.CameraParentModel() = app.SelectedModelSlot();
    app.state.followCameraEnabled = 1;
    app.ViewportInputActive() = 0;
    app.LeftMouseButtonState() = 0;
    app.PictureBackgroundEnabled() = 0;
    f.renderer->viewScale = 0.7f;
    drag(10, -10);
#if defined(_M_X64)
    constexpr int offset = 35;
#else
    constexpr int offset = 34;
#endif
    Check(app.PictureOffsetX() == 4 + offset && app.PictureOffsetY() == 17 - offset &&
              app.AviOffsetX() == 47 && app.AviOffsetY() == 4 && pictureRefreshes == 1,
          "the active pan tool still moves a hidden picture when Shift has no AVI stream");
    Check(app.ViewOffsetX() == 4 && app.ViewOffsetY() == 2 && !app.state.viewDirty &&
              app.CameraPositionX() == 12 && app.CameraPositionY() == 8 &&
              app.AviScale() == 2 && app.PictureScale() == 3,
          "background pan preserves the camera, model view and both background scales");

    app.PictureBackgroundTexture() = nullptr;
    app.ViewportInputActive() = 1;
    app.LeftMouseButtonState() = 3;
    app.ShiftModifierState() = app.CtrlModifierState() = 0;
    drag(20, -20);
    Check(app.ViewOffsetX() == 3 && app.ViewOffsetY() == 1,
          "ordinary pan still moves the model view after background dragging");
}

void TestFreeCameraPan() {
    Fixture f;
    auto& app = *f.app;
    app.ViewportRect() = {10, 40, 800, 180};
    app.ViewportInputActive() = 1;
    app.CameraMode() = 1;
    app.CameraParentModel() = -1;
    app.PreviousMouseX() = 200;
    app.PreviousMouseY() = 100;
    struct PanCase {
        int shift, ctrl;
        float toolTravel, middleTravel;
    };
    const PanCase cases[] = {
        {0, 0, 1.0f, 0.5f}, {3, 0, 10.0f, 5.0f}, {0, 3, 0.1f, 0.05f},
        {3, 3, 10.0f, 5.0f}, {1, 1, 1.0f, 0.5f},
    };
    for (bool middleButton : {false, true}) {
        app.ViewToolDragOperation() = middleButton ? mds::ViewportToolAction::None : mds::ViewportToolAction::CameraPan;
        app.MiddleMouseButtonState() = middleButton ? 3 : 0;
        app.LeftMouseButtonState() = middleButton ? 0 : 3;
        app.CameraPitch() = app.CameraYaw() = app.CameraRoll() = 0;
        app.MouseX() = 210;
        app.MouseY() = 80;
        for (const auto& c : cases) {
            app.ShiftModifierState() = c.shift;
            app.CtrlModifierState() = c.ctrl;
            app.CameraPositionX() = app.CameraPositionY() = 0;
            app.CameraPositionZ() = -12;
            mds::ConsumeFrameInput(&app);
            const float travel = middleButton ? c.middleTravel : c.toolTravel;
            Check(PositionNear(app.CameraPosition(), -travel, -2 * travel, -12),
                  "free camera pan uses the tool or middle-button rate and gives held Shift priority");
        }

        app.ShiftModifierState() = app.CtrlModifierState() = 0;
        app.CameraPitch() = 0.5f;
        app.CameraYaw() = 1.0f;
        app.CameraRoll() = -0.8f;
        app.CameraPositionX() = 1.25f;
        app.CameraPositionY() = -0.5f;
        app.CameraPositionZ() = 3.0f;
        app.MouseX() = 213;
        app.MouseY() = 93;
        mds::ConsumeFrameInput(&app);
        // Original multiply/add sequence replayed with the native D3DX rotation matrix.
#if defined(_M_X64)
        constexpr std::uint32_t toolBits[] = {0x3eeb0046, 0xbfdf89d1, 0x4041cfbc};
        constexpr std::uint32_t middleBits[] = {0x3f5ac012, 0xbf8fc4e8, 0x4040e7de};
#else
        constexpr std::uint32_t toolBits[] = {0x3eeb0044, 0xbfdf89d1, 0x4041cfbc};
        constexpr std::uint32_t middleBits[] = {0x3f5ac011, 0xbf8fc4e9, 0x4040e7de};
#endif
        Check(std::memcmp(app.CameraPosition(), middleButton ? middleBits : toolBits, sizeof toolBits) == 0,
              "rotated free camera pan writes all three coordinates with native rounding");
    }
}

void TestParentedCameraPan() {
    Fixture f;
    auto& app = *f.app;
    app.ViewportRect() = {10, 40, 800, 180};
    app.ViewportInputActive() = 1;
    app.CameraMode() = 1;
    app.CameraParentModel() = 0;
    app.CameraPitch() = 0.5f;
    app.CameraYaw() = 1.0f;
    app.CameraRoll() = -0.8f;

    struct PanCase {
        float z, fov;
        int shift, ctrl;
        float horizontalTravel;
    };
    const PanCase cases[] = {
        {-20, 30, 0, 0, 0.12f},
        {0, 30, 0, 0, 0.06f},
        {-0.3f, 30, 0, 0, 0.06f},
        {std::nextafter(0.3f, 1.0f), 30, 0, 0, 0.006f},
        {-0.5f, 60, 3, 3, 0.12f},
        {1, 30, 1, 3, 0.0006f},
        {1.5f, 30, 3, 0, 0.09f},
    };
    for (bool middleButton : {false, true}) {
        app.ViewToolDragOperation() = middleButton ? mds::ViewportToolAction::None : mds::ViewportToolAction::CameraPan;
        app.LeftMouseButtonState() = middleButton ? 0 : 3;
        app.MiddleMouseButtonState() = middleButton ? 3 : 0;
        for (const auto& c : cases) {
            app.CameraPositionX() = app.CameraPositionY() = 0;
            app.CameraPositionZ() = c.z;
            app.CameraFov() = c.fov;
            app.ShiftModifierState() = c.shift;
            app.CtrlModifierState() = c.ctrl;
            app.PreviousMouseX() = 200;
            app.PreviousMouseY() = 100;
            app.MouseX() = 210;
            app.MouseY() = 95;
            mds::ConsumeFrameInput(&app);
            Check(std::fabs(app.CameraPositionX() + c.horizontalTravel) < 1e-7f &&
                      std::fabs(app.CameraPositionY() + c.horizontalTravel * 0.5f) < 1e-7f &&
                      app.CameraPositionZ() == c.z,
                  "parented pan moves X and Y in screen axes at the depth-, FOV- and modifier-dependent rate");
            if (c.z == -20) {
#if defined(_M_X64)
                constexpr float travel = 0x1.eb851cp-4f;
#else
                constexpr float travel = 0x1.eb851ep-4f;
#endif
                Check(app.CameraPositionX() == -travel && app.CameraPositionY() == -travel / 2 &&
                          TextIs(f.window, mds::panel::kReadoutPosXEdit, "-0.12"),
                      "the viewport tool and middle button use the native rounding and refresh the position readout");
            }
        }
    }

    app.ViewToolDragOperation() = mds::ViewportToolAction::CameraPan;
    app.MiddleMouseButtonState() = 0;
    app.CameraPositionX() = 3;
    app.CameraPositionY() = 4;
    app.MouseX() = 805;
    app.MouseY() = 190;
    cursorWindow = nullptr;
    mds::ConsumeFrameInput(&app);
    Check(cursorWindow == f.window && requestedCursor.x == 405 && requestedCursor.y == 110 &&
              app.PreviousMouseX() == 405 && app.PreviousMouseY() == 110 &&
              app.state.ignoreMouseMovesBelowViewport && app.state.ignoreMouseMovesOutsideViewportWidth &&
              app.CameraPositionX() == 3 && app.CameraPositionY() == 4,
          "crossing both viewport edges recenters before computing the parented pan delta");
}

int ExchangeCursorDisplayCount(int target) {
    int count = ShowCursor(TRUE);
    const int previous = count - 1;
    while (count > target)
        count = ShowCursor(FALSE);
    while (count < target)
        count = ShowCursor(TRUE);
    return previous;
}

void TestBoneToolAvailability() {
    Fixture f;
    auto& app = *f.app;
    using Rows = mds::BoneAxisRows;
    using Edit = mds::ViewportEditMode;
    using Type = mdl::BoneType;
    using Tool = mds::ViewportToolAction;
    const HWND rotate = Child(f.window, mds::panel::kBoneRotateRadio, "BUTTON", BS_CHECKBOX);
    const HWND move = Child(f.window, mds::panel::kBoneMoveRadio, "BUTTON", BS_CHECKBOX);
    app.ViewportRect() = {100, 50, 800, 600};
    f.renderer->viewScale = 1;
    app.ViewportInputActive() = 1;
    f.selected[2] = 1;
    const auto expect = [&](Rows rows, bool rotation, bool movement) {
        mds::UpdateBoneTools(&app);
        Check(app.state.boneAxisRows == rows && !!IsWindowEnabled(rotate) == rotation &&
                  !!IsWindowEnabled(move) == movement,
              "selection updates both bone tool controls");
        app.MouseX() = 690;
        app.MouseY() = 535;
        mds::ConsumeFrameInput(&app);
        Check(app.ViewportToolOperation() == (rotation ? Tool::AxisRotateX : Tool::None),
              "upper row uses rotation availability");
        app.MouseY() = 575;
        mds::ConsumeFrameInput(&app);
        Check(app.ViewportToolOperation() == (movement ? Tool::AxisMoveX : Tool::None),
              "lower row uses movement availability");
    };
    for (const auto type :
         {Type::RotateMove, Type::UnderIk, Type::RotateGrant, Type::Effector, Type::FixedAxis}) {
        f.bones[2].type = type;
        app.EditMode() = Edit::Move;
        SendMessageA(move, BM_SETCHECK, BST_CHECKED, 0);
        expect(Rows::Rotation, true, false);
        Check(app.EditMode() == Edit::Rotate && SendMessageA(move, BM_GETCHECK, 0, 0) == 0 &&
                  SendMessageA(rotate, BM_GETCHECK, 0, 0) == BST_CHECKED,
              "rotation-only bone changes move mode and checkmarks together");
        f.selected[0] = 1;
        expect(Rows::Disabled, false, false);
        f.selected[0] = 0;
    }
    for (const auto type : {Type::Move, Type::Ik}) {
        f.bones[2].type = type;
        f.selected = {0, 0, 1};
        expect(Rows::Both, true, true);
        f.selected = {1, 0, 1};
        expect(Rows::Disabled, false, false);
        f.bones[1].type = Type::Ik;
        f.selected[1] = 1;
        expect(Rows::Both, true, true);
    }
    app.PlaybackActive() = 1;
    expect(Rows::Disabled, false, false);
    app.PlaybackActive() = 0;
    app.FrameCopyOrPhysicsDialog() = f.window;
    mds::UpdateBoneTools(&app);
    Check(app.state.boneAxisRows == Rows::Both && !IsWindowEnabled(rotate) &&
              !IsWindowEnabled(move),
          "physics axes do not change the model panel controls");
    app.FrameCopyOrPhysicsDialog() = nullptr;
    f.model->selectedBone = -1;
    expect(Rows::Disabled, false, false);
    app.CameraMode() = 1;
    app.state.boneAxisRows = Rows::Rotation;
    mds::UpdateBoneTools(&app);
    Check(app.state.boneAxisRows == Rows::Rotation, "camera input leaves bone controls alone");
}

void TestCameraAndAccessoryDrag() {
    Fixture f;
    auto& app = *f.app;
    using Space = mds::ViewportCoordinates;
    using Drag = mds::ViewportDragMode;
    mdl::AccessoryRecord accessory{};
    app.AccessorySlot(3) = &accessory;
    app.state.selectedAccessorySlot = 3;
    app.CameraMode() = 1;
    app.ViewportRect() = {100, 50, 800, 600};
    app.EditMode() = mds::ViewportEditMode::None;
    app.ViewportInputActive() = 1;
    f.renderer->viewScale = 1;
    for (int id = mds::panel::kAccPosXEdit; id <= mds::panel::kAccRotZEdit; ++id)
        Child(f.window, id);

    const auto event = [&](int x, int y, int button, int modifier = 0) {
        app.MouseX() = x;
        app.MouseY() = y;
        app.LeftMouseButtonState() = button;
        app.ShiftModifierState() = modifier == VK_SHIFT ? 3 : 0;
        app.CtrlModifierState() = modifier == VK_CONTROL ? 3 : 0;
        mds::ConsumeFrameInput(&app);
        mds::UpdateViewportDrag(&app);
        app.PreviousMouseX() = app.MouseX();
        app.PreviousMouseY() = app.MouseY();
    };
    const int previous = ExchangeCursorDisplayCount(0);
    for (auto space : {Space::World, Space::Accessory}) {
        const bool attached = space == Space::Accessory;
        app.state.coordinateSystem = space;
        for (int axis = 0; axis < 3; ++axis) {
            constexpr int centers[] = {690, 730, 770};
            for (bool rotate : {false, true}) {
                const int x = centers[axis], y = rotate ? 535 : 575;
                const auto first = rotate ? Drag::AngleAdjustX : Drag::CameraAdjustX;
                float& camera = rotate ? app.CameraRotation()[axis] : app.CameraPosition()[axis];
                float& object = rotate ? accessory.rotation[axis] : accessory.position[axis];
                camera = object = 0;
                app.SelectGlobalTimelineTrack(mds::GlobalTimelineTrack::Light);
                accessory.rowSelected = 0;
                event(x, y, 1);
                Check(int(app.InteractionDragMode()) == int(first) + axis &&
                          (accessory.rowSelected != 0) == attached &&
                          (app.GlobalTrackSelected(mds::GlobalTimelineTrack::Camera) != 0) ==
                              !attached,
                      "axis press selects the active camera or accessory track");
                const float sign = attached && !rotate ? -1.0f : 1.0f;
                const float& value = attached ? object : camera;
                event(450, 335, 3);
                Check(std::fabs(value - sign * (rotate ? 0.2f : 0.5f)) < 1e-6f, "axis drag");
                event(450, 332, 3, VK_SHIFT);
                Check(std::fabs(value - sign * (rotate ? -0.4f : -1.0f)) < 1e-6f, "coarse drag");
                event(450, 342, 3, VK_CONTROL);
                event(450, 347, 2);
                Check(std::fabs(value - sign * (rotate ? -0.38f : -0.95f)) < 1e-6f &&
                          (attached ? camera : object) == 0 &&
                          app.InteractionDragMode() == Drag::None && requestedCursor.x == x &&
                          requestedCursor.y == y,
                      "fine drag and release affect only the active target");
                if (attached) {
                    const int id = rotate ? mds::panel::kAccRotXEdit : mds::panel::kAccPosXEdit;
                    Check(TextIs(f.window, id + axis, rotate ? "-21.7724" : "0.9500"),
                          "accessory readout uses degrees and four decimals");
                }
            }
        }
    }
    ExchangeCursorDisplayCount(previous);
    app.AccessorySlot(3) = nullptr;

    // A free camera's local axes follow the view. With a parent the same
    // gesture edits the stored offset along the parent's axes.
    app.CameraPitch() = 0.5f;
    app.CameraYaw() = 1.0f;
    app.CameraRoll() = -0.8f;
    D3DXMATRIX view, pitch, roll;
    D3DXMatrixRotationY(&view, app.CameraYaw());
    D3DXMatrixRotationX(&pitch, app.CameraPitch());
    D3DXMatrixRotationZ(&roll, app.CameraRoll());
    D3DXMatrixMultiply(&view, &view, &pitch);
    D3DXMatrixMultiply(&view, &view, &roll);
    app.PreviousMouseY() = 300;
    app.MouseY() = 320;
    for (int parent : {-1, 7}) {
        app.CameraParentModel() = parent;
        for (auto space : {Space::Local, Space::World}) {
            app.state.coordinateSystem = space;
            for (int axis = 0; axis < 3; ++axis) {
                app.CameraPositionX() = 2;
                app.CameraPositionY() = -5;
                app.CameraPositionZ() = 3;
                mds::ModeCameraAdjust(&app, axis);
                D3DXVECTOR3 step(app.CameraPositionX() - 2, app.CameraPositionY() + 5,
                                 app.CameraPositionZ() - 3);
                if (parent < 0 && space == Space::Local)
                    D3DXVec3TransformNormal(&step, &step, &view);
                float unit[3]{};
                unit[axis] = 1;
                Check(PositionNear(unit, step.x, step.y, step.z),
                      "rotated camera translation in local, world and parent coordinates");
            }
        }
    }
}

void TestViewportBoneDrag() {
    Fixture f;
    auto& app = *f.app;
    using Drag = mds::ViewportDragMode;
    using Edit = mds::ViewportEditMode;
    app.ViewportRect() = {100, 50, 800, 600};
    app.EditMode() = Edit::Bone;
    app.state.coordinateSystem = mds::ViewportCoordinates::World;
    f.renderer->viewScale = 1;
    for (auto& b : f.bones) {
        b.type = mdl::BoneType::Move;
        b.flags = mdl::kBoneFlagVisible;
        b.matWorld[0] = b.matWorld[5] = b.matWorld[10] = b.matWorld[15] = 1;
    }
    auto event = [&](int x, int y, int button) {
        app.MouseX() = x;
        app.MouseY() = y;
        app.LeftMouseButtonState() = button;
        mds::ConsumeFrameInput(&app);
        mds::UpdateViewportDrag(&app);
        mds::UpdateBoneTools(&app);
        app.PreviousMouseX() = app.MouseX();
        app.PreviousMouseY() = app.MouseY();
    };

    f.bones[1].screenX = 800;
    f.bones[1].screenY = 140;
    app.ViewportInputActive() = 2;
    event(800, 140, 1);
    Check(f.model->selectedBone == 2, "inactive view rejects clicks");
    app.ViewportInputActive() = 1;
    event(800, 140, 1);
    Check(f.model->selectedBone == 1 && f.selected[1], "right edge remains pickable");
    event(800, 140, 2);
    app.EditMode() = Edit::BoneBox;
    f.bones[2].screenX = 740;
    f.bones[2].screenY = 135;
    f.bones[2].type = mdl::BoneType::Ik;
    event(810, 150, 1);
    event(730, 130, 3);
    Check(f.selected[1] && f.selected[2] && app.BoneBoxSelectionActive(),
          "reverse box updates both roots before release");
    event(730, 130, 2);
    Check(f.model->selectedBone == 1 && !app.BoneBoxSelectionActive(),
          "box release preserves the selected pivot");

    const int previous = ExchangeCursorDisplayCount(0);
    event(690, 575, 1);
    Check(app.InteractionDragMode() == Drag::AxisMoveX && f.Undo().recordCount == 2 &&
              app.MouseX() == 450 && app.MouseY() == 325,
          "axis press captures two poses before centering");
    const int undo = f.model->UndoCursor();
    app.ViewportInputActive() = 0;
    event(450, 580, 3);
    Check(f.bones[1].trans[0] == 11 && f.bones[2].trans[0] == 12,
          "inactive view consumes no pose delta");
    app.ViewportInputActive() = 1;
    cursorWindow = nullptr;
    event(451, 610, 3);
    Check(f.bones[1].trans[0] == 9.5f && f.bones[2].trans[0] == 10.5f && cursorWindow == f.window &&
              requestedCursor.x == 450 && requestedCursor.y == 325 &&
              app.state.ignoreMouseMovesBelowViewport,
          "last vertical delta precedes recentering in the same frame");
    event(450, 315, 3);
    Check(f.bones[1].trans[0] == 10 && f.bones[2].trans[0] == 11,
          "movement resumes from the center without a jump");
    cursorWindow = nullptr;
    event(450, 315, 2);
    ExchangeCursorDisplayCount(previous);
    Check(app.InteractionDragMode() == Drag::None && cursorWindow == f.window &&
              requestedCursor.x == 690 && requestedCursor.y == 575 && f.model->UndoCursor() == undo,
          "axis release returns to the button with one undo record");
    std::int32_t frame = 0;
    mds::UndoModelEdit(f.model.get(), frame);
    Check(f.bones[1].trans[0] == 11 && f.bones[2].trans[0] == 12 && f.edited[1] == 3 &&
              f.edited[2] == 4,
          "undo restores the original root poses and edit flags");
    mds::RedoModelEdit(f.model.get(), frame);
    Check(f.bones[1].trans[0] == 10 && f.bones[2].trans[0] == 11 && f.edited[1] && f.edited[2],
          "redo restores the final root poses");
}

void TestPhysicsAxisDrags() {
    Fixture f;
    auto& app = *f.app;
    using Drag = mds::ViewportDragMode;
    auto& body = app.PhysicsEditor().bodies.emplace_back();
    auto& joint = app.PhysicsEditor().joints.emplace_back();
    app.FrameCopyOrPhysicsDialog() = f.window;
    for (int id : {709, 713, 717, 746, 754})
        Child(f.window, id);
    app.PreviousMouseY() = 10;
    const auto drag = [&](Drag mode) {
        app.InteractionDragMode() = mode;
        mds::BoneEditModes(&app);
    };
    drag(Drag::AxisMoveY);
    drag(Drag::AxisRotateZ);
    Check(body.position[1] == .5f && TextIs(f.window, 713, "0.50") &&
              NumberNear(f.window, 717, 5.73f),
          "body drags update position and degree readouts");
    app.ShiftModifierState() = 3;
    app.MouseY() = 20;
    drag(Drag::AxisMoveX);
    Check(body.size[0] == .1f && TextIs(f.window, 709, "0.10"), "shift drag clamps the body size");
    app.state.physicsEditorJointPage = 1;
    drag(Drag::AxisMoveZ);
    drag(Drag::AxisRotateX);
    Check(joint.position[2] == -.5f && TextIs(f.window, 746, "-0.5000") &&
              NumberNear(f.window, 754, -5.73f),
          "joint positions keep four decimals even with Shift");
    Check(f.bones[2].trans[0] == 12 && f.edited[2] == 4, "physics drags preserve bone poses");
    app.FrameCopyOrPhysicsDialog() = nullptr;
}

void TestBoneHandleRelease() {
    Fixture f;
    auto& app = *f.app;
    using Drag = mds::ViewportDragMode;
    app.ViewportInputActive() = 1;
    app.LeftMouseButtonState() = 2;
    for (Drag mode : {Drag::ViewAxisRotateX, Drag::ViewAxisRotateY, Drag::ViewAxisRotateZ,
                      Drag::BoneMoveHorizontal, Drag::BoneMoveVertical, Drag::BoneMoveScreenPlane}) {
        for (int start : {-2, 0}) {
            app.InteractionDragMode() = mode;
            app.EditMode() = mds::ViewportEditMode::ToolDrag;
            cursorWindow = nullptr;
            const int previous = ExchangeCursorDisplayCount(start);
            mds::ConsumeFrameInput(&app);
            const int result = ExchangeCursorDisplayCount(previous);
            Check(result == (start == -2 ? 0 : 1),
                  "bone handle release restores the cursor display count");
            Check(cursorWindow == nullptr && app.InteractionDragMode() == Drag::None,
                  "bone handle release ends the drag at the current cursor position");
        }
    }
}

void TestCameraToolRelease() {
    Fixture f;
    auto& app = *f.app;
    using mds::ViewportToolAction;
    SetWindowPos(f.window, nullptr, 16, 20, 310, 230, SWP_NOACTIVATE | SWP_NOZORDER);
    HWND floating = CreateWindowExA(0, "STATIC", "", WS_POPUP, 41, 47, 220, 180,
                                    nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    if (!floating)
        std::abort();
    app.ViewportRect() = {7, 60, 192, 170};
    app.LeftMouseButtonState() = 2;
    for (HWND window : {f.window, floating}) {
        app.FloatingWindow() = window == floating ? floating : nullptr;
        RECT client{};
        GetClientRect(window, &client);
        for (auto tool : {ViewportToolAction::CameraZoom, ViewportToolAction::CameraPan}) {
            const int initialCount = ShowCursor(FALSE) + 1;
            int count = initialCount - 1;
            while (count >= 0)
                count = ShowCursor(FALSE);
            cursorWindow = nullptr;
            app.ViewToolDragOperation() = tool;
            app.MouseX() = 83;
            app.MouseY() = 91;
            app.PreviousMouseX() = 24;
            app.PreviousMouseY() = 35;
            app.state.separateWindowMouseSeen = 0;
            app.ViewportInputActive() = 2;
            mds::ConsumeFrameInput(&app);
            Check(cursorWindow == nullptr && app.ViewToolDragOperation() == tool && app.state.separateWindowMouseSeen == 0 &&
                      app.PreviousMouseX() == 24 && app.PreviousMouseY() == 35,
                  "an inactive viewport leaves the camera drag pending on release");

            app.ViewportInputActive() = 3;
            mds::ConsumeFrameInput(&app);
            const LONG expectedX = client.right - (tool == ViewportToolAction::CameraZoom ? 50 : 17);
            Check(cursorWindow == window && requestedCursor.x == expectedX && requestedCursor.y == 48,
                  "release returns the cursor to the camera tool in its own viewport window");
            Check(app.ViewToolDragOperation() == ViewportToolAction::None &&
                      app.state.separateWindowMouseSeen == 1 && app.MouseX() == 83 && app.MouseY() == 91 &&
                      app.PreviousMouseX() == 83 && app.PreviousMouseY() == 91,
                  "release copies the sampled mouse position to the previous frame and ends the drag");
            count = ShowCursor(FALSE);
            Check(count == -1, "release shows the hidden cursor");
            while (count < initialCount)
                count = ShowCursor(TRUE);
            while (count > initialCount)
                count = ShowCursor(FALSE);
        }
    }
    app.FloatingWindow() = nullptr;
    DestroyWindow(floating);
}

void TestNumpadViewPresets() {
    Fixture f;
    auto& app = *f.app;
    app.ViewportInputActive() = 1;
    mdl::CameraKey camera{};
    camera.parentModel = app.SelectedModelSlot();
    camera.eye[2] = 17.0f;
    app.CameraKeys() = &camera;
    app.CameraParentModel() = camera.parentModel;
    app.CameraParentBone() = 0;
    const auto press = [&](int key) {
        app.state.numpadKeyState[key] = 1;
        mds::ConsumeKeyboardInput(&app, {f.window, true});
        app.state.numpadKeyState[key] = 0;
    };

    struct ExpectedView {
        int key;
        float pitch, yaw, targetHeight;
    };
    const ExpectedView views[] = {
        {2, 0.0f, 0.0f, 10.0f},     {4, 0.0f, 1.5708f, 10.0f},
        {6, 0.0f, -1.5708f, 10.0f}, {8, 0.0f, 3.141592f, 10.0f},
        {5, -1.5708f, 0.0f, 0.0f},  {0, 1.5708f, 0.0f, 0.0f},
        {1, 1.5708f, 0.0f, 0.0f},
    };
    for (const auto& view : views) {
        app.CameraMode() = 0;
        app.SelectGlobalTimelineTrack(mds::GlobalTimelineTrack::Light);
        app.state.followCameraEnabled = 3;
        app.CameraDistance() = 21.0f;
        app.ViewOffsetX() = 8.0f;
        app.CameraAttachmentTransformSuppressed() = 0;
        SetDlgItemTextA(f.window, mds::panel::kReadoutPosXEdit, "");
        press(view.key);
        Check(app.CameraDistance() == 21.0f && app.ViewOffsetX() == 8.0f &&
                  app.GlobalTrackSelected(mds::GlobalTimelineTrack::Light) &&
                  TextIs(f.window, mds::panel::kReadoutPosXEdit, "12.00"),
              "following the selected model preserves the numpad view and refreshes the readouts");

        app.state.followCameraEnabled = 2;
        if (view.key == 0)
            app.CameraAttachmentTransformSuppressed() = 1;
        press(view.key);
        Check(app.ViewOffsetX() == 0.0f &&
                  app.CameraAttachmentTransformSuppressed() == 0 &&
                  app.GlobalTrackSelected(mds::GlobalTimelineTrack::Light),
              "a clear follow bit allows the model preset or keyed camera reload");
        if (view.key == 0) {
            Check(app.CameraDistance() == camera.eye[2] && app.CameraPositionZ() == camera.eye[2],
                  "numpad 0 restores the keyed camera in model mode");
        } else {
            Check(app.CameraPitch() == view.pitch && app.CameraYaw() == view.yaw &&
                      app.CameraRoll() == 0.0f && app.ViewOffsetY() == view.targetHeight &&
                      app.CameraDistance() == (view.key == 1 ? -30.0f : -45.0f),
                  "the model preset applies its rotation, target height and distance");
        }

        app.CameraMode() = 1;
        app.state.followCameraEnabled = 3;
        app.CameraPitch() = app.CameraYaw() = app.CameraRoll() = 7.0f;
        press(view.key);
        Check(app.CameraPitch() == view.pitch && app.CameraYaw() == view.yaw &&
                  app.CameraRoll() == 0.0f && app.CameraDistance() == -45.0f &&
                  app.GlobalTrackSelected(mds::GlobalTimelineTrack::Camera),
              "camera mode applies the preset and selects its track while follow is enabled");
    }

    app.CameraMode() = 0;
    app.CameraParentModel() = app.SelectedModelSlot() - 1;
    for (int flag : {2, 3}) {
        app.state.followCameraEnabled = static_cast<unsigned char>(flag);
        app.CameraAttachmentTransformSuppressed() = 0;
        app.CameraDistance() = 21.0f;
        press(2);
        Check(app.CameraDistance() == -45.0f && app.CameraAttachmentTransformSuppressed() == (flag & 1),
              "a preset suppresses a different parent's transform only when follow is enabled");
    }

    app.CameraParentModel() = -1;
    app.state.numpadKeyState[0] = 1;
    press(1);
    app.state.numpadKeyState[0] = 0;
    Check(app.CameraParentModel() == camera.parentModel && app.CameraDistance() == camera.eye[2],
          "numpad 1 sees the followed parent restored by numpad 0 in the same input frame");

    app.CameraParentModel() = -1;
    app.CameraDistance() = 21.0f;
    app.CameraAttachmentTransformSuppressed() = 0;
    app.ViewportInputActive() = 2;
    press(1);
    Check(app.CameraDistance() == 21.0f, "a clear viewport input bit blocks numpad presets");
    app.ViewportInputActive() = 3;
    press(1);
    Check(app.CameraDistance() == -30.0f && app.CameraAttachmentTransformSuppressed() == 0,
          "an active viewport applies the close-up with no camera parent");
}

void TestMainWindowCameraWheel() {
    Fixture f;
    auto& app = *f.app;
    using mds::GlobalTimelineTrack;
    app.MouseX() = app.SidebarWidth() + 1;
    app.CameraParentModel() = app.SelectedModelSlot();
    app.CameraPositionZ() = 10.0f;
    app.CameraDistance() = 20.0f;
    app.SelectGlobalTimelineTrack(GlobalTimelineTrack::Light);
    mdl::AccessoryRecord accessory{};
    app.AccessorySlot(mdl::kAccessorySlotCount - 1) = &accessory;
    accessory.rowSelected = 1;
    const auto roll = [&] {
        mds::MainWndProc(f.window, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), 0);
    };

    app.state.followCameraEnabled = 3;
    roll();
    Check(app.CameraDistance() == 20.0f && app.CameraPositionZ() == 10.0f &&
              app.state.viewDirty && app.WindowLayoutReady() && app.state.cameraFollowWheelRefreshPending &&
              app.GlobalTrackSelected(GlobalTimelineTrack::Light) && accessory.rowSelected &&
              paints == 0,
          "following the selected model refreshes the view and preserves the timeline selection");

    app.WindowLayoutReady() = 0;
    mds::ConsumeFrameInput(&app);
    Check(!app.state.viewDirty && !app.state.cameraFollowWheelRefreshPending && app.WindowLayoutReady() &&
              app.CameraDistance() == 20.0f && app.GlobalTrackSelected(GlobalTimelineTrack::Light) && paints == 0,
          "an idle input frame restores the normal camera follow hint after a wheel message");
    app.state.viewDirty = 1;
    app.WindowLayoutReady() = 0;
    mds::ConsumeFrameInput(&app);
    Check(app.state.viewDirty && !app.WindowLayoutReady(),
          "the wheel refresh runs once");

    roll();
    app.ViewportInputActive() = 1;
    app.RightMouseButtonState() = 3;
    mds::ConsumeFrameInput(&app);
    Check(!app.state.viewDirty && !app.state.cameraFollowWheelRefreshPending,
          "wheel cleanup follows a right-button drag in the same frame");
    app.RightMouseButtonState() = 0;

    roll();
    const auto selected = app.SelectedModelSlot();
    app.SetSelectedModelSlot(selected - 1);
    app.WindowLayoutReady() = 0;
    mds::ConsumeFrameInput(&app);
    Check(!app.state.cameraFollowWheelRefreshPending && app.state.viewDirty && !app.WindowLayoutReady(),
          "switching models discards the pending wheel refresh without refreshing the new selection");
    app.SetSelectedModelSlot(selected);

    roll();
    app.LeftMouseButtonState() = 1;
    RECT client{};
    GetClientRect(f.window, &client);
    app.MouseX() = client.right - 50;
    app.MouseY() = app.ViewportRect().top - 12;
    mds::ConsumeFrameInput(&app);
    Check(!app.state.viewDirty && !app.state.cameraFollowWheelRefreshPending,
          "the pending wheel refresh runs after a camera tool press in the same frame");
    app.LeftMouseButtonState() = 0;

    app.state.followCameraEnabled = 2;
    roll();
    Check(app.CameraDistance() == 26.0f && app.CameraPositionZ() == 10.0f &&
              app.GlobalTrackSelected(GlobalTimelineTrack::Camera) &&
              !app.GlobalTrackSelected(GlobalTimelineTrack::Light) && !accessory.rowSelected &&
              paints == 1,
          "a clear follow bit allows a distance change and selects the camera track");

    app.CameraMode() = 1;
    app.SelectGlobalTimelineTrack(GlobalTimelineTrack::Light);
    accessory.rowSelected = 1;
    roll();
    Check(app.CameraPositionZ() == 16.0f && app.CameraDistance() == 26.0f &&
              app.GlobalTrackSelected(GlobalTimelineTrack::Camera) &&
              !app.GlobalTrackSelected(GlobalTimelineTrack::Light) && !accessory.rowSelected &&
              paints == 2,
          "changing the parented camera Z selects the camera track");
    roll();
    Check(app.CameraPositionZ() == 22.0f && paints == 2 &&
              TextIs(f.window, mds::panel::kReadoutPosZEdit, "-22.00"),
          "rolling again updates the readout without rebuilding the selected track");
}

void TestSeparateWindowWheel() {
    Fixture f;
    f.app->CameraMode() = 1;
    f.app->FloatingWindow() = f.window;
    f.app->CameraDistance() = -6.0f;
    mds::MicWndProc(f.window, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), 0);
#if defined(_M_X64)
    constexpr float expectedDistance = 0.0f;
#else
    constexpr float expectedDistance = 0x1.8p-24f;
#endif
    Check(f.app->CameraDistance() == expectedDistance,
          "separate window wheel rounds camera distance at native precision");

    mds::MicWndProc(f.window, WM_MOUSEWHEEL, MAKEWPARAM(0, -WHEEL_DELTA / 2), 0);
    Check(f.app->CameraDistance() == -3.0f &&
              TextIs(f.window, mds::panel::kReadoutDistEdit, "3.00"),
          "negative half-notch updates camera distance and its readout");
}

void TestAuxiliaryReset() {
    for (int axis = 0; axis < 3; ++axis) {
        Fixture f;
        f.selected[0] = f.selected[2] = 1;
        const float position[3] = {12, 23, 34};
        std::memcpy(f.bones[2].trans, position, sizeof position);
        mds::DispatchSeparateWindowCommand(f.app.get(), mds::panel::kResetPositionXButton + axis);
        Check(f.bones[2].trans[axis] == 0 && f.edited[2] == 1 && f.edited[0] == 2,
              "auxiliary position reset edits only the selected bone and axis");
        Check(f.Undo().operation == mdl::UndoOperation::BonePose && f.Undo().recordCount == 2 &&
                  f.Undo().bonePose[1].boneIndex == 2 && f.Undo().bonePose[1].poseEdited == 4 &&
                  std::memcmp(f.Undo().bonePose[1].position, position, sizeof position) == 0,
              "position reset snapshots all selected bones before changing the pose edit flag");
    }
    // Inputs and expected radians were obtained by replaying the original
    // SSE mulss/divss and x87 double-constant/store sequences independently.
#if defined(_M_X64)
    const std::uint32_t expected[3][3] = {
        {0, 0xBE5CA4D5, 0x3FDCA4DF}, {0x3F2EBECB, 0, 0x3FDCA4DF}, {0x3F2EBECB, 0xBE5CA4D5, 0}};
#else
    const std::uint32_t expected[3][3] = {
        {0, 0xBE5CA4D6, 0x3FDCA4E0}, {0x3F2EBECB, 0, 0x3FDCA4E0}, {0x3F2EBECB, 0xBE5CA4D6, 0}};
#endif
    for (int axis = 0; axis < 3; ++axis) {
        Fixture f;
        f.selected[2] = 1;
        f.app->BoneRotationEditDegreesX() = 39.11f;
        f.app->BoneRotationEditDegreesY() = 12.34567f;
        f.app->BoneRotationEditDegreesZ() = -98.76543f;
        float radians[3];
        std::memcpy(radians, expected[axis], sizeof radians);
        mds::d3dx::D3DXMATRIXF z{}, x{}, y{}, matrix{};
        mds::d3dx::Api::rotZ(&z, radians[2]);
        mds::d3dx::Api::rotX(&x, radians[0]);
        mds::d3dx::Api::rotY(&y, radians[1]);
        mds::d3dx::Api::multiply(&matrix, &z, &x);
        mds::d3dx::Api::multiply(&matrix, &matrix, &y);
        float quaternion[4];
        mds::d3dx::Api::quatFromMatrix(quaternion, &matrix);
        mds::DispatchSeparateWindowCommand(f.app.get(), mds::panel::kResetRotationXButton + axis);
        Check(std::memcmp(f.bones[2].rotQuat, quaternion, sizeof quaternion) == 0,
              "rotation reset retains both original pi coefficients, signs and Z-X-Y order");
        Check(f.edited[2] == 1 && f.Undo().bonePose[0].rotation[3] == 1 &&
                  f.Undo().bonePose[0].poseEdited == 4,
              "rotation reset records the prior quaternion and edit flag before writing");
    }
    Fixture f;
    f.model->selectedBone = -1;
    mds::DispatchSeparateWindowCommand(f.app.get(), mds::panel::kResetRotationXButton);
    Check(f.model->UndoCursor() == mdl::kUndoHistoryDepth - 1 &&
              TextIs(f.window, mds::panel::kReadoutRotXEdit, "-----"),
          "reset with no selected bone only refreshes readouts");
}

void TestTimelineDoubleClick() {
    Fixture f;
    Child(f.window, mds::panel::kCurrentFrameEdit, "EDIT", ES_AUTOHSCROLL);
    f.app->state.currentFrame = 17;
    f.app->state.timelineStartFrame = 10;
    f.app->MouseX() = 126;
    f.app->MouseY() = 150;
    f.model->hwnd = f.window;
    for (auto& bone : f.bones)
        bone.slotIndex = -1;
    auto last = std::make_unique<mdl::ModelRecord>();
    mdl::BoneRecord lastBone{};
    mdl::BoneKey lastKey{};
    mdl::DisplayKey lastDisplay{};
    unsigned char lastEdited = 9;
    lastBone.rotQuat[3] = lastKey.rotation[3] = 1;
    lastBone.slotIndex = -1;
    lastBone.trans[0] = 99;
    last->boneCount = 1;
    last->boneTable = &lastBone;
    last->boneKeys = &lastKey;
    last->displayKeys = &lastDisplay;
    last->bonePhysicsState = &lastEdited;
    last->UndoCursor() = last->LatestUndoCursor() = mdl::kUndoHistoryDepth - 1;
    f.app->ModelSlot(mds::kModelSlotCount - 1) = last.get();
    const auto oldSelected = f.selected;
    mds::HandleLButtonDblClk(f.app.get());
    Check(f.app->CurrentFrame() == 12 && TextIs(f.window, mds::panel::kCurrentFrameEdit, "12"),
          "timeline double click computes and echoes the clicked frame");
    Check(f.Undo().operation == mdl::UndoOperation::BonePoseWithFrame && f.Undo().frame == 17 &&
              f.Undo().recordCount == 3 && f.Undo().bonePose[2].poseEdited == 4 &&
              f.Undo().bonePose[2].position[0] == 12 && f.edited[2] == 0 &&
              f.selected == oldSelected,
          "frame seek snapshots the old frame and edit flags before clearing edits");
    const auto& lastUndo = last->undoRings[0].slots[last->UndoCursor()];
    Check(lastUndo.operation == mdl::UndoOperation::BonePoseWithFrame && lastUndo.frame == 17 &&
              lastUndo.bonePose[0].position[0] == 99 && lastUndo.bonePose[0].poseEdited == 9 &&
              lastEdited == 0 && lastBone.trans[0] == 0,
          "both snapshot and seek include the last model slot");
    Check(f.app->PhysicsResetPending() == 1 && f.app->TimelineStartFrame() == 4 &&
              IsWindowEnabled(GetDlgItem(f.window, mds::panel::kUndoButton)) &&
              !IsWindowEnabled(GetDlgItem(f.window, mds::panel::kRedoButton)),
          "double click recenters the timeline and updates physics and undo controls");
    const int cursor = f.model->UndoCursor();
    mds::HandleLButtonDblClk(f.app.get());
    Check(f.model->UndoCursor() == cursor, "clean poses do not create another frame-change undo");
    f.app->PlaybackActive() = 1;
    f.app->MouseX() = 139;
    mds::HandleLButtonDblClk(f.app.get());
    Check(f.app->CurrentFrame() == 6, "playback blocks a subsequent double-click seek");
    f.app->ModelSlot(mds::kModelSlotCount - 1) = nullptr;
    for (auto& ring : last->undoRings)
        for (auto& undo : ring.slots)
            ::operator delete(undo.bonePose);
}

void TestBindingDialog() {
    Fixture f;
    auto other = std::make_unique<mdl::ModelRecord>();
    std::array<mdl::BoneRecord, 3> target{};
    other->boneTable = target.data();
    other->boneCount = 3;
    f.app->ModelSlot(mds::kModelSlotCount - 1) = other.get();
    f.model->comboSelIndex2 = 1;
    other->comboSelIndex2 = 0;
    strcpy_s(f.model->name, "current");
    strcpy_s(f.model->nameEn, "current-en");
    strcpy_s(other->name, "target");
    strcpy_s(other->nameEn, "target-en");
    for (int i = 0; i < 3; ++i) {
        target[i].type = i == 1 ? mdl::BoneType::InertTip : mdl::BoneType::FixedAxis;
        strcpy_s(target[i].name, "target-bone");
        strcpy_s(target[i].nameEn, "target-bone-en");
        target[i].matInit[0] = target[i].matInit[5] = target[i].matInit[10] =
            target[i].matInit[15] = 1;
        std::memcpy(target[i].matExtra, target[i].matInit, sizeof target[i].matInit);
    }
    // Noncommuting 90-degree rotations and translations give exact integer
    // position goldens, independently calculated with row-vector matrices.
    const float current[16] = {0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 10, 20, 30, 1};
    const float parent[16] = {1, 0, 0, 0, 0, 0, 1, 0, 0, -1, 0, 0, 4, 5, 6, 1};
    const float preview[16] = {0, 0, -1, 0, 0, 1, 0, 0, 1, 0, 0, 0, 7, 11, 13, 1};
    const float applied[16] = {0, -1, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 2, 3, 5, 1};
    std::memcpy(f.bones[2].matInit, current, sizeof current);
    std::memcpy(f.bones[0].matInit, parent, sizeof parent);
    std::memcpy(target[2].matInit, preview, sizeof preview);
    std::memcpy(target[2].matExtra, applied, sizeof applied);
    const float position[] = {1, 2, 3}, targetPosition[] = {6, 8, 10};
    std::memcpy(f.bones[2].position, position, sizeof position);
    std::memcpy(target[2].position, targetPosition, sizeof targetPosition);
    mdl::BoneOrderEntry bindings[] = {
        {-1, 0, 0, -1, 0}, {0, 0, 0, -1, 0}, {2, 0, 0, mds::kModelSlotCount - 1, 2}};
    f.model->boneOrderTable = bindings;
    f.model->boneOrderCount = 3;
    HWND mainCombo = Child(f.window, mds::panel::kMainComboModel, "COMBOBOX", CBS_DROPDOWNLIST);
    for (const char* text : {"camera", "target", "current"})
        Add(mainCombo, text);
    HWND dialog = Child(f.window, 1900, "STATIC");
    for (int id :
         {mds::panel::kBoneNameCombo, mds::panel::kMorphNameCombo, mds::panel::kGroupNameCombo})
        Child(dialog, id, "COMBOBOX", CBS_DROPDOWNLIST);
    for (int id = 688; id <= 693; ++id)
        Child(dialog, id);
    Child(dialog, mds::panel::kOrderUpButton, "BUTTON");
    mds::OutsideParentDialog editor(*f.app);
    for (int english : {0, 1}) {
        f.app->state.englishUI = english;
        editor.Initialize(dialog);
        Check(
            SendDlgItemMessageA(dialog, mds::panel::kMorphNameCombo, CB_GETITEMDATA, 2, 0) ==
                    mds::kModelSlotCount - 1 &&
                SendDlgItemMessageA(dialog, mds::panel::kMorphNameCombo, CB_GETITEMDATA, 3, 0) == 7 &&
                SendDlgItemMessageA(dialog, mds::panel::kBoneNameCombo, CB_GETCURSEL, 0, 0) == 2 &&
                SendDlgItemMessageA(dialog, mds::panel::kMorphNameCombo, CB_GETCURSEL, 0, 0) == 2 &&
                SendDlgItemMessageA(dialog, mds::panel::kGroupNameCombo, CB_GETCOUNT, 0, 0) == 2 &&
                SendDlgItemMessageA(dialog, mds::panel::kGroupNameCombo, CB_GETCURSEL, 0, 0) == 1,
            "binding dialog maps display order, last model slot and filtered bone indices");
    }
    editor.Command(mds::panel::kBonePrevButton, 0);
    editor.Command(mds::panel::kBonePrevButton, 0);
    editor.Command(mds::panel::kBonePrevButton, 0);
    Check(editor.CurrentBinding()->boneIndex == -1 && TextIs(dialog, 688, "------") &&
              !IsWindowEnabled(GetDlgItem(dialog, mds::panel::kOrderUpButton)),
          "root disables registration and bounds previous navigation");
    editor.Command(mds::panel::kBoneNextButton, 0);
    editor.Command(mds::panel::kBoneNextButton, 0);
    editor.Command(mds::panel::kBoneNextButton, 0);
    Check(editor.CurrentBinding()->boneIndex == 2, "next stops at the last movable bone");
    Pick(dialog, mds::panel::kGroupNameCombo, 0);
    editor.Command(mds::panel::kGroupNameCombo, CBN_SELCHANGE);
    Check(editor.CurrentBinding()->linkedBone == 0 && bindings[2].linkedBone == 2,
          "target combo commits the mapped bone index");
    Pick(dialog, mds::panel::kGroupNameCombo, 1);
    editor.Command(mds::panel::kGroupNameCombo, CBN_SELCHANGE);
    // The expected cross-model preview offset is computed independently below.
    Check(NumberNear(dialog, 688, -26) && NumberNear(dialog, 689, 2) && NumberNear(dialog, 690, -9),
          "binding preview preserves matrix order and uses target matInit");
    f.app->CurrentFrame() = 20;
    editor.Command(mds::panel::kOrderUpButton, 0);
    Check(PositionNear(f.bones[2].trans, -24, -2, 18) &&
              std::fabs(std::fabs(f.bones[2].rotQuat[2]) - 1) < 0.000001f &&
              std::fabs(f.bones[2].rotQuat[3]) < 0.000001f,
          "binding apply preserves matrix order and uses target matExtra");
    Check(
        f.selected[0] == 0 && f.selected[1] == 0 && f.selected[2] == 1 && f.edited[2] == 0 &&
            f.edited[0] == 2 && f.model->maxFrame == 20 && f.app->LastRegisteredFrame() == 20 &&
            editor.Registered() && paints == 1,
        "binding apply selects and registers only its bone before refreshing and setting the apply gate");
    Pick(dialog, mds::panel::kMorphNameCombo, 0);
    f.bones[2].parent = 0;
    editor.Command(mds::panel::kMorphNameCombo, CBN_SELCHANGE);
    Check(editor.CurrentBinding()->linkedModel == -1 && NumberNear(dialog, 688, 3) &&
              NumberNear(dialog, 689, 25) && NumberNear(dialog, 690, -19),
          "root preview uses the parent bone index and inverse parent matrix");
    editor.Command(mds::panel::kOrderUpButton, 0);
    Check(PositionNear(f.bones[2].trans, 3, 25, -19),
          "root apply retains parent-relative matrix order");
    Pick(dialog, mds::panel::kMorphNameCombo, 1);
    editor.Command(mds::panel::kMorphNameCombo, CBN_SELCHANGE);
    Check(editor.CurrentBinding()->linkedModel == -2 && NumberNear(dialog, 688, 7) &&
              NumberNear(dialog, 689, 19) && NumberNear(dialog, 690, 30),
          "ground preview keeps its sentinel and uses the bone matrix directly");
    editor.Command(mds::panel::kOrderUpButton, 0);
    Check(PositionNear(f.bones[2].trans, 7, 19, 30), "ground apply keeps the bone matrix directly");
    f.bones[2].parent = -1;
    Pick(dialog, mds::panel::kMorphNameCombo, 0);
    editor.Command(mds::panel::kMorphNameCombo, CBN_SELCHANGE);
    editor.Command(mds::panel::kOrderUpButton, 0);
    Check(PositionNear(f.bones[2].trans, 7, 19, 30) &&
              std::memcmp(f.bones[2].matInit, current, sizeof current) == 0,
          "parentless root uses the bone matrix without mutating the source matrix");
    // This rotation separates float divss/mulss from an x87 double expression
    // even after formatting to six decimals (original dialog's precision).
    const float roundingMatrix[16] = {
        0.75f, 0.6614378094673157f, 0, 0, -0.6614378094673157f, 0.75f, 0, 0, 0, 0, 1, 0, 0, 0, 0,
        1};
    std::memcpy(f.bones[2].matInit, roundingMatrix, sizeof roundingMatrix);
    editor.Command(mds::panel::kBoneNameCombo, CBN_SELCHANGE);
#if defined(_M_X64)
    const char* expectedAngle = "-41.409626";
#else
    const char* expectedAngle = "-41.409630";
#endif
    Check(TextIs(dialog, 693, expectedAngle),
          "binding angle readout keeps original architecture-specific rounding");
    const float epsilonMatrix[16] = {1, 0,          0, 0, 0, 1, 0.000001f, 0,
                                     0, -0.000001f, 1, 0, 0, 0, 0,         1};
    std::memcpy(f.bones[2].matInit, epsilonMatrix, sizeof epsilonMatrix);
    editor.Command(mds::panel::kBoneNameCombo, CBN_SELCHANGE);
    Check(TextIs(dialog, 691, "0.000057"),
          "binding angle equal to the float epsilon is retained on both architectures");
    const float gimbalMatrix[16] = {1, 1.3e-15f, 1.3e-7f, 0, -1.3e-7f, 1e-8f, 1, 0,
                                    0, -1,       1e-8f,   0, 0,        0,     0, 1};
    std::memcpy(f.bones[2].matInit, gimbalMatrix, sizeof gimbalMatrix);
    editor.Command(mds::panel::kBoneNameCombo, CBN_SELCHANGE);
    Check(TextIs(dialog, 693, "-180.000015"),
          "binding gimbal correction adds the original float pi before converting to degrees");
    editor.Initialize(dialog);
    Check(!editor.Registered() && editor.CurrentBinding()->linkedBone == 2 &&
              editor.CurrentBinding()->linkedModel == mds::kModelSlotCount - 1,
          "reopening discards unregistered parent edits");
    f.model->boneOrderTable = nullptr;
}
} // namespace

namespace {
struct ConstructionRecord {
    unsigned sequence = 0;
};
unsigned constructions = 0;
void RecordConstruction(void* element) {
    static_cast<ConstructionRecord*>(element)->sequence = ++constructions;
}
void TestArrayConstruction() {
    ConstructionRecord elements[3]{};
    mds::ConstructArrayElements(elements, sizeof(elements[0]), 0, &RecordConstruction);
    mds::ConstructArrayElements(elements, sizeof(elements[0]), 0xFFFFFFFFu, &RecordConstruction);
    Check(constructions == 0, "empty and negative native counters do not invoke constructors");
    mds::ConstructArrayElements(elements, sizeof(elements[0]), 3, &RecordConstruction);
    Check(constructions == 3 && elements[0].sequence == 1 && elements[1].sequence == 2 &&
              elements[2].sequence == 3,
          "array constructors visit consecutive elements in ascending address order");
}
}

int main() {
    INITCOMMONCONTROLSEX controls{sizeof controls, ICC_BAR_CLASSES};
    if (!InitCommonControlsEx(&controls))
        return 1;
    TestArrayConstruction();
    TestModelDialogActivity();
    TestCurves();
    TestCommandModelBoundary();
    TestModeButtonLanguage();
    TestModelSwitchBoundary();
    TestTimelineUndo();
    TestTimelineCollision();
    TestMorphRows();
    TestArrowRepeat();
    TestMorphSlidersOnFrameStep();
    TestMorphCategoryArrows();
    TestNumericCommitAndReadout();
    TestLightDirectionEdits();
    TestGravityNoiseOnFrameStep();
    TestGravityNoiseAmountOnFrameStep();
    TestGravityKeyInterpolationOnFrameStep();
    TestGravityDirectionSliders();
    TestSelfShadowOnFrameStep();
    TestSelfShadowPlayback();
    TestSelfShadowDistanceEdit();
    TestCameraRegistration();
    TestLightKeyInterpolation();
    TestViewPresetButtons();
    TestNumpadViewPresets();
    TestViewportDragFollow();
    TestCameraToolPress();
    TestViewportZoom();
    TestViewportBackgroundPan();
    TestFreeCameraPan();
    TestParentedCameraPan();
    TestBoneToolAvailability();
    TestViewportBoneDrag();
    TestCameraAndAccessoryDrag();
    TestPhysicsAxisDrags();
    TestBoneHandleRelease();
    TestCameraToolRelease();
    TestMainWindowCameraWheel();
    TestSeparateWindowWheel();
    TestAuxiliaryReset();
    TestTimelineDoubleClick();
    TestBindingDialog();
    return failures ? 1 : 0;
}
