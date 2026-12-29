#include <omp.h>
#include "original_camera.hpp"
#include "original_commands.hpp"
#include "animated_scene_fixture.hpp"
#include "mikudancestudio/menu_commands.h"
#include "../src/render/device_lifecycle.hpp"
#include "recording_context.hpp"

namespace {
constexpr bool x64 = sizeof(void*) == 8;
constexpr int kAccessory = 3;
constexpr UINT kRecordingSize = 64;

void PrepareProject(Fixture& f) {
    complexScene = true;
    SeedAnimatedScene(f, true);
    auto& app = *f.app;
    auto& parent = *app.ModelSlot(7);
    parent.boneSelection[1] = 1;
    parent.boneTable[1].trans[0] = 2.5f;
    RegisterSelectedBoneKeys(&parent, 24, 0);
    f.Pick(panel::kMainComboModel, 0);
    ApplyModelComboSelection(&app);
    auto& root = app.CameraKeys()[0];
    root.eye[1] = 10;
    root.distance = -38;
    auto& attached = app.CameraKeys()[24];
    attached.eye[2] = -32;
    attached.perspective = 0;
    app.state.playbackAlwaysOnOffMode = 0;
    app.LastRegisteredFrame() = 48;
    app.CurrentFrame() = 12;
    RefreshAfterFrameApply(&app);
    // A PMM stores pending pose edits independently of its animation keys.
    app.ModelSlot(0)->boneTable[1].trans[0] = 1.875f;
    app.ModelSlot(0)->morphs[1].value = .3125f;
    f.Save(L"playback.pmm");
}

struct Reference {
    OriginalPhysicsModule& image;
    MMDApp& app;
    using Scene = void(__thiscall*)(MMDAppState*);

    void SeekCamera() {
        image.Function<Scene>(x64 ? 0x59C30 : 0x2E640)(&app.state);
    }

    void Seek(int frame) {
        app.CurrentFrame() = frame;
        image.Function<Scene>(x64 ? 0x667E0 : 0x32FA0)(&app.state);
    }

    void Initialize() {
        image.Function<Scene>(x64 ? 0x69210 : 0x33A40)(&app.state);
    }

    void Loop(float seconds) {
        app.PlaybackStartSeconds() = app.PlaybackCursorSeconds() = seconds;
        app.PlaybackPhysicsMode() = app.SavedPlaybackPhysicsMode();
        Initialize();
        app.PlaybackClockAnchorLow() = app.TimeNowLow();
        app.PlaybackClockAnchorHigh() = app.TimeNowHigh();
        Advance(seconds);
    }

    void Stop(float seconds) {
        app.PlaybackCursorSeconds() = seconds;
        app.PlaybackActive() = 0;
        image.Function<Scene>(x64 ? 0x6A980 : 0x341E0)(&app.state);
        CheckDlgButton(app.MainWindow(), panel::kPlayButton, BST_UNCHECKED);
    }

    void LoadLight() {
        std::memcpy(app.state.reservedLightDirection, app.LightDirection(), sizeof(float) * 3);
        std::memcpy(app.state.reservedLightColor, app.LightColor(), sizeof(float) * 3);
    }

    void Advance(float seconds) {
        using Step = void(__thiscall*)(MMDAppState*, int);
        app.PlaybackCursorSeconds() = seconds;
        image.Function<Step>(x64 ? 0x69A20 : 0x175A0)(&app.state, 0);
    }

    void Pose() {
        // The PMD in slot 7 drives the PMX external parent, in reverse draw order.
        for (int pass : {0, 1}) {
            for (int slot : {7, 0}) {
                OriginalModelCalls model{image, app.ModelSlot(slot), app.Renderer()};
                model.Morph();
                model.Pose(pass, app.ModelSlots());
            }
        }
    }
};

void CompareTracks(MMDApp& a, MMDApp& b) {
    Check(a.PlaybackActive() == b.PlaybackActive() && a.CurrentFrame() == b.CurrentFrame() &&
              a.PlaybackPhysicsMode() == b.PlaybackPhysicsMode(), "playback and edit frame");
    Check(a.CameraParentModel() == b.CameraParentModel() &&
              a.CameraParentBone() == b.CameraParentBone() &&
              a.CameraPerspective() == b.CameraPerspective(),
          "camera binding");
    Near(a.CameraDistance(), b.CameraDistance(), "camera distance");
    Near(a.CameraFov(), b.CameraFov(), "camera FOV");
    Near(a.ShadowDistance(), b.ShadowDistance(), "shadow distance");
    Near(a.GravityMagnitude(), b.GravityMagnitude(), "gravity");
    Check(a.SelfShadowMode() == b.SelfShadowMode() && a.GravityNoise() == b.GravityNoise() &&
              a.GravityNoiseEnabled() == b.GravityNoiseEnabled(),
          "shadow and gravity modes");
    const auto& left = *a.AccessorySlot(kAccessory);
    const auto& right = *b.AccessorySlot(kAccessory);
    Check(left.visible == right.visible && left.shadowEnabled == right.shadowEnabled &&
              left.parentModel == right.parentModel && left.parentBone == right.parentBone,
          "accessory binding and visibility");
    Near(left.scale, right.scale, "accessory scale");
    Near(left.opacity, right.opacity, "accessory opacity");
    for (int axis = 0; axis < 3; ++axis) {
        Near(left.position[axis], right.position[axis], "accessory position");
        Near(left.rotation[axis], right.rotation[axis], "accessory rotation");
        Near(a.CameraPosition()[axis], b.CameraPosition()[axis], "camera position");
        Near(a.CameraRotation()[axis], b.CameraRotation()[axis], "camera rotation");
        Near(a.LightColor()[axis], b.state.reservedLightColor[axis], "light color");
        Near(a.LightDirection()[axis], b.state.reservedLightDirection[axis], "light direction");
        Near(a.GravityDirection()[axis], b.GravityDirection()[axis], "gravity direction");
    }
    if (a.PlaybackActive()) {
        Check(a.CameraTrackActive() == b.CameraTrackActive() &&
                  a.LightTrackActive() == b.LightTrackActive() &&
                  a.GravityTrackActive() == b.GravityTrackActive() &&
                  a.ShadowTrackActive() == b.ShadowTrackActive() &&
                  a.AccessoryTrackActive(kAccessory) == b.state.reservedAccessoryTrackActive[kAccessory],
              "active playback tracks");
        Check(a.CameraTrackCursor() == b.CameraTrackCursor() &&
                  a.LightTrackCursor() == b.LightTrackCursor() &&
                  a.GravityTrackCursor() == b.GravityTrackCursor() &&
                  a.ShadowTrackCursor() == b.ShadowTrackCursor() &&
                  a.AccessoryTrackCursor(kAccessory) == b.AccessoryTrackCursor(kAccessory),
              "timeline cursors");
    }
}

struct AccessorySubmission {
    D3DMATRIX placement{};
    D3DMATERIAL9 material{};
};

// The original mesh keeps its own device reference. Observe what the renderer
// sets immediately before DrawSubset, then forward to the same device.
struct AccessoryDevice : SnapshotDeviceFixture {
    MMDApp& app;
    mdl::AccessoryRecord& accessory;
    AccessorySubmission& submission;
    int worldWrites = 0;
    int materialWrites = 0;
    const bool memory;

