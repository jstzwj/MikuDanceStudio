#include "original_model.hpp"
#include "btBulletDynamicsCommon.h"
#include <algorithm>
#include "mikudancestudio/dialog_resources.h"
#include "mikudancestudio/menu_commands.h"

namespace mikudancestudio {
INT_PTR CALLBACK PhysicsModelDlgProc(HWND, UINT, WPARAM, LPARAM);
}

namespace {
constexpr bool x64 = sizeof(void*) == 8;

struct ToonInput {
    int action;
    const char* first;
    const char* second;
    const char* last;
    bool initialized = false;
};
ToonInput* toonInput = nullptr;
std::vector<std::wstring> messages;
LRESULT CALLBACK CaptureMessage(int code, WPARAM window, LPARAM data) {
    auto dialog = reinterpret_cast<HWND>(window);
    if (code == HCBT_ACTIVATE && toonInput && GetDlgItem(dialog, panel::kToon01Edit + 9)) {
        auto& input = *toonInput;
        toonInput = nullptr;
        char first[100]{};
        GetDlgItemTextA(dialog, panel::kToon01Edit, first, sizeof first);
        input.initialized = !std::strcmp(first, "previous.bmp");
        SetDlgItemTextA(dialog, panel::kToon01Edit, input.first);
        SetDlgItemTextA(dialog, panel::kToon02Edit, input.second);
        SetDlgItemTextA(dialog, panel::kToon01Edit + 9, input.last);
        PostMessageA(dialog, WM_COMMAND, input.action, 0);
        return CallNextHookEx(nullptr, code, window, data);
    }
    if (code == HCBT_ACTIVATE && GetDlgItem(dialog, IDOK) && GetDlgItem(dialog, 0xffff)) {
        wchar_t title[128]{}, text[1024]{};
        GetWindowTextW(dialog, title, _countof(title));
        GetDlgItemTextW(dialog, 0xffff, text, _countof(text));
        messages.emplace_back(std::wstring(title) + L"\n" + text);
        SendMessageA(dialog, WM_COMMAND, IDOK, 0);
    }
    return CallNextHookEx(nullptr, code, window, data);
}

struct Editors {
    Fixture& fixture;
    OriginalPhysicsModule& binary;
    OriginalModelScene original;
    std::unique_ptr<MMDApp> native = std::make_unique<MMDApp>();
    MMDAppState** global = binary.Function<MMDAppState**>(x64 ? 0x1445F8 : 0x14593C);
    MMDAppState* previous = *global;
    HINSTANCE resources;

    Editors(Fixture& f, OriginalPhysicsModule& image, HINSTANCE module)
        : fixture(f), binary(image), original(image, f, f.directory / L"first.pmd", 1, true),
          resources(module) {
        auto& app = *fixture.app;
        app.SetSelectedModelSlot(0);
        app.CameraMode() = 0;
        app.PlaybackPhysicsMode() = 0;
        app.HInstance() = module;
        native->state = app.state;
        native->state.reservedHInstance = resources;
        native->ModelSlot(0) = original.model.get();
        native->Renderer() = original.renderer.get();
        native->Physics() = &original.scene;
        *global = &native->state;
        for (auto* editor : {&app, native.get()}) {
            editor->SelectedModel()->comboSelIndex = 1;
            RebuildTimelineTrackPanel(editor);
        }
    }

    void ReleaseTextures(D3DRenderer& renderer) {
        for (auto& entry : renderer.resourcePool) {
            if (entry.texture)
                entry.texture->Release();
            if (entry.path)
                binary.Function<void(__cdecl*)(void*)>(x64 ? 0x11A39C : 0x104E31)(entry.path);
            entry = {};
        }
    }
    ~Editors() {
        *global = previous;
        fixture.renderer->ClearTextureCache();
        ReleaseTextures(*original.renderer);
    }

    void Command(bool reference, int command) {
        if (!reference) {
            CommandDispatch(nullptr, command);
            return;
        }
#ifdef _M_X64
        binary.Function<void (*)(HWND, WPARAM)>(0x3F550)(nullptr, command);
#else
        using Dispatch = void(__thiscall*)(MMDAppState*, HWND, WPARAM);
        binary.Function<Dispatch>(0x7E8A0)(&native->state, nullptr, command);
#endif
    }
    MMDApp& App(bool reference) { return reference ? *native : *fixture.app; }

