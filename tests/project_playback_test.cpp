#include <omp.h>
#include "original_camera.hpp"
#include "animated_scene_fixture.hpp"

namespace {
constexpr bool x64 = sizeof(void*) == 8;
constexpr int kAccessory = 3;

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

    void Seek(int frame) {
        using SeekAccessory = void(__thiscall*)(MMDAppState*, int);
        app.CurrentFrame() = frame;
        for (auto* model : app.state.modelSlots)
            if (model)
                OriginalModelCalls{image, model, app.Renderer()}.Seek(frame);
        image.Function<Scene>(x64 ? 0x59C30 : 0x2E640)(&app.state);
        image.Function<Scene>(x64 ? 0x5BA90 : 0x11070)(&app.state);
        image.Function<Scene>(x64 ? 0x5CAF0 : 0x11B90)(&app.state);
        image.Function<Scene>(x64 ? 0x5D320 : 0x12330)(&app.state);
        image.Function<SeekAccessory>(x64 ? 0x5E150 : 0x13120)(&app.state, kAccessory);
    }

    void Start(float seconds) {
        app.PlaybackActive() = 1;
        app.PlaybackCursorSeconds() = seconds;
        image.Function<Scene>(x64 ? 0x69210 : 0x33A40)(&app.state);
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
        Check(a.CameraTrackCursor() == b.CameraTrackCursor() &&
                  a.LightTrackCursor() == b.LightTrackCursor() &&
                  a.GravityTrackCursor() == b.GravityTrackCursor() &&
                  a.ShadowTrackCursor() == b.ShadowTrackCursor() &&
                  a.AccessoryTrackCursor(kAccessory) == b.AccessoryTrackCursor(kAccessory),
              "timeline cursors");
    }
}

std::vector<DWORD> Draw(Fixture& f, RenderTarget* target, OriginalPhysicsModule* native) {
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
    if (!target)
        return {};
    Hr(f.device->SetRenderState(D3DRS_CULLMODE, D3DCULL_CCW), "cull");
    Hr(f.device->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, kBackground, 1, 0), "clear");
    Hr(f.device->BeginScene(), "begin scene");
    for (int slot : {0, 7}) {
        auto* model = app.ModelSlot(slot);
        if (native)
            OriginalModelCalls{*native, model, app.Renderer()}.Materials(app);
        else
            DrawModelMaterials(&app, model);
    }
    Hr(f.device->EndScene(), "end scene");
    return target->Pixels();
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

int Run(OriginalPhysicsModule& image, bool numericOnly) {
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
    Check(app.CameraMode() && !app.PlaybackPhysicsMode() && app.CurrentFrame() == 12,
          "loaded camera scene");
    Check(app.ModelSlot(7)->comboSelIndex2 < app.ModelSlot(0)->comboSelIndex2,
          "evaluate the parent PMD before the child PMX");
    Near(app.ModelSlot(0)->boneTable[1].trans[0], 1.875f, "live translation before first seek");
    Near(app.ModelSlot(0)->morphs[1].value, .3125f, "live morph before first seek");
    std::memcpy(expected.state.reservedLightDirection, expected.LightDirection(),
                sizeof(float) * 3);
    std::memcpy(expected.state.reservedLightColor, expected.LightColor(), sizeof(float) * 3);
    std::unique_ptr<RenderTarget> portTarget, nativeTarget;
    if (!numericOnly) {
        portTarget = std::make_unique<RenderTarget>(port.device, 256);
        nativeTarget = std::make_unique<RenderTarget>(native.device, 256);
    }
    std::vector<std::uint64_t> images;
    int samples = 0;
    const auto compareFrame = [&] {
        for (int slot : {0, 7}) {
            auto& model = *app.ModelSlot(slot);
            auto& originalModel = *expected.ModelSlot(slot);
            SameRenderModel(model, originalModel);
            for (unsigned i = 0; i < model.morphCount; ++i)
                Near(model.morphs[i].value, originalModel.morphs[i].value, "morph weight");
        }
        std::memcpy(expected.LightDirection(), expected.state.reservedLightDirection,
                    sizeof(float) * 3);
        std::memcpy(expected.LightColor(), expected.state.reservedLightColor, sizeof(float) * 3);
        expected.ApplyTimelineLightState();
        auto pixels = Draw(port, portTarget.get(), nullptr);
        auto original = Draw(native, nativeTarget.get(), &image);
        CompareCamera(port, native);
        for (int slot : {0, 7}) {
            const auto& model = *app.ModelSlot(slot);
            const auto& originalModel = *expected.ModelSlot(slot);
            Check(Buffer(model.vertexBuffer) == Buffer(originalModel.vertexBuffer),
                  "skinned vertices");
            Check(Buffer(model.vertexBuffer2) == Buffer(originalModel.vertexBuffer2),
                  "outline vertices");
        }
        ++samples;
        if (numericOnly)
            return;
        const Difference difference(pixels, original);
        if (difference.pixels)
            std::fprintf(stderr, "sample %zu, different pixels %u, max %u\n", images.size(),
                         difference.pixels, difference.maximum);
        Check(!difference.pixels, "rendered PMX and PMD image");
        images.push_back(Digest(pixels));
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
        compareFrame();
    };
    // The frame driver first draws the pending edits, then updates model poses.
    compareFrame();
    evaluate();
    for (int frame : {0, 12, 24, 48, 36, 23, 11, 0}) {
        app.CurrentFrame() = frame;
        RefreshAfterFrameApply(&app);
        reference.Seek(frame);
        evaluate();
    }

    app.PlaybackActive() = 1;
    app.PlaybackStartSeconds() = app.PlaybackCursorSeconds() = 0;
    app.PlaybackClockAnchorLow() = app.PlaybackClockAnchorHigh() = app.TimeNowHigh() = 0;
    app.MilliToSec() = 1.0f / 120;
    app.PlaybackEndSeconds() = 192 * app.MilliToSec();
    UpdateBoneFrames(&app);
    reference.Start(0);
    for (int tick = 0; tick <= 192; ++tick) {
        app.TimeNowLow() = tick;
        PlaybackCatchup(&app, 0);
        reference.Advance(tick * app.MilliToSec());
        evaluate();
    }
    app.PlaybackLoopEnabled() = 1;
    SetDlgItemInt(port.window, panel::kPlayStartFrameEdit, 6, FALSE);
    app.TimeNowLow() = 193;
    PlaybackCatchup(&app, 0);
    reference.Start(6.0f / 30);
    reference.Advance(6.0f / 30);
    Check(app.PlaybackActive() && app.PlaybackClockAnchorLow() == 193, "loop clock restart");
    evaluate();
    CheckCameraTracking(port, native, image);
    Check(!dialogs, "no unexpected project dialogs");
    Check(samples == 204, "load, pose, seeks, continuous playback and loop");
    std::printf("%d model pose and skinning comparisons\n", samples);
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
        const bool numericOnly = argc == 4 && !std::wcscmp(argv[3], L"--numeric");
        Check((argc == 3 || numericOnly) && !std::wcscmp(argv[1], L"--original"),
              "expected --original executable [--numeric]");
        SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
        std::setvbuf(stdout, nullptr, _IONBF, 0);
        omp_set_dynamic(0);
        omp_set_num_threads(1);
        OriginalPhysicsModule binary(argv[2]);
        const auto hook =
            SetWindowsHookExW(WH_CBT, CloseUnexpectedDialog, nullptr, GetCurrentThreadId());
        const int result = Run(binary, numericOnly);
        UnhookWindowsHookEx(hook);
        return result;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "project playback: %s\n", e.what());
        return 1;
    }
}