    AccessoryDevice(Fixture& fixture, AccessorySubmission& output)
        : SnapshotDeviceFixture(fixture.device), app(*fixture.app),
          accessory(*app.AccessorySlot(kAccessory)), submission(output),
          memory(fixture.memoryDevice != nullptr) {
        app.Renderer()->device = this;
    }
    ~AccessoryDevice() { app.Renderer()->device = real; }
    HRESULT STDMETHODCALLTYPE SetRenderState(D3DRENDERSTATETYPE state, DWORD value) override {
        return memory ? S_OK : real->SetRenderState(state, value);
    }
    HRESULT STDMETHODCALLTYPE SetTextureStageState(DWORD stage, D3DTEXTURESTAGESTATETYPE state,
                                                   DWORD value) override {
        return memory ? S_OK : real->SetTextureStageState(stage, state, value);
    }
    HRESULT STDMETHODCALLTYPE SetTexture(DWORD stage, IDirect3DBaseTexture9* texture) override {
        return memory ? S_OK : real->SetTexture(stage, texture);
    }
    HRESULT STDMETHODCALLTYPE SetMaterial(const D3DMATERIAL9* material) override {
        ++materialWrites;
        submission.material = *material;
        return memory ? S_OK : real->SetMaterial(material);
    }
    HRESULT STDMETHODCALLTYPE SetTransform(D3DTRANSFORMSTATETYPE kind,
                                           const D3DMATRIX* matrix) override {
        if (kind == D3DTS_WORLD && ++worldWrites == 1)
            submission.placement = *matrix;
        return real->SetTransform(kind, matrix);
    }
};

void DrawOriginalAccessory(OriginalPhysicsModule& image, AccessoryDevice& capture) {
    auto& app = capture.app;
    auto& accessory = capture.accessory;
    D3DXMATRIX pose;
    D3DXMatrixIdentity(&pose);
    D3DVECTOR position{};
    if (accessory.parentModel >= 0) {
        const auto& bone = app.ModelSlot(accessory.parentModel)->boneTable[accessory.parentBone];
        std::memcpy(&pose, bone.matInit, sizeof pose);
        std::memcpy(&position, bone.position, sizeof position);
    }
    auto light = app.SceneLight();
    light.Diffuse.r = light.Diffuse.g = light.Diffuse.b = 10;
    light.Ambient.r -= .3f;
    light.Ambient.g -= .3f;
    light.Ambient.b -= .3f;
    capture.SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    capture.SetLight(0, &light);
#ifdef _WIN64
    using Draw = void (*)(mdl::AccessoryRecord*, D3DRenderer*, int, const D3DMATRIX*,
                          const D3DVECTOR*, IDirect3DTexture9*, float);
    image.Function<Draw>(0xDD350)(&accessory, app.Renderer(), 0, &pose, &position, nullptr, 0);
#else
    using Draw = void(__thiscall*)(mdl::AccessoryRecord*, D3DRenderer*, int, D3DMATRIX, D3DVECTOR,
                                   IDirect3DTexture9*, float);
    image.Function<Draw>(0xC4A10)(&accessory, app.Renderer(), 0, pose, position, nullptr, 0);
#endif
    capture.SetLight(0, &app.SceneLight());
}

std::vector<DWORD> Draw(Fixture& f, RenderTarget* target, OriginalPhysicsModule* native,
                        AccessorySubmission& submission) {
    auto& app = *f.app;
    if (target)
        InitRenderStates(&app);
    if (native)
        ApplyOriginalCamera(*native, app);
    else
        SetupFrameWorldTransform(&app);
    D3DXMATRIX world;
    Hr(f.device->GetTransform(D3DTS_WORLD, &world), "read world");
    for (int slot : {0, 7}) {
        auto* model = app.ModelSlot(slot);
        if (native)
            OriginalModelCalls{*native, model, app.Renderer()}.Skin(app, world);
        else
            UpdateModelVertexBuffers(&app, model, &world._11);
    }
    if (target) {
        Hr(f.device->SetRenderState(D3DRS_CULLMODE, D3DCULL_CCW), "cull");
        Hr(f.device->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, kBackground, 1, 0),
           "clear");
    }
    Hr(f.device->BeginScene(), "begin scene");
    if (target) {
        for (int slot : {0, 7}) {
            auto* model = app.ModelSlot(slot);
            if (native)
                OriginalModelCalls{*native, model, app.Renderer()}.Materials(app);
            else
                DrawModelMaterials(&app, model);
        }
    }
    if (app.AccessorySlot(kAccessory)->visible) {
        AccessoryDevice capture(f, submission);
        if (f.memoryDevice)
            f.memoryDevice->submittedTriangles = 0;
        if (native)
            DrawOriginalAccessory(*native, capture);
        else
            RenderAccessoriesFixed(&app);
        Check(capture.worldWrites == 2, "place and restore accessory");
        Check(capture.materialWrites == 1, "accessory material submission");
        if (f.memoryDevice)
            Check(f.memoryDevice->submittedTriangles == 2, "two-sided accessory draw");
        D3DMATRIX restored{};
        Hr(f.device->GetTransform(D3DTS_WORLD, &restored), "read restored world");
        Check(!std::memcmp(&restored, &world, sizeof world), "world after accessory");
    }
    Hr(f.device->EndScene(), "end scene");
    return target ? target->Pixels() : std::vector<DWORD>{};
}