    HWND Open(int id, DLGPROC proc) {
        messages.clear();
        const auto dialog =
            CreateDialogParamA(resources, MAKEINTRESOURCEA(id), fixture.window, proc, 0);
        Check(dialog != nullptr, "create enhanced model dialog");
        return dialog;
    }
};

std::string Text(HWND dialog, int id) {
    char text[512]{};
    GetDlgItemTextA(dialog, id, text, sizeof text);
    return text;
}

void TestNames(Editors& editors) {
    const auto run = [&](bool reference, int close) {
        auto& app = editors.App(reference);
        auto& model = *app.SelectedModel();
        app.EnhancedModelDirty() = 0;
        strcpy_s(model.commentEn, "first\nsecond");
        strcpy_s(model.boneTable[0].nameEn, "root");
        strcpy_s(model.boneTable[1].nameEn, "child");
        const auto kind = model.boneTable[1].type;
        model.boneTable[1].type = mdl::BoneType::InertTip;
        const auto proc = reference ? editors.binary.Function<DLGPROC>(x64 ? 0x8B780 : 0x64BD0)
                                    : EnglishNameDlgProc;
        HWND dialog = editors.Open(MDS_DLG_ENGLISH_NAMES_EN, proc);
        auto& handle = reference ? app.state.reservedEnglishNameDialog : app.EnglishNameDialog();
        handle = dialog;
        Check(!IsWindowEnabled(GetDlgItem(app.MainWindow(), panel::kMainComboModel)) &&
                  Text(dialog, panel::kModelCommentEnEdit) == "first\r\nsecond" &&
                  model.boneSelection[0] && model.selectedBone == 0,
              "name dialog initial selection and line breaks");
        auto enter = [&](int id, const char* value) {
            SetDlgItemTextA(dialog, id, value);
            SendDlgItemMessageA(dialog, id, WM_KEYDOWN, VK_RETURN, 0);
        };
        constexpr int lists[] = {panel::kMainComboModel, panel::kMainComboGround,
                                 panel::kMainComboNormal};
        for (int id : lists)
            SendDlgItemMessageA(app.MainWindow(), id, CB_SETCURSEL, 1, 0);
        enter(panel::kModelNameEnEdit, "12345678901234567890rest");
        Check(!std::strcmp(model.nameEn, "1234567890123456789"), "model name limit and Enter");
        for (int id : lists)
            Check(SendDlgItemMessageA(app.MainWindow(), id, CB_GETCURSEL, 0, 0) == 1 &&
                      Text(app.MainWindow(), id) == model.nameEn,
                  "name update preserves all three model selections");
        SetDlgItemTextA(dialog, panel::kBoneNameEnEdit, "renamed");
        SendMessageA(dialog, WM_COMMAND, panel::kBonePrevButton, 0);
        Check(!std::strcmp(model.boneTable[0].nameEn, "renamed") &&
                  Text(dialog, panel::kBoneNameEnEdit) == "child" && model.selectedBone == -1 &&
                  !model.boneSelection[1],
              "bone wrap saves previous name and skips inert tips");
        SetDlgItemTextA(dialog, panel::kBoneNameEnEdit, "other");
        SendMessageA(dialog, WM_COMMAND, panel::kBoneNextButton, 0);
        Check(model.selectedBone == 0 && Text(dialog, panel::kBoneNameEnEdit) == "renamed",
              "bone next wraps to first");
        enter(panel::kMorphNameEnEdit, "blink");
        SendMessageA(dialog, WM_COMMAND, panel::kMorphNextButton, 0);
        Check(!std::strcmp(model.displayFrames[0].nameEn, "blink"), "displayed morph name");
        SetDlgItemTextA(dialog, panel::kGroupNameEnEdit, std::string(51, 'G').c_str());
        SendMessageA(dialog, WM_COMMAND, panel::kGroupPrevButton, 0);
        Check(Text(dialog, panel::kGroupNameEnEdit) == std::string(49, 'G'),
              "group name limit and wrap");
        SetDlgItemTextA(dialog, panel::kBoneNameEnEdit, "final");
        SetDlgItemTextA(dialog, panel::kModelCommentEnEdit, "line1\r\nline2");
        SendMessageA(dialog, WM_COMMAND, close, 0);
        Check(!handle && !IsWindow(dialog) &&
                  IsWindowEnabled(GetDlgItem(app.MainWindow(), panel::kMainComboModel)),
              "restore model control when closing names");
        Check(!std::strcmp(model.commentEn, "line1\nline2") &&
                  !std::strcmp(model.boneTable[0].nameEn, "final") &&
                  !std::strcmp(model.displayBones[0].nameEn, "final") &&
                  !std::strcmp(model.displayBones[1].nameEn, "other"),
              "both name dialog exits commit names, comment and frame labels");
        Check(app.EnhancedModelDirty() == (close == IDOK ? 1 : 0) &&
                  messages.size() == (close == IDOK ? 1u : 0u),
              "only OK marks the enhanced model dirty");
        model.boneTable[1].type = kind;
        return messages;
    };
    for (int close : {IDCANCEL, IDOK}) {
        const auto expected = run(true, close);
        Check(run(false, close) == expected, "English name dialog prompts match MMD");
    }
}
void WriteBitmap(const std::filesystem::path& file, DWORD pixel, int size = 2) {
    BITMAPFILEHEADER header{};
    BITMAPINFOHEADER info{};
    info.biSize = sizeof(info);
    info.biWidth = info.biHeight = size;
    info.biPlanes = 1;
    info.biBitCount = 32;
    info.biSizeImage = size * size * sizeof(pixel);
    header.bfType = 0x4d42;
    header.bfOffBits = sizeof(header) + sizeof(info);
    header.bfSize = header.bfOffBits + info.biSizeImage;
    std::ofstream out(file, std::ios::binary);
    out.write(reinterpret_cast<const char*>(&header), sizeof(header));
    out.write(reinterpret_cast<const char*>(&info), sizeof(info));
    for (int i = 0; i < size * size; ++i)
        out.write(reinterpret_cast<const char*>(&pixel), sizeof(pixel));
    Check(out.good(), "write toon bitmap");
}

void TestToon(Editors& editors) {
    const auto texture = editors.fixture.directory / L"custom.bmp";
    WriteBitmap(texture, 0xff112233);
    const auto run = [&](bool reference, ToonInput input, bool success) {
        auto& app = editors.App(reference);
        auto& names = app.SelectedModel()->pmdToonFileNames;
        for (int i = 0; i < 10; ++i)
            sprintf_s(names[i], "toon%02d.bmp", i + 1);
        strcpy_s(names[0], "previous.bmp");
        app.EnhancedModelDirty() = 0;
        messages.clear();
        toonInput = &input;
        editors.Command(reference, MDS_CMD_TOON_TEXTURES);
        Check(!toonInput && input.initialized, "initial toon texture names");
        Check(app.EnhancedModelDirty() == (success ? 1 : 0), "toon dirty state");
        Check(messages.size() == (input.action == IDCANCEL ? 0u : 1u),
              "toon failure or save reminder");
        Check(!std::strcmp(names[0], input.action == IDOK && std::strcmp(input.first, "toon01.bmp")
                                         ? input.first
                                         : "previous.bmp"),
              "default names skip the original slot");
        Check(!std::strcmp(names[1], "toon02.bmp"), "failed toon keeps original name");
        if (input.action == IDOK) {
            Check(!std::strcmp(names[9], "custom.bmp"), "later toon slots still applied");
            Check(app.Renderer()->FindTexture(texture.c_str()) != nullptr,
                  "toon texture cache entry");
        }
        return messages;
    };
    for (const auto input : {ToonInput{IDCANCEL, "custom.bmp", "missing.bmp", "custom.bmp"},
                             ToonInput{IDOK, "custom.bmp", "missing.bmp", "custom.bmp"},
                             ToonInput{IDOK, "toon01.bmp", "toon02.bmp", "custom.bmp"}}) {
        const bool success = input.action == IDOK && !std::strcmp(input.second, "toon02.bmp");
        const auto expected = run(true, input, success);
        Check(run(false, input, success) == expected, "toon prompts match MMD");
    }
}

struct PhysicsDialog {
    MMDApp& app;
    bool native;
    HWND dialog;
    mdl::RigidRecord* bodies;
    mdl::JointRecord* joints;

