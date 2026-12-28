#include "btBulletDynamicsCommon.h"

#include "mikudancestudio/model.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/menu_commands.h"
#include "mikudancestudio/physics_scene.hpp"
#include "mikudancestudio/physics_world.hpp"
#include "mikudancestudio/globals.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "../src/model/model_pose.hpp"
#include "../src/physics/physics_step.hpp"
#include "../src/window/window_commands.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <float.h>
#include <memory>
#include <vector>

namespace {
using namespace mikudancestudio;

bool Check(bool condition, const char* message) {
    if (!condition)
        std::fprintf(stderr, "FAIL: %s\n", message);
    return condition;
}

void Identity(float matrix[16]) {
    std::memset(matrix, 0, 16 * sizeof(float));
    for (int i = 0; i < 4; ++i)
        matrix[i * 5] = 1.0f;
}

bool CheckPlayback() {
    auto model = std::make_unique<mdl::ModelRecord>();
    mdl::BoneRecord bones[2]{};
    mdl::BoneKey keys[6]{};
    mdl::MorphRecord morph{};
    mdl::MorphKey morphKeys[3]{};
    mdl::DisplayKey display[3]{};
    mdl::IkChain chain{};
    std::uint8_t flags[3] = {1, 0, 1};
    std::uint8_t boneActive[2]{}, morphActive{};
    std::uint32_t boneCursors[2]{}, morphCursor{};
    model->boneCount = 2;
    model->boneTable = bones;
    model->boneKeys = keys;
    model->boneTrackActive = boneActive;
    model->boneKeyCursors = boneCursors;
    model->morphCount = 1;
    model->morphs = &morph;
    model->morphKeys = morphKeys;
    model->morphTrackActive = &morphActive;
    model->morphKeyCursors = &morphCursor;
    model->displayKeys = display;
    model->ikChains = &chain;
    model->ikChainCount = 1;
    bones[0].slotIndex = -1;
    bones[1].type = mdl::BoneType::InertTip;
    for (int i = 0; i < 3; ++i) {
        keys[i * 2].frame = morphKeys[i].frame = display[i].frame = i * 3;
        keys[i * 2].previous = i ? (i - 1) * 2 : 0;
        keys[i * 2].next = i < 2 ? (i + 1) * 2 : 0;
        keys[i * 2].position[0] = static_cast<float>(i * 6);
        keys[i * 2].rotation[3] = 1.0f;
        morphKeys[i].previous = display[i].previous = i ? i - 1 : 0;
        morphKeys[i].next = display[i].next = i < 2 ? i + 1 : 0;
        morphKeys[i].value = i * 0.5f;
        display[i].visible = flags[i];
        display[i].ikStates = &flags[i];
    }
    // Both originals store seconds * 30 as float. 0.1f hits frame 3,
    // rather than advancing to the key at frame 6 through a double product.
    InitModelTrackCursors(model.get(), 0.1f, 0);
    if (!Check(model->displayKeyCursor == 1 && morphCursor == 1 && boneCursors[0] == 2,
               "playback initialization stops on the exact key"))
        return false;
    InitModelTrackCursors(model.get(), 0.0f, 0);
    AdvanceModelKeyframes(model.get(), 0.05f, 0);
    if (!Check(bones[0].trans[0] == 3.0f && morph.value == 0.25f && model->loadComplete == 1,
               "fractional playback evaluates bone, morph and display tracks"))
        return false;
    AdvanceModelKeyframes(model.get(), 0.1f, 0);
    if (!Check(model->displayKeyCursor == 1 && boneCursors[0] == 2 && morphCursor == 1 &&
                   model->displayTrackActive == 1 && boneActive[0] == 1 && morphActive == 1 &&
                   boneActive[1] == 0 && bones[0].trans[0] == 6.0f && morph.value == 0.5f &&
                   model->loadComplete == 0 && chain.enabled == 0,
               "exact playback key retains active cursors and updates IK visibility"))
        return false;
    AdvanceModelKeyframes(model.get(), 0.2f, 0);
    if (!Check(model->displayTrackActive == 1 && boneActive[0] == 1 && morphActive == 1,
               "last exact key remains active until playback passes it"))
        return false;
    AdvanceModelKeyframes(model.get(), 0.3f, 0);
    return Check(model->displayTrackActive == 0 && boneActive[0] == 0 && morphActive == 0 &&
                     bones[0].trans[0] == 12.0f && morph.value == 1.0f && chain.enabled == 1,
                 "exhausted playback tracks retain their terminal values");
}

bool CheckGravityPlayback() {
    auto app = std::make_unique<MMDApp>();
    mdl::GravityKey keys[] = {
        {0, 0, 1, 0.1f, {0.875f, -0.1f, 0.1f}, 2, 1},
        {30, 0, 0, 0.3f, {0.0f, 0.2f, -0.2f}, 8, 0},
    };
    app->CameraMode() = 1;
    app->GravityKeys() = keys;
    app->GravityTrackActive() = 1;
    const auto playAt = [&](float seconds) {
        app->PlaybackCursorSeconds() = seconds;
        PlaybackPoseAdvance(app.get(), 0);
    };
    struct Sample {
        float seconds;
        std::uint32_t magnitude, direction[3];
    };
    const Sample samples[] = {
#if defined(_M_X64)
        {0.3f, 0x3e23d70b, {0x3f1ccccc, 0xbc23d708, 0x3c23d708}},
#else
        {0.3f, 0x3e23d70b, {0x3f1ccccd, 0xbc23d704, 0x3c23d704}},
#endif
        {0.5f, 0x3e4cccce, {0x3ee00000, 0x3d4cccce, 0xbd4cccce}},
    };
    bool ok = true;
    for (const Sample& sample : samples) {
        playAt(sample.seconds);
        ok &= Check(std::memcmp(&app->GravityMagnitude(), &sample.magnitude, sizeof(float)) == 0,
                    "playback interpolates gravity strength at native precision");
        ok &= Check(std::memcmp(app->GravityDirection(), sample.direction,
                                sizeof sample.direction) == 0,
                    "playback interpolates all three gravity directions at native precision");
    }
    for (float seconds : {1.0f, 1.5f}) {
        playAt(seconds);
        ok &= Check(app->GravityMagnitude() == keys[1].acceleration &&
                        std::memcmp(app->GravityDirection(), keys[1].direction,
                                    sizeof keys[1].direction) == 0,
                    "playback copies the gravity key on and beyond the last frame");
    }

    keys[1].frame = (1u << 24) + 1;
    keys[0].acceleration = 0.0f;
    keys[1].acceleration = 1.0f;
    app->GravityTrackCursor() = 0;
    app->GravityTrackActive() = 1;
    playAt(0.5f);
    constexpr float longInterval = sizeof(void*) == 8 ? 0x1.ep-21f : 0x1.dffffep-21f;
    ok &= Check(app->GravityMagnitude() == longInterval, "playback uses the full gravity key interval");
    return ok;
}

bool CheckCursorRounding() {
    auto model = std::make_unique<mdl::ModelRecord>();
    mdl::DisplayKey display{};
    mdl::MorphRecord morph{};
    mdl::MorphKey keys[2]{};
    std::uint8_t active{};
    std::uint32_t cursor{};
    model->displayKeys = &display;
    model->morphCount = 1;
    model->morphs = &morph;
    model->morphKeys = keys;
    model->morphTrackActive = &active;
    model->morphKeyCursors = &cursor;
    keys[0].next = 1;
    keys[1].frame = 64;
    keys[1].value = 64.0f; // Power-of-two scaling exposes the evaluated frame exactly.
    struct Case {
        std::uint32_t seconds, frame;
    };
    // Fixed instruction-stage results: x64 RVA 0xD08EC..0xD0925;
    // x86 float stores at 0x4A31E1/0x4A31F7/0x4A322A.
    const Case cases[] = {{0x3DCCCCCD, 0x40400000},
                          {0x3D088889, 0x3F800000},
                          {0x3EAAACDA, 0x41200419},
                          {0x3F9E0419, 0x421423D7}};
    for (const auto& test : cases) {
        float seconds;
        std::memcpy(&seconds, &test.seconds, sizeof(seconds));
        InitModelTrackCursors(model.get(), 0.0f, 0);
        AdvanceModelKeyframes(model.get(), seconds, 0);
        std::uint32_t bits;
        std::memcpy(&bits, &morph.value, sizeof(bits));
        if (!Check(bits == test.frame, "playback cursor preserves the original float stores"))
            return false;
    }
    return true;
}

bool CheckMorphAndPoseSources() {
    auto model = std::make_unique<mdl::ModelRecord>();
    mdl::BoneRecord bone{};
    mdl::BoneOrderEntry selector{};
    mdl::MorphRecord morph{};
    mdl::PmxBoneMorphEntry entry{};
    mdl::BoneMorphOffsetRecord offset{};
    mdl::ModelMaterialRecord material{};
    mdl::MaterialMorphPool base{}, add{}, multiply{};
    model->boneTable = &bone;
    model->boneCount = 1;
    model->boneOrderTable = &selector;
    selector.linkedModel = -1;
    bone.parent = bone.slotIndex = -1;
    bone.hasRigidBody = 1;
    bone.rotQuat[3] = bone.ikBackup[6] = 1.0f;
    for (int i = 0; i < 3; ++i) {
        bone.trans[i] = static_cast<float>(i + 1);
        bone.ikBackup[i] = static_cast<float>((i + 1) * 10);
        entry.translation[i] = static_cast<float>((i + 1) * 4);
    }
    model->physicsMode = 2;
    model->morphs = &morph;
    model->morphCount = 1;
    model->boneMorphTable = &offset;
    model->boneMorphCount = 1;
    model->materials = &material;
    model->materialCount = 1;
    model->materialMorphPools = {&base, &add, &multiply};
    morph.type = mdl::PmxMorphType::bone;
    morph.value = 0.25f;
    morph.boneEntries = &entry;
    morph.boneCount = 1;
    entry.rotation[3] = 1.0f;
    ModelApplyMorphs(model.get());
    SetPhysicsMode(model.get(), 0, nullptr, 1);
    if (!Check(bone.physicsOffset[0] == 11.0f && bone.matInit[12] == 11.0f &&
                   bone.matInit[13] == 22.0f && bone.matInit[14] == 33.0f,
               "physics backup plus bone morph propagates through the transform pass"))
        return false;
    bone.physicsDisabled = 1;
    SetPhysicsMode(model.get(), 0, nullptr, 2);
    return Check(bone.physicsOffset[0] == 2.0f && bone.matInit[12] == 2.0f &&
                     bone.matInit[13] == 4.0f && bone.matInit[14] == 6.0f,
                 "per-bone physics disable selects the keyed pose before morph application");
}

bool CheckBoneMorphComposition() {
    auto model = std::make_unique<mdl::ModelRecord>();
    mdl::BoneMorphOffsetRecord offset{};
    mdl::MaterialMorphPool additive{};
    mdl::MorphRecord morphs[3]{};
    mdl::PmxBoneMorphEntry entries[2]{};
    mdl::PmxGroupMorphEntry reference{1, .5f};
    model->physicsMode = 2;
    model->boneMorphCount = 1;
    model->boneMorphTable = &offset;
    model->morphCount = 3;
    model->morphs = morphs;
    model->materialMorphPools.additive = &additive;
    for (int axis = 0; axis < 2; ++axis) {
        entries[axis].rotation[axis] = entries[axis].rotation[3] = .70710678f;
        entries[axis].translation[axis] = 4;
        morphs[axis].type = mdl::PmxMorphType::bone;
        morphs[axis].value = 1;
        morphs[axis].boneCount = 1;
        morphs[axis].boneEntries = &entries[axis];
    }
    const auto matches = [&](float x, float y) {
        const float expected[] = {x, y, -y, x};
        for (int i = 0; i < 4; ++i) {
            if (!(std::fabs(offset.rotation[i] - expected[i]) < 1e-6f))
                return false;
        }
        return true;
    };
    ModelApplyMorphs(model.get());
    if (!Check(matches(.5f, .5f) && offset.translation[1] == 4,
               "a Y bone morph follows the accumulated X rotation"))
        return false;

    morphs[1].value = 0;
    morphs[2].groupCount = 1;
    morphs[2].groupEntries = &reference;
    morphs[2].value = .5f;
    ModelApplyMorphs(model.get());
    return Check(matches(.69351992f, .13794969f) && offset.translation[0] == 4 &&
                     offset.translation[1] == 1,
                 "a group applies both weights before composing with the direct morph");
}

bool CheckRecordingCounter() {
    auto app = std::make_unique<MMDApp>();
    app->state = {};
    app->AviRecordFps() = 30;
    app->AviRecordStartFrame() = 6;
    app->AviRecordEndFrame() = 60;
    app->EnglishUI() = 1;
    const HWND window = CreateWindowW(L"STATIC", L"Preview", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr,
                                      GetModuleHandleW(nullptr), nullptr);
    if (!Check(window != nullptr, "create recording caption window"))
        return false;
    app->RecordingWindow() = window;
    PlaybackCatchup(app.get(), 0);
    app->PlaybackActive() = 1;
    app->state.messageSeen = 1;
    PlaybackCatchup(app.get(), 0);
    wchar_t title[128]{};
    GetWindowTextW(window, title, 128);
    const bool preview = app->state.recordedFrameCount == 0 && !std::wcscmp(title, L"Preview");

    app->FrameStepPlayback() = 1;
    app->state.messageSeen = 0;
    PlaybackCatchup(app.get(), 0);
    GetWindowTextW(window, title, 128);
    DestroyWindow(window);
    return Check(preview,
                 "idle and interactive playback preserve the recording counter and title") &&
           Check(app->state.recordedFrameCount == 1 &&
                     !std::wcscmp(title, L" 6frame recording(until 60frame)"),
                 "recording shows the current frame and increments before message processing");
}

bool CheckFractionalRecording() {
    auto app = std::make_unique<MMDApp>();
    app->state = {};
    app->PlaybackActive() = 1;
    app->FrameStepPlayback() = 1;
    app->AviStereoOutput() = 1;
    app->AviRecordFps() = 29.97f;
    app->AviRecordStartFrame() = 3;
    app->AviRecordEndFrame() = 60;
    app->state.messageSeen = 1;
#if defined(_M_IX86)
    unsigned original = 0;
    _controlfp_s(&original, 0, 0);
    unsigned current;
    _controlfp_s(&current, _PC_53, _MCW_PC);
    PlaybackCatchup(app.get(), 0);
    const float extended = app->PlaybackCursorSeconds();
    app->state.recordedFrameCount = 0;
    _controlfp_s(&current, _PC_24, _MCW_PC);
    PlaybackCatchup(app.get(), 0);
    _controlfp_s(&current, original, _MCW_PC);
    if (!Check(extended == 0.13336670398712158f, "x87 cursor before device precision change"))
        return false;
#else
    PlaybackCatchup(app.get(), 0);
#endif
    return Check(app->PlaybackCursorSeconds() == 0.1333666890859604f &&
                     app->state.recordedFrameCount == 1 && g_CatchupDtBudget == 1.0f / 29.97f,
                 "29.97 fps cursor at device precision with a nonzero start");
}

bool CheckPhysicsTiming() {
    struct RecordingWorld : PhysicsWorld {
        using PhysicsWorld::PhysicsWorld;
        std::vector<float> steps;
        bool fixedStep = true;
        int stepSimulation(float elapsed, int limit, float step) override {
            fixedStep &= limit == 10 && step == 1.0f / 60.0f;
            steps.push_back(elapsed);
            return PhysicsWorld::stepSimulation(elapsed, limit, step);
        }
    };
    btDefaultCollisionConfiguration config;
    btCollisionDispatcher dispatcher(&config);
    btDbvtBroadphase broadphase;
    btSequentialImpulseConstraintSolver solver;
    RecordingWorld world(&dispatcher, &broadphase, &solver, &config);
    PhysicsScene scene{};
    scene.world = &world;
    auto app = std::make_unique<MMDApp>();
    std::memset(&app->state, 0, sizeof(app->state));
    app->Physics() = &scene;
    app->state.messageSeen = 1;
    app->AviRecordFps() = 30;
    app->state.aviStereoOutput = 1;
    app->FrameStepPlayback() = 1;
    app->PlaybackActive() = 1;
    app->PlaybackPhysicsMode() = 1;
    app->AviRecordEndFrame() = 60;
    constexpr float step = 1.0f / 60.0f;
    PlaybackCatchup(app.get(), 0);
    if (!Check(app->state.recordedFrameCount == 1 && world.steps == std::vector<float>{step} &&
                   g_CatchupDtBudget == step && app->PlaybackCursorSeconds() == 2 * step,
               "30 fps recording leaves one fixed interval for the frame pass"))
        return false;
    app->PhysicsResetPending() = 1;
    PhysicsFrame(app.get(), 0);
    if (!Check(world.steps == std::vector<float>(5, step) && !app->PhysicsResetPending(),
               "reset consumes the main interval and three settling steps"))
        return false;

    struct Rate {
        float fps;
        int substeps;
    };
    for (const auto rate : {Rate{24, 2}, Rate{29.97f, 2}, Rate{60, 0}, Rate{120, 0}}) {
        world.steps.clear();
        app->state.recordedFrameCount = 0;
        app->PlaybackCursorSeconds() = 0;
        app->AviRecordFps() = rate.fps;
        PlaybackCatchup(app.get(), 0);
        float remaining = 1.0f / rate.fps;
        for (int i = 0; i < rate.substeps; ++i)
            remaining -= step;
        if (!Check(world.steps == std::vector<float>(rate.substeps, step) &&
                       g_CatchupDtBudget == remaining,
                   "only full intervals before the target run during recording catch-up"))
            return false;
    }

    world.steps.clear();
    app->FrameStepPlayback() = 0;
    app->PlaybackActive() = 0;
    app->PlaybackPhysicsMode() = 3;
    g_CatchupDtBudget = step / 2;
    PhysicsFrame(app.get(), 0);
    if (!Check(world.steps.empty(), "trace mode idles while stopped"))
        return false;
    app->state.physicsBodiesMoved = 1;
    PhysicsFrame(app.get(), 0);
    if (!Check(world.steps == std::vector<float>(2, step) && !app->state.physicsBodiesMoved,
               "moving bodies in trace mode forces two fixed steps"))
        return false;

    world.steps.clear();
    app->PlaybackPhysicsMode() = 2;
    PhysicsFrame(app.get(), 0);
    return Check(world.fixedStep && world.steps == std::vector<float>{step / 2},
                 "normal frames pass fractional elapsed time to the Bullet accumulator");
}

bool CheckPoseOrder() {
    auto app = std::make_unique<MMDApp>();
    app->ClearModelSlots();
    auto models = std::make_unique<mdl::ModelRecord[]>(3);
    mdl::BoneRecord bones[3]{};
    mdl::BoneOrderEntry selectors[3]{};
    for (int i = 0; i < 3; ++i) {
        app->ModelSlots()[i + 2] = &models[i];
        models[i].comboSelIndex2 = i == 2 ? 1 : 0;
        models[i].boneTable = &bones[i];
        models[i].boneCount = 1;
        models[i].boneOrderTable = &selectors[i];
        selectors[i].linkedModel = -1;
        bones[i].parent = bones[i].slotIndex = -1;
        bones[i].rotQuat[3] = 1.0f;
        bones[i].trans[0] = static_cast<float>(i + 1);
    }
    EvaluateModelPoses(*app, false, 0, 2);
    if (!Check(bones[0].physicsOffset[0] == 0 && bones[1].physicsOffset[0] == 0 &&
                   bones[2].physicsOffset[0] == 3,
               "skipping a selected model consumes its evaluation order"))
        return false;
    EvaluateModelPoses(*app, false, 0);
    if (!Check(bones[0].physicsOffset[0] == 1 && bones[1].physicsOffset[0] == 0,
               "only the first matching slot supplies a pose"))
        return false;
    bones[0].trans[0] = 4;
    EvaluateModelPoses(*app, true, 0);
    if (!Check(bones[0].physicsOffset[0] == 4 && bones[1].physicsOffset[0] == 0,
               "both pose passes resolve duplicate orders the same way"))
        return false;

    app->CameraParentModel() = 3;
    EvaluateCameraParentPose(*app);
    if (!Check(bones[0].physicsOffset[0] == 4 && bones[1].physicsOffset[0] == 2,
               "camera follow evaluates the parent slot even with duplicate orders"))
        return false;
    bones[1].trans[0] = 9;
    for (int parent : {-1, kModelSlotCount}) {
        app->CameraParentModel() = parent;
        EvaluateCameraParentPose(*app);
    }
    return Check(bones[1].physicsOffset[0] == 2, "detached camera leaves the pose alone");
}

bool CheckRigidSynchronization() {
    auto model = std::make_unique<mdl::ModelRecord>();
    mdl::BoneRecord bone{};
    mdl::RigidRecord rigid{};
    btSphereShape shape(1.0f);
    btDefaultMotionState motion;
    btRigidBody::btRigidBodyConstructionInfo info(1.0f, &motion, &shape);
    btRigidBody body(info);
    model->boneTable = &bone;
    model->boneCount = 1;
    model->rigidTable = &rigid;
    model->rigidCount = 1;
    model->centerBone = 0;
    rigid.body = &body;
    bone.parent = -1;
    Identity(bone.matInit);
    Identity(rigid.invTransform);
    bone.matInit[12] = 10.0f;
    bone.position[0] = 2.0f;
    rigid.position[0] = 0.5f;
    body.setActivationState(ISLAND_SLEEPING);
    NotifyBonePhysicsMode(model.get(), 0, 1);
    ModelKinematicSync(model.get());
    btTransform follow;
    motion.getWorldTransform(follow);
    if (!Check(rigid.mode == 0 && body.isKinematicObject() &&
                   body.getActivationState() == ISLAND_SLEEPING &&
                   follow.getOrigin().getX() == 12.5f &&
                   body.getWorldTransform().getOrigin() == btVector3(0, 0, 0),
               "kinematic sync updates the motion state without moving or activating the body"))
        return false;
    NotifyBonePhysicsMode(model.get(), 0, 0);
    body.setLinearVelocity(btVector3(1, 2, 3));
    body.setAngularVelocity(btVector3(4, 5, 6));
    body.setInterpolationLinearVelocity(btVector3(7, 8, 9));
    body.setInterpolationAngularVelocity(btVector3(10, 11, 12));
    body.applyCentralForce(btVector3(3, 4, 5));
    const btTransform interpolation = body.getInterpolationWorldTransform();
    rigid.boneIndex = -1; // Dynamic reseating falls back to centerBone.
    ModelDynamicReseat(model.get());
    if (!Check(
            rigid.mode == 1 && !body.isKinematicObject() &&
                body.getWorldTransform().getOrigin().getX() == 12.5f &&
                body.getLinearVelocity() == btVector3(0, 0, 0) &&
                body.getAngularVelocity() == btVector3(0, 0, 0) &&
                body.getInterpolationLinearVelocity() == btVector3(0, 0, 0) &&
                body.getInterpolationAngularVelocity() == btVector3(0, 0, 0) &&
                body.getInterpolationWorldTransform() == interpolation &&
                body.getTotalForce() == btVector3(3, 4, 5) &&
                body.getActivationState() == ISLAND_SLEEPING,
            "reseat preserves forces, interpolation pose and activation while stopping velocities"))
        return false;
    rigid.boneIndex = 0;
    ModelPhysicsReadback(model.get());
    return Check(bone.matInit[12] == 12.5f && bone.matExtra[12] == 12.5f &&
                     bone.ikBackup[0] == 12.5f && bone.ikBackup[6] == 1.0f,
                 "dynamic readback restores bone world and backup poses");
}

bool CheckStretchCorrection() {
    auto model = std::make_unique<mdl::ModelRecord>();
    mdl::RigidRecord rigids[2]{};
    mdl::JointRecord joint{};
    joint.rigidB = 1;
    joint.radiusBound = 3.0f;
    model->rigidTable = rigids;
    model->rigidCount = 2;
    model->jointTable = &joint;
    model->jointCount = 1;

    btSphereShape shape(1);
    btRigidBody a(1, nullptr, &shape), b(1, nullptr, &shape);
    rigids[0].body = &a;
    rigids[1].body = &b;
    rigids[1].mode = 1;
    rigids[1].boneIndex = -1;
    const btVector3 linear(1, 2, 3), angular(4, 5, 6);
    b.setLinearVelocity(linear);
    b.setAngularVelocity(angular);
    b.setInterpolationLinearVelocity(linear);
    b.setInterpolationAngularVelocity(angular);
    a.getWorldTransform().setOrigin(btVector3(1, 0, 0));
    b.getWorldTransform().setOrigin(btVector3(5.99f, 0, 0));
    ModelPhysicsReadback(model.get());
    if (!Check(b.getWorldTransform().getOrigin().x() == 5.99f && b.getLinearVelocity() == linear,
               "stretch below two units leaves the body alone"))
        return false;

    b.getWorldTransform().setOrigin(btVector3(6, 0, 0));
    ModelPhysicsReadback(model.get());
    return Check(a.getWorldTransform().getOrigin().x() == 1 &&
                     b.getWorldTransform().getOrigin().x() == 4 &&
                     b.getLinearVelocity() == btVector3(0, 0, 0) &&
                     b.getAngularVelocity() == btVector3(0, 0, 0) &&
                     b.getInterpolationLinearVelocity() == linear &&
                     b.getInterpolationAngularVelocity() == angular,
                 "two units of stretch stop body B at the limit and keep interpolation velocities");
}

bool CheckRigidCreation() {
    btDefaultCollisionConfiguration config;
    btCollisionDispatcher dispatcher(&config);
    btDbvtBroadphase broadphase;
    btSequentialImpulseConstraintSolver solver;
    btDiscreteDynamicsWorld world(&dispatcher, &broadphase, &solver, &config);
    PhysicsScene scene{};
    scene.world = &world;
    RigidBodyCreationResult result{};
    float matrix[16];
    Identity(matrix);
    CreateRigidBody(&scene, result, 3, 1, 1, 1, matrix, 0, 1, 0, 0, 0, 0, 0, 0xFFFF);
    if (!Check(result.id == -1 && result.body == nullptr,
               "invalid shape has a typed failure result"))
        return false;
    CreateRigidBody(&scene, result, 0, 1, 1, 1, matrix, 0, 1, 0, 0, 0, 0, 0, 0xFFFF);
    const bool valid =
        Check(result.body != nullptr && result.id == result.body->m_debugBodyId &&
                  world.getNumCollisionObjects() == 1 && result.body->isKinematicObject(),
              "rigid creation returns the actual integer ID and Bullet body");
    if (result.body) {
        world.removeRigidBody(result.body);
        delete result.body->getMotionState();
        delete result.body->getCollisionShape();
        delete result.body;
    }
    return valid;
}

bool CheckPhysicsMenuModes() {
    auto app = std::make_unique<MMDApp>();
    app->ClearModelSlots();
    auto model = std::make_unique<mdl::ModelRecord>();
    mdl::BoneRecord bones[2]{};
    mdl::RigidRecord rigids[2]{};
    btSphereShape shape(1.0f);
    btDefaultMotionState motionA, motionB;
    btRigidBody::btRigidBodyConstructionInfo infoA(1.0f, &motionA, &shape);
    btRigidBody::btRigidBodyConstructionInfo infoB(1.0f, &motionB, &shape);
    btRigidBody bodyA(infoA), bodyB(infoB);
    // Exercise the actual menu handler, including the architecture-specific
    // last slot. A mistaken motion-state sync cannot enable either body.
    app->ModelSlot(kModelSlotCount - 1) = model.get();
    model->boneCount = 2;
    model->boneTable = bones;
    model->rigidCount = 2;
    model->rigidTable = rigids;
    rigids[0].body = &bodyA;
    rigids[1].body = &bodyB;
    rigids[1].boneIndex = 1;
    rigids[1].kinematicFlag = 1; // Restore mode 2 when physics is enabled.
    bones[0].hasRigidBody = bones[1].hasRigidBody = 1;
    bones[0].physicsDisabled = 1;
    struct Case {
        std::uint16_t command;
        int viewMode, modeA, modeB;
    };
    const Case cases[] = {{MDS_CMD_PHYSICS_DISABLED, 0, 0, 0},
                          {MDS_CMD_PHYSICS_ALWAYS, 1, 1, 2},
                          {MDS_CMD_PHYSICS_ON_OFF, 2, 0, 2},
                          {MDS_CMD_PHYSICS_TRACE, 3, 0, 2}};
    for (const auto& test : cases) {
        CmdViewMenu(app.get(), nullptr, test.command);
        if (!Check(app->PlaybackPhysicsMode() == test.viewMode && rigids[0].mode == test.modeA &&
                       rigids[1].mode == test.modeB &&
                       bodyA.isKinematicObject() == (test.modeA == 0) &&
                       bodyB.isKinematicObject() == (test.modeB == 0),
                   "physics menu applies Bullet modes through the final model slot"))
            return false;
    }
    // Permanently static records remain excluded even when their bone participates.
    rigids[0].staticFlag = 1;
    CmdViewMenu(app.get(), nullptr, MDS_CMD_PHYSICS_ALWAYS);
    return Check(rigids[0].mode == 0 && bodyA.isKinematicObject(),
                 "physics menu preserves permanently static bodies");
}
} // namespace

int main() {
    return CheckPlayback() && CheckGravityPlayback() && CheckCursorRounding() &&
                   CheckMorphAndPoseSources() && CheckBoneMorphComposition() &&
                   CheckRecordingCounter() && CheckFractionalRecording() && CheckPhysicsTiming() &&
                   CheckPoseOrder() &&
                   CheckRigidSynchronization() && CheckStretchCorrection() && CheckRigidCreation() &&
                   CheckPhysicsMenuModes()
               ? 0
               : 1;
}