void CheckCameraTracking(Fixture& port, Fixture& original, OriginalPhysicsModule& image) {
    using Center = CameraAttachmentReference;
    for (auto* app : {port.app.get(), original.app.get()}) {
        D3DXMATRIX basis;
        D3DXMatrixRotationY(&basis, .375f);
        app->CameraAttachmentBasis() = basis;
        app->CameraYaw() = -.4375f;
        app->CameraPitch() = .1875f;
        app->CameraRoll() = .125f;
        app->CameraPositionZ() = -32.25f;
        app->CameraParentModel() = 0;
        app->CameraParentBone() = 6;
        app->ModelSlot(7)->selectedBone = 1;
    }

    // Keep the saved basis and eye across transitions, as the editor does.
    const auto check = [&](int selection, bool track, bool playing, Center center, bool suppress) {
        for (auto* app : {port.app.get(), original.app.get()}) {
            app->CameraMode() = selection < 0;
            app->SetSelectedModelSlot(selection < 0 ? 0 : selection);
            app->state.followCameraEnabled = track;
            app->PlaybackActive() = playing;
            app->CameraReferenceMode() = center;
            app->CameraAttachmentTransformSuppressed() = suppress;
        }
        SetupFrameWorldTransform(port.app.get());
        ApplyOriginalCamera(image, *original.app);
        CompareCamera(port, original);
    };
    check(7, false, false, Center::SelectedBone, false);
    check(7, true, false, Center::ModelRoot, false);
    check(7, true, false, Center::SelectedBone, false);
    check(7, true, true, Center::SelectedBone, false);
    check(0, true, false, Center::None, false);
    check(-1, false, false, Center::None, false);
    check(0, true, false, Center::None, true);
    check(7, false, false, Center::ModelRoot, false);
    for (auto* app : {port.app.get(), original.app.get()})
        app->CameraParentModel() = -1;
    check(7, true, true, Center::None, false);
    check(-1, false, false, Center::None, false);
}

void CompareCameraPanel(HWND port, HWND original) {
    for (int id : {panel::kCameraRefModelCheckbox, panel::kCameraRefBoneCheckbox,
                   panel::kFollowCameraCheckbox, panel::kPerspectiveCheckbox})
        Check(IsDlgButtonChecked(port, id) == IsDlgButtonChecked(original, id),
              "camera option checkbox");
    for (int id : {panel::kMainComboNormal, panel::kBoneRegisterCombo}) {
        for (auto message : {CB_GETCOUNT, CB_GETCURSEL})
            Check(SendDlgItemMessageA(port, id, message, 0, 0) ==
                      SendDlgItemMessageA(original, id, message, 0, 0), "parent combo");
    }
    char actual[32]{}, expected[32]{};
    GetDlgItemTextA(port, panel::kFovEdit, actual, sizeof actual);
    GetDlgItemTextA(original, panel::kFovEdit, expected, sizeof expected);
    Check(!std::strcmp(actual, expected), "camera FOV text");
    Check(SendDlgItemMessageA(port, panel::kFovSlider, TBM_GETPOS, 0, 0) ==
              SendDlgItemMessageA(original, panel::kFovSlider, TBM_GETPOS, 0, 0), "camera FOV slider");
}