    PhysicsDialog(Editors& editors, bool reference)
        : app(editors.App(reference)), native(reference) {
        app.EnhancedModelDirty() = 0;
        dialog = editors.Open(MDS_DLG_PHYSICS_MODEL_EN,
                              reference ? editors.binary.Function<DLGPROC>(x64 ? 0x8D800 : 0x65020)
                                        : PhysicsModelDlgProc);
        if (native) {
            app.state.reservedFrameCopyDialog = dialog;
            bodies = static_cast<mdl::RigidRecord*>(app.state.reservedRigidScratchArray);
            joints = static_cast<mdl::JointRecord*>(app.state.reservedJointScratchArray);
        } else {
            app.FrameCopyOrPhysicsDialog() = dialog;
            bodies = app.PhysicsEditor().bodies.data();
            joints = app.PhysicsEditor().joints.data();
        }
        Check(bodies && joints && !app.state.physicsEditorJointPage, "open body page");
    }
    void Click(int id) const { SendMessageA(dialog, WM_COMMAND, id, 0); }
    void Edit(int id, const char* value, bool enter = false) const {
        SetDlgItemTextA(dialog, id, value);
        if (enter)
            SendDlgItemMessageA(dialog, id, WM_KEYDOWN, VK_RETURN, 0);
    }
    int Row(int id) const {
        return static_cast<int>(SendDlgItemMessageA(dialog, id, CB_GETCURSEL, 0, 0));
    }
    void Select(int id, int row) const {
        Check(SendDlgItemMessageA(dialog, id, CB_SETCURSEL, row, 0) == row,
              "select physics list row");
        SendMessageA(dialog, WM_COMMAND, MAKEWPARAM(id, CBN_SELCHANGE),
                     reinterpret_cast<LPARAM>(GetDlgItem(dialog, id)));
    }
    void Close(int action) const {
        Click(action);
        Check(!IsWindow(dialog) && app.EnhancedModelDirty() == (action == IDOK),
              "close physics dialog");
        if (!native)
            Check(!app.FrameCopyOrPhysicsDialog() && app.PhysicsEditor().bodies.empty() &&
                      app.PhysicsEditor().joints.empty(),
                  "release temporary physics records");
    }
};

void TestBodies(Editors& editors) {
    for (bool reference : {true, false}) {
        PhysicsDialog d(editors, reference);
        auto& state = d.app.state;
        Check(state.selectedRigidIndex == -1 && state.selectedJointIndex == -1 &&
                  !IsWindowEnabled(GetDlgItem(d.dialog, 705)),
              "empty physics lists");
        d.Click(685);
        auto& a = d.bodies[0];
        Check(state.selectedRigidIndex == 0 && d.Row(704) == 0 && Text(d.dialog, 705) == "BODY_0" &&
                  a.mass == 1 && a.size[2] == 2 && a.mode == 0,
              "add first body");
        d.Edit(705, "head", true);
        d.Click(727);
        d.Edit(709, "-2", true);
        d.Edit(712, "2.75", true);
        d.Edit(715, "39.25", true);
        d.Edit(718, "-3", true);
        d.Edit(719, "1 3  16 19 0");
        const float angle = static_cast<float>(39.25 / 180.0 * 3.141592025756836);
        Check(!std::strcmp(a.name, "head") && a.shape == 1 && a.size[0] == 0.1f && a.mass == 0.1f &&
                  a.position[0] == 2.75f && a.rotation[0] == angle && a.noCollapse == 0 &&
                  Text(d.dialog, 709) == "0.1",
              "body field confirmation");
        d.Select(707, 2);
        d.Select(708, 3);
        d.Click(729);
        d.Click(731);
        d.Edit(718, "0.05");
        d.Edit(721, "0.375");
        d.Edit(722, "0.25");
        d.Click(724);
        Check(a.mode == 2 && a.boneIndex == 1 && a.group == 3 && a.noCollapse == 0x8005 &&
                  a.mass == 0.05f && a.angularDamping == 0.375f && a.restitution == 0.25f &&
                  a.rotation[0] == angle,
              "collect body before copy");
        d.Click(685);
        d.Click(725);
        auto& b = d.bodies[1];
        Check(state.selectedRigidIndex == 1 && b.boneIndex == 1 && b.mode == 2 && b.group == 0 &&
                  b.noCollapse == 0 && b.mass == a.mass && b.angularDamping == a.angularDamping &&
                  b.restitution == 0 && b.position[0] == a.position[0] && b.rotation[0] == angle &&
                  !std::strcmp(b.name, "BODY_1"),
              "partial body paste");
        d.Click(801);
        Check(state.physicsEditorJointPage == 1 && state.selectedJointIndex == -1,
              "joint page without joints");
        d.Click(800);
        Check(state.physicsEditorJointPage == 0, "return to bodies");
        d.Close(IDCANCEL);
        Check(d.app.SelectedModel()->rigidCount == 0 && messages.empty(), "discard body edits");
    }
}

void TestJoints(Editors& editors) {
    for (bool reference : {true, false}) {
        PhysicsDialog d(editors, reference);
        auto& state = d.app.state;
        d.Click(801);
        d.Click(735);
        Check(state.selectedJointIndex == -1 && messages.size() == 1, "joint requires a body");
        messages.clear();
        d.Click(800);
        for (int i = 0; i < 3; ++i)
            d.Click(685);
        d.Click(801);
        d.Click(735);
        auto& joint = d.joints[0];
        d.Edit(740, "anchor", true);
        d.Select(741, 0);
        d.Select(742, 2);
        d.Select(743, 1);
        const auto& bone = d.app.SelectedModel()->boneTable[1];
        for (int i = 0; i < 3; ++i)
            Check(joint.position[i] == bone.position[i], "joint pivot follows selected bone");
        Check(joint.rigidA == 0 && joint.rigidB == 2 && !std::strcmp(joint.name, "anchor"),
              "select joint endpoints");
        const auto radians = [](double degrees) {
            return static_cast<float>(degrees / 180.0 * 3.141592025756836);
        };
        for (int id = 744; id <= 767; ++id)
            d.Edit(id, std::to_string(id - 743).c_str(), true);
        const int limits[] = {14, 16, 18, 4, 15, 17, 20, 22, 24, 19, 21, 23};
        for (int i = 0; i < 3; ++i) {
            Check(joint.position[i] == i + 1 && joint.rotation[i] == radians(i + 11),
                  "joint position and rotation");
            Check(joint.springs[i] == i + 5 && joint.springs[i + 3] == i + 8,
                  "linear and angular spring mapping");
        }
        for (int i = 0; i < 12; ++i)
            Check(joint.limits[i] == (i < 6 ? float(limits[i]) : radians(limits[i])),
                  "joint limit mapping on Enter");
        d.Edit(765, "90", true);
        d.Edit(764, "-91", true);
        Check(messages.empty() && joint.limits[7] == radians(90) &&
                  joint.limits[10] == radians(-91),
              "defer Y limit validation");
        d.Click(738);
        Check(messages.size() == 2 && Text(d.dialog, 765) == "80.00" &&
                  Text(d.dialog, 764) == "-80.00" &&
                  std::abs(joint.limits[7] - radians(80)) < 1e-6f &&
                  joint.limits[10] == -joint.limits[7],
              "validate Y limits on copy");
        messages.clear();
        d.Click(735);
        d.Click(739);
        auto& other = d.joints[1];
        Check(other.rigidB == 2 && d.Row(742) == 2 && !std::strcmp(other.name, "JOINT_1") &&
                  !std::memcmp(other.limits, joint.limits, sizeof joint.limits) &&
                  !std::memcmp(other.springs, joint.springs, sizeof joint.springs) &&
                  Text(d.dialog, 744) == "1.0000",
              "paste joint settings without identity");
        d.Select(741, 1);
        d.Click(735);
        d.Select(742, 1);
        d.Click(800);
        d.Select(704, 1);
        d.Click(706);
        Check(d.bodies[1].bodyId == -1 && d.bodies[2].bodyId == 1 && joint.constraint == 0 &&
                  other.constraint == -1 && d.joints[2].constraint == -1 && d.Row(742) == 1,
              "remove only constraints linked to deleted body");
        d.Click(685);
        Check(state.selectedRigidIndex == 1 && d.bodies[1].bodyId == 2, "reuse vacant body slot");
        d.Click(801);
        d.Select(741, 2);
        d.Select(742, 1);
        Check(joint.rigidA == 1 && joint.rigidB == 2, "resolve combo rows to sparse slots");
        d.Click(735);
        d.Click(737);
        Check(state.selectedJointIndex == 0 && other.constraint == -1 && d.Row(736) == 0,
              "remove selected joint");
        d.Click(737);
        Check(state.selectedJointIndex == -1 && !IsWindowEnabled(GetDlgItem(d.dialog, 740)),
              "remove last joint");
        d.Close(IDCANCEL);
        Check(!d.app.SelectedModel()->jointCount && messages.empty(), "discard joint edits");
    }
}

void ComparePhysics(const mdl::ModelRecord& actual, const mdl::ModelRecord& expected) {
    Check(actual.rigidCount == expected.rigidCount && actual.jointCount == expected.jointCount,
          "physics record counts");
    for (std::uint32_t i = 0; i < actual.rigidCount; ++i) {
        const auto& a = actual.rigidTable[i];
        const auto& b = expected.rigidTable[i];
        Check(a.body && b.body && !std::strcmp(a.name, b.name) && a.boneIndex == b.boneIndex &&
                  a.shape == b.shape && a.group == b.group && a.noCollapse == b.noCollapse &&
                  a.mass == b.mass && a.mode == b.mode && a.kinematicFlag == b.kinematicFlag &&
                  a.staticFlag == b.staticFlag,
              "body binding and collision mask");
        Check(a.linearDamping == b.linearDamping && a.angularDamping == b.angularDamping &&
                  a.restitution == b.restitution && a.friction == b.friction,
              "body physical properties");
        Check(!std::memcmp(a.size, b.size, sizeof a.size) &&
                  !std::memcmp(a.position, b.position, sizeof a.position) &&
                  !std::memcmp(a.rotation, b.rotation, sizeof a.rotation) &&
                  !std::memcmp(a.invTransform, b.invTransform, sizeof a.invTransform),
              "body geometry and inverse transform");
    }
    for (std::uint32_t i = 0; i < actual.jointCount; ++i) {
        const auto& a = actual.jointTable[i];
        const auto& b = expected.jointTable[i];
        Check(!std::strcmp(a.name, b.name) && a.rigidA == b.rigidA && a.rigidB == b.rigidB &&
                  a.constraint >= 0 && b.constraint >= 0,
              "joint binding and constraint");
        Check(!std::memcmp(a.position, b.position, sizeof a.position) &&
                  !std::memcmp(a.rotation, b.rotation, sizeof a.rotation) &&
                  !std::memcmp(a.limits, b.limits, sizeof a.limits) &&
                  !std::memcmp(a.springs, b.springs, sizeof a.springs) &&
                  std::abs(a.radiusBound - b.radiusBound) < 1e-5f,
              "joint frames, limits and springs");
    }
    Check(actual.boneCount == expected.boneCount, "physics bone count");
    for (std::uint32_t i = 0; i < actual.boneCount; ++i)
        Check(actual.boneTable[i].hasRigidBody == expected.boneTable[i].hasRigidBody,
              "linked bone flags");
}

void TestPhysicsCommit(Editors& editors) {
    auto& port = *editors.App(false).SelectedModel();
    auto& original = *editors.App(true).SelectedModel();
    auto* world = port.scenePtr->world;
    const int bodies = world->getNumCollisionObjects();
    const int constraints = world->getNumConstraints();
    for (int pass = 0; pass < 2; ++pass) {
        for (bool native : {true, false}) {
            PhysicsDialog d(editors, native);
            if (!pass) {
                for (int i = 0; i < 3; ++i)
                    d.Click(685);
                d.Select(704, 1);
                d.Click(706);
                d.Click(685);
                d.Edit(705, "link", true);
                d.Select(707, 2);
                d.Select(708, 3);
                d.Click(727);
                d.Click(729);
                d.Click(731);
                d.Edit(710, "1.25");
                d.Edit(712, "2.5");
                d.Edit(714, "-0.75");
                d.Edit(715, "20");
                d.Edit(716, "-30");
                d.Edit(717, "45");
                d.Edit(718, "2.125");
                d.Edit(719, "2 8 16");
                d.Edit(720, "0.25");
                d.Edit(721, "0.375");
                d.Edit(722, "0.125");
                d.Edit(723, "0.625");
                d.Click(801);
                d.Click(735);
                d.Select(741, 2);
                d.Select(742, 1);
                d.Select(743, 1);
                d.Edit(744, "1.25");
                d.Edit(754, "35");
                d.Edit(747, "-1.5");
                d.Edit(757, "2.5");
                d.Edit(753, "0.375");
            } else {
                d.Select(704, 1);
                Check(Text(d.dialog, 705) == "link" && d.bodies[1].noCollapse == 0x8082 &&
                          d.bodies[1].mode == 2,
                      "reopen committed rigid body");
                d.Edit(718, "3.5");
                d.Click(801);
                Check(d.Row(741) == 1 && d.Row(742) == 2, "reopen compacted endpoints");
                Check(Text(d.dialog, 753) == "0.38",
                      "round angular spring to two decimals on reopen");
                d.Edit(746, "-1");
            }
            d.Close(IDOK);
            Check(messages.size() == 1, "physics edit save reminder");
        }
        ComparePhysics(port, original);
        Check(port.jointCount == 1 && port.jointTable[0].springs[5] == (pass == 0 ? 0.375f : 0.38f),
              "second commit reads displayed spring");
        Check(port.rigidCount == 3 && port.rigidTable[1].noCollapse == 0x7f7d &&
                  port.jointCount == 1 && port.jointTable[0].rigidA == 1 &&
                  port.jointTable[0].rigidB == 2,
              "commit in slot order, independent of combo row order");
        Check(world->getNumCollisionObjects() == bodies + 3 &&
                  world->getNumConstraints() == constraints + 1,
              "Bullet rebuild replaces existing bodies and constraints");
    }
    auto* previous = port.rigidTable;
    auto* links = port.jointTable;
    PhysicsDialog invalid(editors, false);
    invalid.joints[0].rigidB = -1;
    invalid.Click(IDOK);
    Check(IsWindow(invalid.dialog) && previous == port.rigidTable && links == port.jointTable &&
              world->getNumCollisionObjects() == bodies + 3 &&
              world->getNumConstraints() == constraints + 1,
          "invalid endpoint leaves model and world intact");
    invalid.Close(IDCANCEL);
}

void CompareMorphsAndDisplay(const mdl::ModelRecord& model, const mdl::ModelRecord& native) {
    Check(model.morphCount == native.morphCount && model.morph0Count == native.morph0Count &&
              model.boneMorphCount == native.boneMorphCount,
          "morph table sizes");
    for (unsigned i = 0; i < model.morph0Count; ++i) {
        const auto& a = model.morph0Table[i];
        const auto& b = native.morph0Table[i];
        Check(a.vertexIndex == b.vertexIndex && !std::memcmp(a.offset, b.offset, sizeof a.offset),
              "vertex morph base");
    }
    for (int i = 0; i < model.boneMorphCount; ++i)
        Check(model.boneMorphTable[i].boneIndex == native.boneMorphTable[i].boneIndex,
              "bone morph target order");
    for (unsigned i = 0; i < model.morphCount; ++i) {
        const auto& a = model.morphs[i];
        const auto& b = native.morphs[i];
        Check(a.offsetCount == b.offsetCount && a.boneCount == b.boneCount &&
                  a.groupCount == b.groupCount,
              "morph offsets");
        for (int j = 0; j < a.boneCount; ++j)
            Check(a.boneEntries[j].boneIndex == b.boneEntries[j].boneIndex, "bone morph remap");
        for (int j = 0; j < a.offsetCount; ++j)
            Check(a.vertexEntries[j].vertexIndex == b.vertexEntries[j].vertexIndex,
                  "vertex morph remap");
    }
    for (int family = 0; family < 5; ++family) {
        const int count = model.uvMorphCounts.byFamily[family];
        Check(count == native.uvMorphCounts.byFamily[family], "UV morph count");
        for (int i = 0; i < count; ++i) {
            const auto& a = model.uvMorphTables.byFamily[family][i];
            const auto& b = native.uvMorphTables.byFamily[family][i];
            Check(a.vertexIndex == b.vertexIndex &&
                      !std::memcmp(a.offset, b.offset, sizeof a.offset),
                  "UV morph base");
        }
    }
    Check(model.groupCount == native.groupCount &&
              model.facialFrameCount == native.facialFrameCount &&
              model.displayBoneCount == native.displayBoneCount,
          "display group counts");
    for (unsigned i = 0; i < model.facialFrameCount; ++i)
        Check(model.displayFrames[i].targetIndex == native.displayFrames[i].targetIndex,
              "morph display order");
}

void CompareSkeleton(const mdl::ModelRecord& model, const mdl::ModelRecord& native) {
    Check(model.boneCount == native.boneCount && model.maxBoneLayer == native.maxBoneLayer &&
              model.boneOrderCount == native.boneOrderCount &&
              model.ikChainCount == native.ikChainCount,
          "skeleton counts and layers");
    for (unsigned i = 0; i < model.boneCount; ++i) {
        const auto& a = model.boneTable[i];
        const auto& b = native.boneTable[i];
        Check(a.parent == b.parent && a.type == b.type && a.layer == b.layer &&
                  a.slotIndex == b.slotIndex && a.recomputeAfterIk == b.recomputeAfterIk &&
                  a.physicsPoseFrame == b.physicsPoseFrame,
              "bone binding and IK evaluation order");
    }
    for (unsigned i = 0; i < model.ikChainCount; ++i) {
        const auto& a = model.ikChains[i];
        const auto& b = native.ikChains[i];
        Check(a.boneIndex == b.boneIndex && a.targetBone == b.targetBone &&
                  a.linkCount == b.linkCount && a.iterations == b.iterations &&
                  a.maxAngle == b.maxAngle && std::equal(a.links, a.links + a.linkCount, b.links),
              "IK chain links, angle and iteration budget");
    }
}

void TestPartialLoad(Editors& editors) {
    auto& app = editors.App(false);
    auto* world = app.Physics()->world;
    const int bodies = world->getNumCollisionObjects();
    const int constraints = world->getNumConstraints();
    const auto* first = constraints ? world->getConstraint(0) : nullptr;
    auto* selected = app.SelectedModel();
    const auto path = editors.fixture.directory / L"truncated.pmx";
    const auto replacement = editors.fixture.directory / L"replacement.pmd";
    WriteComplexModel(path, true);
    std::filesystem::resize_file(path, std::filesystem::file_size(path) - 5);
    WriteModel(replacement);
    auto& slot = app.ModelSlot(4);
    const auto intact = [&]() {
        return world->getNumCollisionObjects() == bodies &&
               world->getNumConstraints() == constraints &&
               (!first || world->getConstraint(0) == first) && app.SelectedModel() == selected;
    };
    {
        PendingModel pending(slot);
        Check(!pending.Load(app, path.c_str()) && world->getNumCollisionObjects() == bodies + 4 &&
                  world->getNumConstraints() == constraints + 1,
              "fail halfway through the PMX joint table");
    }
    Check(!slot && intact(), "roll back only the incomplete PMX");
    {
        PendingModel pending(slot);
        auto* original = slot;
        Check(!pending.Load(app, path.c_str()), "reopen incomplete PMX");
        Check(std::filesystem::remove(path), "failure closes the model file");
        Check(pending.Load(app, replacement.c_str()) && slot == original && slot->rawVertices &&
                  !slot->pmxVertices && !slot->pmxTextBuffers[0] && !slot->rigidCount && intact(),
              "PMM retry loads a PMD in the same slot without stale PMX resources");
        pending.Commit();
    }
    Check(slot && slot->loadComplete, "publish replacement model");
    ClearModelSlot(slot);
    Check(!slot && intact(), "delete the replacement without changing the active model");
}

void TestPmxOwnership(Editors& editors) {
    auto& fixture = editors.fixture;
    auto& app = editors.App(false);
    auto* world = app.Physics()->world;
    const int objects = world->getNumCollisionObjects();
    const int constraints = world->getNumConstraints();
    const auto file = fixture.directory / L"physics.pmx";
    WriteComplexModel(file, true, true, 4, true);
    auto& model = fixture.LoadModelFile(file, 2, 3);
    {
        OriginalModelScene native(editors.binary, fixture, file, 1, true);
        CompareSkeleton(model, *native.model);
        CompareMorphsAndDisplay(model, *native.model);
        ComparePhysics(model, *native.model);
        editors.ReleaseTextures(*native.renderer);
    }
    app.SetSelectedModelSlot(2);
    Check(model.rigidCount == 4 && model.jointCount == 2, "load PMX physics for editing");
    const auto* bodyName = model.rigidTable[2].jpText;
    const auto* jointName = model.jointTable[1].jpText;
    PhysicsDialog d(editors, false);
    d.Select(704, 1);
    d.Click(706);
    d.Close(IDOK);
    Check(model.rigidCount == 3 && model.jointCount == 1 && model.jointTable[0].rigidB == 1 &&
              bodyName && model.rigidTable[1].jpText == bodyName && jointName &&
              model.jointTable[0].jpText == jointName && std::wstring(bodyName) == L"body" &&
              std::wstring(jointName) == L"spring",
          "transfer surviving PMX names when compacting body and constraint records");
    Check(world->getNumCollisionObjects() == objects + 3 &&
              world->getNumConstraints() == constraints + 1,
          "remove deleted PMX objects without disturbing the other model");
    PhysicsDialog clear(editors, false);
    for (int row = 2; row >= 0; --row) {
        clear.Select(704, row);
        clear.Click(706);
    }
    clear.Close(IDOK);
    Check(!model.rigidCount && !model.jointCount && world->getNumCollisionObjects() == objects &&
              world->getNumConstraints() == constraints,
          "clear PMX physics and retain other model");
    app.SetSelectedModelSlot(0);
}

using Path = std::filesystem::path;

std::string PmdBytes(const Path& path) {
    std::ifstream input(path, std::ios::binary);
    std::string bytes(std::istreambuf_iterator<char>(input), {});
    Check(bytes.size() > 1000 && bytes.substr(0, 3) == "Pmd", "enhanced PMD output");
    return bytes;
}

void ReadEnhancedPair(Editors& editors, const Path& directory) {
    auto& f = editors.fixture;
    auto& loaded = f.LoadModelFile(directory / L"original.pmd", 1, 2);
    OriginalModelScene original(editors.binary, f, directory / L"port.pmd", 1, true);
    ComparePhysics(loaded, *original.model);
    for (const auto* model : {&loaded, original.model.get()}) {
        Check(!std::strcmp(model->nameEn, "1234567890123456789") &&
                  !std::strcmp(model->commentEn, "line1\nline2") &&
                  !std::strcmp(model->boneTable[0].nameEn, "final") &&
                  !std::strcmp(model->displayBones[0].nameEn, "final"),
              "reload English model, bone and frame names");
        Check(!std::strcmp(model->pmdToonFileNames[9], "custom.bmp"),
              "reload custom toon filename");
        Check(model->rigidCount == 3 && !std::strcmp(model->rigidTable[1].name, "link") &&
                  model->rigidTable[1].boneIndex == 1 &&
                  model->rigidTable[1].noCollapse == 0x7f7d && model->rigidTable[1].mass == 3.5f &&
                  model->rigidTable[1].mode == 2 && model->rigidTable[1].friction == 0.625f &&
                  model->jointCount == 1 && model->jointTable[0].rigidA == 1 &&
                  model->jointTable[0].rigidB == 2 && model->jointTable[0].position[2] == -1 &&
                  model->jointTable[0].springs[5] == 0.38f,
              "reload edited rigid body and joint");
    }
    editors.ReleaseTextures(*original.renderer);
}

void TestSaveReload(Editors& editors, const Path& directory) {
    auto& port = editors.App(false);
    auto& original = editors.App(true);
    const auto nativeFile = directory / L"original.pmd";
    const auto portFile = directory / L"port.pmd";
    for (auto* app : {&port, &original}) {
        auto& model = *app->SelectedModel();
        auto& material = model.materials[0];
        swprintf_s(material.texturePath, L"%lsmy_diff.png", model.modelDirectory);
        swprintf_s(material.spherePath, L"%lsmap.sph", model.modelDirectory);
    }
    using Save = int(__thiscall*)(mdl::ModelRecord*, const wchar_t*, D3DRenderer*);
    Check(editors.binary.Function<Save>(x64 ? 0xB59B0 : 0x90230)(
              original.SelectedModel(), nativeFile.c_str(), original.Renderer()) == 0,
          "save original PMD");
    port.EnhancedModelDirty() = 1;
    port.SceneModified() = 0;
    SaveEnhancedModel(&port, portFile.c_str());
    Check(!port.EnhancedModelDirty() && port.SceneModified() &&
              portFile == port.SelectedModel()->path,
          "enhanced save state");
    const auto actual = PmdBytes(portFile);
    const auto expected = PmdBytes(nativeFile);
    if (actual != expected) {
        const auto mismatch =
            std::mismatch(actual.begin(), actual.end(), expected.begin(), expected.end());
        std::fprintf(stderr, "PMD mismatch at %zu of %zu / %zu bytes\n",
                     static_cast<std::size_t>(mismatch.first - actual.begin()), actual.size(),
                     expected.size());
    }
    Check(actual == expected, "edited PMD bytes match MMD");
    ReadEnhancedPair(editors, directory);
    std::printf("Edited PMD matches MMD (%zu bytes), both readers passed\n", actual.size());
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    try {
        Check((argc == 4 || argc == 6) && !std::wcscmp(argv[2], L"--original"),
              "expected resources and original MMD path");
        const auto resources = LoadLibraryExW(
            argv[1], nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
        Check(resources != nullptr, "load dialog resources");
        Check(SetWindowsHookExA(WH_CBT, CaptureMessage, nullptr, GetCurrentThreadId()) != nullptr,
              "observe enhanced model prompts");
        OriginalPhysicsModule image(std::filesystem::absolute(argv[3]));
        Fixture f(true);
        Check(f.ready, "create enhanced model fixture");
        f.LoadModel(0, 1);
        Editors editors(f, image, resources);
        auto directory = f.directory;
        if (argc == 6) {
            directory = std::filesystem::absolute(argv[5]);
            if (!std::wcscmp(argv[4], L"--peer")) {
                ReadEnhancedPair(editors, directory);
                return 0;
            }
            Check(!std::wcscmp(argv[4], L"--export"), "expected --peer or --export");
            std::filesystem::create_directories(directory);
            WriteBitmap(directory / L"custom.bmp", 0xff112233);
        }
        CompareSkeleton(*editors.App(false).SelectedModel(), *editors.App(true).SelectedModel());
        CompareMorphsAndDisplay(*editors.App(false).SelectedModel(),
                                *editors.App(true).SelectedModel());
        TestNames(editors);
        TestToon(editors);
        TestBodies(editors);
        TestJoints(editors);
        TestPhysicsCommit(editors);
        TestPartialLoad(editors);
        TestPmxOwnership(editors);
        TestSaveReload(editors, directory);
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