void CheckCameraCommands(Fixture& port, Fixture& original, Reference& reference) {
    auto& app = *port.app;
    auto& native = *original.app;
    ViewportQuads portQuads(app), nativeQuads(native);
    OriginalCommands commands(reference.image, native);
    const auto compare = [&] {
        Check(app.CameraMode() == native.CameraMode() &&
                  app.SelectedModelSlot() == native.SelectedModelSlot() &&
                  app.state.coordinateSystem == native.state.coordinateSystem &&
                  app.CameraReferenceMode() == native.CameraReferenceMode() &&
                  app.state.followCameraEnabled == native.state.followCameraEnabled &&
                  app.CameraAttachmentTransformSuppressed() == native.CameraAttachmentTransformSuppressed(),
              "camera tracking mode");
        Check(app.CameraParentModel() == native.CameraParentModel() &&
                  app.CameraParentBone() == native.CameraParentBone(), "camera parent");
        Check(!std::memcmp(app.CameraPosition(), native.CameraPosition(), 3 * sizeof(float)),
              "camera focus position");
        Check(!std::memcmp(app.CameraRotation(), native.CameraRotation(), 3 * sizeof(float)),
              "camera rotation angles");
        Check(app.ViewOffsetX() == native.ViewOffsetX() && app.ViewOffsetY() == native.ViewOffsetY() &&
                  app.CameraDistance() == native.CameraDistance(), "camera eye before drawing");
        Check(!std::memcmp(&app.CameraAttachmentBasis(), &native.CameraAttachmentBasis(),
                           sizeof(D3DMATRIX)), "camera basis before drawing");
        CompareCameraPanel(port.window, original.window);
        SetupFrameWorldTransform(&app);
        ApplyOriginalCamera(reference.image, native);
        CompareCamera(port, original);
    };
    const auto command = [&](int id, int row = -1) {
        if (row >= 0) {
            port.Pick(id, row);
            original.Pick(id, row);
            Check(SendDlgItemMessageA(port.window, id, CB_GETCURSEL, 0, 0) == row,
                  "camera command row");
        }
        const auto message = MAKEWPARAM(id, row < 0 ? BN_CLICKED : CBN_SELCHANGE);
        CommandDispatch(row < 0 ? nullptr : GetDlgItem(port.window, id), message);
        commands.Dispatch(message, row < 0 ? nullptr : GetDlgItem(original.window, id));
        compare();
    };
    const auto toggle = [&](int id, bool checked) {
        for (auto window : {port.window, original.window})
            CheckDlgButton(window, id, checked ? BST_CHECKED : BST_UNCHECKED);
        command(id);
    };
    for (auto* side : {&app, &native}) {
        side->CurrentFrame() = 24;
        side->PlaybackActive() = 0;
        side->state.followCameraEnabled = 0;
        side->state.coordinateSystem = ViewportCoordinates::Accessory;
        side->ModelSlot(0)->selectedBone = 1;
        side->CameraDistance() = -45.0f;
    }
    const int pmx = app.ModelSlot(0)->comboSelIndex;
    const int pmd = app.ModelSlot(7)->comboSelIndex;
    command(panel::kMainComboNormal, pmx);
    command(panel::kBoneRegisterCombo, 1);
    command(panel::kMainComboNormal, pmd);
    command(panel::kBoneRegisterCombo, 1);
    for (auto* side : {&app, &native}) {
        auto& bone = side->ModelSlot(7)->boneTable[side->CameraParentBone()];
        D3DXMATRIX transform;
        D3DXMatrixRotationY(&transform, 0.735f);
        transform._41 = 3.71f;
        transform._42 = -0.03f;
        transform._43 = 1.69f;
        std::memcpy(bone.matInit, &transform, sizeof transform);
        bone.position[0] = 2.72f;
        bone.position[1] = 0.175f;
        bone.position[2] = 0.83f;
    }
    command(panel::kMainComboNormal, 0);
    command(panel::kResetCameraButton);
    for (int id = panel::kViewFrontButton; id <= panel::kViewBottomButton; ++id)
        command(id);
    command(panel::kMainComboModel, pmx);
    toggle(panel::kCameraRefModelCheckbox, true);
    toggle(panel::kCameraRefBoneCheckbox, true);
    toggle(panel::kCameraRefBoneCheckbox, false);
    toggle(panel::kFollowCameraCheckbox, true);
    command(panel::kViewRightButton);
    command(panel::kMainComboModel, pmd);
    toggle(panel::kCameraRefBoneCheckbox, true);
    for (int id = panel::kViewFrontButton; id <= panel::kViewBottomButton; ++id)
        command(id);
    command(MDS_CMD_TOGGLE_CAMERA_TRACKING);
    command(MDS_CMD_TOGGLE_CAMERA_TRACKING);
    command(panel::kMainComboModel, pmx);
    toggle(panel::kFollowCameraCheckbox, false);
    app.SelectedModel()->selectedBone = native.SelectedModel()->selectedBone = -1;
    toggle(panel::kCameraRefModelCheckbox, true);
    toggle(panel::kCameraRefBoneCheckbox, true);
    command(panel::kMainComboModel, 0);

    // A seek matches the last row with either name, even if hidden bones
    // and duplicate display names make the row differ from the bone index.
    for (auto* side : {&app, &native}) {
        side->CurrentFrame() = 24;
        Check(side->CameraParentModel() == 0, "camera returned to its PMX parent");
        auto& bone = side->ModelSlot(0)->boneTable[side->CameraKeys()[24].parentBone];
        strcpy_s(bone.nameEn, "Tracked bone");
        const HWND combo = GetDlgItem(side->MainWindow(), panel::kBoneRegisterCombo);
        SendMessageA(combo, CB_RESETCONTENT, 0, 0);
        for (const char* name : {bone.name, bone.nameEn, bone.nameEn})
            SendMessageA(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
    }
    ReloadModels(&app);
    reference.SeekCamera();
    compare();
    Check(SendDlgItemMessageA(port.window, panel::kBoneRegisterCombo, CB_GETCURSEL, 0, 0) == 2,
          "last matching parent row");
}

void ComparePlayback(MMDApp& app, MMDApp& native) {
    Check(app.PlaybackActive() == native.PlaybackActive() &&
              app.PlaybackStartsAtCurrentFrame() == native.PlaybackStartsAtCurrentFrame() &&
              app.PlaybackLoopEnabled() == native.PlaybackLoopEnabled() &&
              app.state.moveToPlaybackCursorOnStop == native.state.moveToPlaybackCursorOnStop,
          "playback options");
    Check(app.PlaybackCursorSeconds() == native.PlaybackCursorSeconds() &&
              app.PlaybackStartSeconds() == native.PlaybackStartSeconds() &&
              app.PlaybackEndSeconds() == native.PlaybackEndSeconds(), "playback times");
    Check(app.PlaybackClockAnchorLow() == native.PlaybackClockAnchorLow() &&
              app.PlaybackClockAnchorHigh() == native.PlaybackClockAnchorHigh(), "playback clock");
    Check(app.CurrentFrame() == native.CurrentFrame() &&
              app.state.timelineStartFrame == native.state.timelineStartFrame, "stop frame");
    for (int id : {panel::kPlayButton, panel::kPlaybackLoopCheckbox, panel::kPlaybackReturnCheckbox,
                   panel::kPlaybackFromCurrentCheckbox})
        Check(IsDlgButtonChecked(app.MainWindow(), id) == IsDlgButtonChecked(native.MainWindow(), id),
              "playback check state");
    for (int id : {panel::kPlayStartFrameEdit, panel::kPlayStopFrameEdit, panel::kUndoButton,
                   panel::kRedoButton, panel::kPasteButton, panel::kReversePasteButton})
        Check(IsWindowEnabled(GetDlgItem(app.MainWindow(), id)) ==
                  IsWindowEnabled(GetDlgItem(native.MainWindow(), id)), "playback controls");
}

template <class Evaluate>
void CheckPlayback(Fixture& port, Fixture& original, Reference& reference, Evaluate evaluate) {
    auto& app = *port.app;
    auto& native = *original.app;
    OriginalCommands commands(reference.image, native);
    const auto click = [&](int id) {
        for (HWND window : {port.window, original.window})
            CheckDlgButton(window, id, IsDlgButtonChecked(window, id) ? BST_UNCHECKED : BST_CHECKED);
        const auto message = MAKEWPARAM(id, BN_CLICKED);
        CommandDispatch(nullptr, message);
        commands.Dispatch(message);
        ComparePlayback(app, native);
    };
    const auto range = [&](unsigned first, unsigned last) {
        for (HWND window : {port.window, original.window}) {
            SetDlgItemInt(window, panel::kPlayStartFrameEdit, first, FALSE);
            SetDlgItemInt(window, panel::kPlayStopFrameEdit, last, FALSE);
        }
    };
    // Cross the low 32-bit counter wrap during playback.
    const auto clock = [&](unsigned tick) {
        const auto now = 0x1FFFFFF80ULL + tick;
        for (auto* scene : {&app, &native}) {
            scene->TimeNowLow() = static_cast<std::uint32_t>(now);
            scene->TimeNowHigh() = static_cast<std::uint32_t>(now >> 32);
            scene->MilliToSec() = .001f;
        }
    };
    const auto advance = [&](unsigned tick, float seconds) {
        clock(tick);
        PlaybackCatchup(&app, 0);
        reference.Advance(seconds);
        ComparePlayback(app, native);
        evaluate();
    };
    const auto loop = [&](unsigned tick) {
        clock(tick);
        PlaybackCatchup(&app, 0);
        reference.Loop(6.0f / 30);
        ComparePlayback(app, native);
        evaluate();
    };
    const auto finish = [&](unsigned tick) {
        clock(tick);
        PlaybackCatchup(&app, 0);
        reference.Stop(2.2f);
        ComparePlayback(app, native);
        Check(!app.PlaybackActive() && !IsDlgButtonChecked(port.window, panel::kPlayButton),
              "automatic stop releases the play button");
        evaluate();
    };

    range(6, 48);
    click(panel::kPlaybackFromCurrentCheckbox);
    click(panel::kPlaybackLoopCheckbox);
    click(panel::kPlaybackReturnCheckbox);
    clock(0);
    click(panel::kPlayButton);
    Check(app.PlaybackActive() && app.PlaybackStartSeconds() == 0, "play from edit frame");
    for (unsigned sample = 0; sample <= 192; ++sample) {
        const unsigned ms = sample * 1000 / 120;
        advance(ms, ms * .001f);
    }
    loop(1601);
    advance(2101, .7f);
    click(panel::kPlayButton);
    Check(!app.PlaybackActive() && app.CurrentFrame() > 0, "stop at the cursor");
    evaluate();

    const auto stopped = app.CurrentFrame();
    port.Save(L"stopped.pmm");
    const auto saved = port.directory / L"original.pmm";
    wcscpy_s(native.state.envFileName, saved.c_str());
    reference.image.Function<Reference::Scene>(x64 ? 0x750A0 : 0x1B080)(&native.state);
    Check(std::filesystem::file_size(saved) > 1000, "save stopped scene in MMD");

    // Discard the live options, then read each writer's output on the opposite side.
    range(1, 2);
    click(panel::kPlaybackFromCurrentCheckbox);
    click(panel::kPlaybackLoopCheckbox);
    click(panel::kPlaybackReturnCheckbox);
    port.Reload(L"original.pmm");
    g_Block = &native;
    original.Reload((port.directory / L"stopped.pmm").c_str());
    g_Block = &app;
    reference.LoadLight();
    Check(app.CurrentFrame() == stopped && !app.PlaybackActive() &&
              app.PlaybackStartsAtCurrentFrame() && app.PlaybackLoopEnabled() &&
              app.state.moveToPlaybackCursorOnStop, "reload stopped frame and options");
    for (HWND window : {port.window, original.window}) {
        Check(GetDlgItemInt(window, panel::kPlayStartFrameEdit, nullptr, FALSE) == 6 &&
                  GetDlgItemInt(window, panel::kPlayStopFrameEdit, nullptr, FALSE) == 48,
              "reload playback range");
        for (int id : {panel::kPlaybackLoopCheckbox, panel::kPlaybackReturnCheckbox,
                       panel::kPlaybackFromCurrentCheckbox})
            Check(IsDlgButtonChecked(window, id) == BST_CHECKED, "reload playback checkboxes");
    }
    evaluate();
    clock(3000);
    click(panel::kPlayButton);
    const float start = static_cast<float>(stopped) / 30;
    advance(3000, start);
    advance(3500, start + .5f);
    loop(4000);
    advance(5000, 1.2f);
    click(panel::kPlaybackLoopCheckbox);
    click(panel::kPlaybackReturnCheckbox);
    finish(6000);
    Check(app.CurrentFrame() == stopped, "restore edit frame at end");

    click(panel::kPlaybackFromCurrentCheckbox);
    click(panel::kPlaybackReturnCheckbox);
    range(6, 0);
    clock(7000);
    click(panel::kPlayButton);
    Check(app.PlaybackStartSeconds() == .2f && app.PlaybackEndSeconds() == 1.6f,
          "explicit start and implicit last registered frame");
    advance(7000, .2f);
    advance(8000, 1.2f);
    finish(9000);
    Check(app.CurrentFrame() == 66 && app.state.timelineStartFrame == 60,
          "stop follows the elapsed time beyond the last key");
}

void CheckEncoderAbort(Fixture& port, RenderTarget* target) {
    auto& app = *port.app;
    auto& recorder = *app.Recorder();
    const int editFrame = app.CurrentFrame();
    if (target)
        Hr(port.device->SetRenderTarget(0, target->previous.p), "bind project swap chain");
    StartAviRecordWindow(&app);
    Check(app.RecordingWindow() && recorder.framePush && app.CurrentFrame() == 0,
          "preview loaded project at first output frame");
    if (target) {
        FrameDriver(&app);
        FrameDriver(&app);
        Check(app.FrameStepPlayback() && app.state.recordedFrameCount == 1 && WaitForRecordedFrame(app),
              "the preview precedes the first encoded frame");
    } else {
        BeginAviPlayback(app);
    }
    {
        Com<IMediaEventSink> sink;
        Hr(recorder.graph->QueryInterface(IID_PPV_ARGS(&sink.p)), "project graph event sink");
        Hr(sink.p->Notify(EC_ERRORABORT, E_FAIL, 0), "simulate an encoder abort");
    }
    if (target)
        FrameDriver(&app);
    else
        Check(!WaitForRecordedFrame(app), "encoder failure before the first frame");
    Check(!app.RecordingWindow() && !recorder.graph && app.CurrentFrame() == editFrame &&
              !app.CaptureReadbackPixels() && !app.CaptureSystemSurface() && !app.CaptureRenderTarget(),
          "encoder failure releases the graph and restores the project");

    if (target)
        Hr(port.device->SetRenderTarget(0, target->color.p), "bind comparison target");
}

template <class Evaluate>
void CheckRecording(Fixture& port, RenderTarget* target, Reference& reference, Evaluate evaluate,
                    int fps, int sampleCount) {
    RegisterRecordingWindow();
    auto& app = *port.app;
    auto& native = reference.app;
    for (auto* scene : {&app, &native}) {
        scene->RenderWidth() = scene->RenderHeight() = kRecordingSize;
        auto& renderer = *scene->Renderer();
        renderer.screenWidth = renderer.screenHeight = kRecordingSize;
        renderer.aspectRatio = 1.0f;
        renderer.backbufferFormat = D3DFMT_A8R8G8B8;
        renderer.multisampleAvailable = 1;
    }
    DShowRecorder recorder{};
    BYTE ready = 1;
    app.Recorder() = &recorder;
    app.RecordingCompletionFlag() = &ready;
    const auto path = port.directory / L"playback.avi";
    wcscpy_s(app.AviOutputPath(), 256, path.c_str());
    app.AviRecordFps() = static_cast<float>(fps);
    app.AviRecordStartFrame() = 0;
    app.AviRecordEndFrame() = 48;
    app.AviIncludeWave() = 0;
    app.state.moveToPlaybackCursorOnStop = 0;
    const int editFrame = app.CurrentFrame();
    CheckEncoderAbort(port, target);
    StartAviRecordWindow(&app);
    Check(app.RecordingWindow() && recorder.framePush, "start project recording");
    reference.Seek(0);
    BeginAviPlayback(app);
    native.CurrentFrame() = editFrame;
    native.FrameStepPlayback() = native.PlaybackActive() = 1;
    native.PlaybackStartSeconds() = native.PlaybackCursorSeconds() = 0;
    native.PlaybackEndSeconds() = 48.0f / 30;
    reference.Initialize();

    std::vector<std::vector<DWORD>> frames;
    for (int frame = 0; frame < sampleCount; ++frame) {
        // At 24 and 60 fps the timeline increment is exactly 1.25 and 0.5 respectively.
        const float seconds = static_cast<float>(frame * 30) / fps / 30;
        if (frame)
            reference.Advance(seconds);
        Check(app.FrameStepPlayback() && app.PlaybackCursorSeconds() == seconds,
              "project recording cursor");
        auto pixels = evaluate();
        if (target) {
            frames.push_back(std::move(pixels));
            Hr(port.device->StretchRect(target->color.p, nullptr, target->previous.p, nullptr,
                                        D3DTEXF_NONE), "copy rendered image to swap chain");
            Check(RecordingReadbackPass(&app), "submit project frame");
        }
        PlaybackCatchup(&app, 0);
    }
    Check(!app.PlaybackActive() && !app.FrameStepPlayback() && !app.RecordingWindow() &&
              !recorder.graph && !recorder.framePush && !app.CaptureReadbackPixels() &&
              !app.CaptureRenderTarget() && !app.CaptureSystemSurface() && ready &&
              app.CurrentFrame() == editFrame &&
              IsWindowEnabled(GetDlgItem(port.window, panel::kPlayButton)),
          "project recording restores editor and releases capture resources");
    app.Recorder() = nullptr;
    app.RecordingCompletionFlag() = nullptr;
    ReleaseDeviceSurfaces(app);
    if (target) {
        CheckRecordedVideo(path, kRecordingSize, kRecordingSize, sampleCount,
                           [&](LONG frame, LONG x, LONG y) {
                               return frames[frame][y * kRecordingSize + x];
                           });
        std::printf("%d AVI frames at %d fps matched the original scene render in RGB\n",
                    sampleCount, fps);
    }
}

int Run(OriginalPhysicsModule& image, bool numericOnly, int recordingFps) {
    const bool recording = recordingFps != 0;
    InitCommonControls();
    Fixture port(numericOnly);
    Fixture native(numericOnly);
    if (!port.ready || !native.ready)
        return 77;
    for (auto* f : {&port, &native}) {
        D3DCAPS9 caps{};
        Hr(f->device->GetDeviceCaps(&caps), "device caps");
        if (!numericOnly && caps.DeviceType == D3DDEVTYPE_NULLREF)
            return 77;
        f->renderer->maxAnisotropy = caps.MaxAnisotropy;
        f->renderer->standardEffectAvailable = 0;
        DestroyWindow(GetDlgItem(f->window, panel::kFovSlider));
        const auto slider = CreateWindowA(TRACKBAR_CLASSA, "", WS_CHILD, 0, 0, 80, 20, f->window,
                                          reinterpret_cast<HMENU>(static_cast<INT_PTR>(panel::kFovSlider)),
                                          GetModuleHandleW(nullptr), nullptr);
        Check(slider != nullptr, "camera FOV control");
        SendMessageA(slider, TBM_SETRANGE, FALSE, MAKELPARAM(1, 125));
    }
    image.RenderWorkers(1);
    auto& app = *port.app;
    auto& expected = *native.app;
    g_Block = &app;
    PrepareProject(port);
    std::unique_ptr<SharedToons> portToons, originalToons;
    if (!numericOnly) {
        portToons = std::make_unique<SharedToons>(port);
        originalToons = std::make_unique<SharedToons>(native);
    }
    port.Reload(L"playback.pmm");
    g_Block = &expected;
    native.Reload((port.directory / L"playback.pmm").c_str());
    g_Block = &app;
    Reference reference{image, expected};
    for (auto* scene : {&app, &expected}) {
        const auto* accessory = scene->AccessorySlot(kAccessory);
        Check(accessory && accessory->mesh && accessory->materialCount == 1,
              "reload two-sided accessory mesh and material");
    }
    Check(app.CameraMode() && !app.PlaybackPhysicsMode() && app.CurrentFrame() == 12,
          "loaded camera scene");
    Check(app.ModelSlot(7)->comboSelIndex2 < app.ModelSlot(0)->comboSelIndex2,
          "evaluate the parent PMD before the child PMX");
    Near(app.ModelSlot(0)->boneTable[1].trans[0], 1.875f, "live translation before first seek");
    Near(app.ModelSlot(0)->morphs[1].value, .3125f, "live morph before first seek");
    reference.LoadLight();
    std::unique_ptr<RenderTarget> portTarget, nativeTarget;
    if (!numericOnly) {
        const UINT size = recording ? kRecordingSize : 256;
        portTarget = std::make_unique<RenderTarget>(port.device, size);
        nativeTarget = std::make_unique<RenderTarget>(native.device, size);
    }
    std::vector<std::uint64_t> images;
    int samples = 0;
    int accessoryDraws = 0;
    const auto compareFrame = [&] {
        CompareCameraPanel(port.window, native.window);
        for (int slot : {0, 7}) {
            auto& model = *app.ModelSlot(slot);
            auto& originalModel = *expected.ModelSlot(slot);
            for (unsigned i = 0; i < model.morphCount; ++i)
                Near(model.morphs[i].value, originalModel.morphs[i].value, "morph weight");
        }
        std::memcpy(expected.LightDirection(), expected.state.reservedLightDirection,
                    sizeof(float) * 3);
        std::memcpy(expected.LightColor(), expected.state.reservedLightColor, sizeof(float) * 3);
        expected.ApplyTimelineLightState();
        AccessorySubmission left, right;
        auto pixels = Draw(port, portTarget.get(), nullptr, left);
        auto original = Draw(native, nativeTarget.get(), &image, right);
        Check(!std::memcmp(&left.placement, &right.placement, sizeof left.placement),
              "accessory draw transform differs from MMD");
        Check(!std::memcmp(&left.material, &right.material, sizeof left.material),
              "accessory material differs from MMD");
        if (app.AccessorySlot(kAccessory)->visible)
            ++accessoryDraws;
        CompareCamera(port, native);
        for (int slot : {0, 7}) {
            const auto& model = *app.ModelSlot(slot);
            const auto& originalModel = *expected.ModelSlot(slot);
            // Skinning rebuilds the working positions and UVs from the current morph weights.
            SameRenderModel(model, originalModel);
            Check(Buffer(model.vertexBuffer) == Buffer(originalModel.vertexBuffer),
                  "skinned vertices");
            Check(Buffer(model.vertexBuffer2) == Buffer(originalModel.vertexBuffer2),
                  "outline vertices");
        }
        ++samples;
        if (numericOnly)
            return original;
        const Difference difference(pixels, original);
        if (difference.pixels)
            std::fprintf(stderr, "sample %zu, different pixels %u, max %u\n", images.size(),
                         difference.pixels, difference.maximum);
        Check(!difference.pixels, "rendered PMX, PMD and accessory image");
        images.push_back(Digest(pixels));
        return original;
    };
    const auto evaluate = [&] {
        CompareTracks(app, expected);
        app.state.messageSeen = 1;
        PhysicsFrame(&app, 0);
        reference.Pose();
        const auto& link = app.ModelSlot(0)->boneOrderTable[0];
        const auto& originalLink = expected.ModelSlot(0)->boneOrderTable[0];
        Check(link.linkedModel == originalLink.linkedModel &&
                  link.linkedBone == originalLink.linkedBone &&
                  link.windowStart == originalLink.windowStart &&
                  link.windowEnd == originalLink.windowEnd &&
                  app.ModelSlot(0)->ikChains[0].enabled ==
                      expected.ModelSlot(0)->ikChains[0].enabled,
              "external parent interval and IK switch");
        return compareFrame();
    };
    if (recording) {
        const int sampleCount = (49 * recordingFps + 29) / 30;
        CheckRecording(port, portTarget.get(), reference, evaluate, recordingFps, sampleCount);
        const int firstVisibleSample = (24 * recordingFps + 29) / 30;
        Check(samples == sampleCount && accessoryDraws == sampleCount - firstVisibleSample,
              "complete project recording with an animated accessory");
    } else {
        // The frame driver first draws the pending edits, then updates model poses.
        compareFrame();
        evaluate();
        for (int frame : {0, 12, 24, 48, 36, 23, 11, 0}) {
            app.CurrentFrame() = frame;
            RefreshAfterFrameApply(&app);
            reference.Seek(frame);
            evaluate();
        }

        CheckPlayback(port, native, reference, evaluate);
        Check(samples == 215, "load, seeks, playback, loop, stop, reload and replay");
        Check(accessoryDraws == 104, "accessory visibility across playback and reload");
        CheckCameraTracking(port, native, image);
        CheckCameraCommands(port, native, reference);
    }
    Check(!dialogs, "no unexpected project dialogs");
    std::printf("%d pose and skinning comparisons, %d accessory draws\n", samples, accessoryDraws);
    if (numericOnly)
        return 0;
    std::sort(images.begin(), images.end());
    const auto distinct = std::unique(images.begin(), images.end()) - images.begin();
    std::printf("%zu pixel comparisons, %td distinct images\n", images.size(), distinct);
    Check(distinct >= 5, "camera and deformation must produce distinct visible frames");
    return 0;
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    try {
        const bool numericOnly = argc > 3 && !std::wcscmp(argv[argc - 1], L"--numeric");
        const int count = argc - (numericOnly ? 1 : 0);
        const bool recording = (count == 6 || count == 8) && !std::wcscmp(argv[3], L"--avi");
        Check((count == 3 || recording) && !std::wcscmp(argv[1], L"--original"),
              "expected --original executable [--avi application filter [--fps 24|60]] [--numeric]");
        int fps = recording ? 30 : 0;
        if (count == 8) {
            Check(!std::wcscmp(argv[6], L"--fps") &&
                      (!std::wcscmp(argv[7], L"24") || !std::wcscmp(argv[7], L"60")),
                  "expected --fps 24 or --fps 60");
            fps = _wtoi(argv[7]);
        }
        SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
        std::setvbuf(stdout, nullptr, _IONBF, 0);
        omp_set_dynamic(0);
        omp_set_num_threads(1);
        OriginalPhysicsModule binary(argv[2]);
        RecordingContext context;
        if (recording)
            context.Activate(argv[4], argv[5]);
        const auto hook =
            SetWindowsHookExW(WH_CBT, CloseUnexpectedDialog, nullptr, GetCurrentThreadId());
        const int result = Run(binary, numericOnly, fps);
        UnhookWindowsHookEx(hook);
        return result;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "project playback: %s\n", e.what());
        return 1;
    }
}
