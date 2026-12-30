#include "scene_fixture.hpp"
#include <cmath>
#include <float.h>
#include "original_physics_module.hpp"

namespace {
using namespace mikudancestudio;

using ApplyMorphs = void(__thiscall*)(mdl::ModelRecord*);

void CheckGroupWeights(const OriginalPhysicsModule& binary) {
    const auto apply = binary.Function<ApplyMorphs>(sizeof(void*) == 8 ? 0xBD780 : 0x970B0);
    auto model = std::make_unique<mdl::ModelRecord>();
    mdl::MorphRecord morphs[3]{};
    mdl::PmxBoneMorphEntry bone{};
    bone.translation[0] = 1.76351f;
    bone.rotation[3] = 1;
    morphs[0].type = mdl::PmxMorphType::bone;
    morphs[0].boneCount = 1;
    morphs[0].boneEntries = &bone;
    mdl::PmxGroupMorphEntry links[] = {{0, .7937f}, {0, -.223f}, {0, 0}};
    morphs[1].groupEntries = links;
    morphs[1].groupCount = 3;
    mdl::PmxGroupMorphEntry nested{1, 4};
    morphs[2].groupEntries = &nested;
    morphs[2].groupCount = 1;
    morphs[2].value = 1;
    model->physicsMode = 2;
    model->morphs = morphs;
    model->morphCount = 3;
    model->boneMorphCount = 1;
    mdl::MaterialMorphPool empty{};
    model->materialMorphPools.additive = &empty;
    for (float direct : {0.f, .313f}) {
        for (float group : {0.f, -.713f, 1.25f}) {
            morphs[0].value = direct;
            morphs[1].value = group;
            mdl::BoneMorphOffsetRecord expected{}, actual{};
            model->boneMorphTable = &expected;
            apply(model.get());
            model->boneMorphTable = &actual;
            ModelApplyMorphs(model.get());
            Check(actual.translation[0] == expected.translation[0] &&
                      actual.rotation[3] == expected.rotation[3],
                  "one-level groups, repeated links and independent direct weights");
        }
    }
}

void CheckBoneMorphPose(const OriginalPhysicsModule& binary) {
    using Pose = void(__thiscall*)(mdl::ModelRecord*, int, mdl::ModelRecord**, int);
    constexpr bool x64 = sizeof(void*) == 8;
    const auto apply = binary.Function<ApplyMorphs>(x64 ? 0xBD780 : 0x970B0);
    const auto pose = binary.Function<Pose>(x64 ? 0xB9F70 : 0xA9220);
    auto model = std::make_unique<mdl::ModelRecord>();
    model->maxBoneLayer = -1; // Inspect the pose immediately before the layer pass.
    model->physicsMode = 2;
    mdl::MorphRecord morphs[2]{};
    mdl::PmxBoneMorphEntry entries[2] = {
        {0, {1.73f, -1.29f, 2}, {.6f, 0, 0, -.8f}},
        {0, {-.37f, 3.25f, -1}, {0, .8f, 0, .6f}},
    };
    morphs[0].type = mdl::PmxMorphType::bone;
    morphs[0].boneEntries = entries;
    morphs[0].boneCount = 2;
    morphs[0].value = -.35f;
    mdl::PmxGroupMorphEntry link{0, .763f};
    morphs[1].groupEntries = &link;
    morphs[1].groupCount = 1;
    morphs[1].value = .875f;
    model->morphs = morphs;
    model->morphCount = 2;
    model->boneCount = model->boneMorphCount = 1;
    mdl::MaterialMorphPool empty{};
    model->materialMorphPools.additive = &empty;
    mdl::BoneRecord source{};
    source.trans[0] = 1;
    source.rotQuat[2] = .6f;
    source.rotQuat[3] = .8f;
    source.ikBackup[1] = 12;
    source.ikBackup[6] = 1;
    const auto compare = [](const float* actual, const float* expected, int count) {
        for (int i = 0; i < count; ++i) {
            if (!(std::abs(actual[i] - expected[i]) <= 1e-6f)) {
                std::fprintf(stderr,"bone morph channel %d port=%g MMD=%g\n",i,actual[i],expected[i]);
                throw std::runtime_error("bone morph pose mismatch");
            }
        }
    };
    for (float axis : {.8f, 0.f, 1e-8f, 1.1920929e-7f}) {
        entries[1].rotation[1] = axis;
        for (int mode : {0, 1, 2, 3}) {
            source.hasRigidBody = mode == 3 ? 2 : 1;
            source.physicsDisabled = mode == 2;
            mdl::BoneRecord actual = source, expected = source;
            mdl::BoneMorphOffsetRecord offset{}, reference{};
            for (int pass : {0, 1}) {
                model->boneTable = &expected;
                model->boneMorphTable = &reference;
                apply(model.get());
                pose(model.get(), pass, nullptr, mode);
                model->boneTable = &actual;
                model->boneMorphTable = &offset;
                ModelApplyMorphs(model.get());
                SetPhysicsMode(model.get(), pass, nullptr, mode);
                compare(offset.translation, reference.translation, 3);
                compare(offset.rotation, reference.rotation, 4);
                compare(actual.physicsOffset, expected.physicsOffset, 3);
                compare(actual.physicsQuat, expected.physicsQuat, 4);
            }
        }
    }
}

void CheckMaterialMorphs(const OriginalPhysicsModule& binary) {
    const auto apply = binary.Function<ApplyMorphs>(sizeof(void*) == 8 ? 0xBD780 : 0x970B0);
    auto model = std::make_unique<mdl::ModelRecord>();
    mdl::MorphRecord morphs[2]{};
    mdl::PmxGroupMorphEntry link{0, -.375f};
    mdl::PmxMaterialMorphEntry entries[4]{};
    for (int i = 0; i < 4; ++i) {
        auto& entry = entries[i];
        entry.materialIndex = i < 2 ? -1 : 1;
        entry.operation = i % 2;
        auto& c = entry.channels;
        for (int k = 0; k < 4; ++k) {
            c.diffuse[k] = .127f * (k + i + 1);
            c.edgeColor[k] = .425f - .23f * k;
            c.textureTint[k] = .5f * k;
            c.sphereTint[k] = 1.125f + k;
            c.toonTint[k] = -.25f * k;
        }
        for (int k = 0; k < 3; ++k) {
            c.specular[k] = 1.25f - k;
            c.ambient[k] = .65f * k;
        }
        c.specularPower = 9.875f;
        c.edgeSize = .213f;
    }
    morphs[0].type = mdl::PmxMorphType::material;
    morphs[0].materialCount = 4;
    morphs[0].materialEntries = entries;
    morphs[1].groupCount = 1;
    morphs[1].groupEntries = &link;
    model->morphCount = 2;
    model->morphs = morphs;
    model->physicsMode = 2;
    model->materialCount = 2;
    mdl::MaterialMorphPool base[2]{};
    base[0].channels = entries[0].channels;
    base[1].channels = entries[1].channels;
    struct Result {
        mdl::ModelMaterialRecord materials[2]{};
        mdl::MaterialMorphPool add[2]{}, mul[2]{};
    } port, native;
    const auto bind = [&](Result& result) {
        model->materials = result.materials;
        model->materialMorphPools = {base, result.add, result.mul};
    };
    for (float weight : {.387f, 1.2f, -.625f, 0.f}) {
        morphs[0].value = weight;
        morphs[1].value = weight * .7f;
        bind(native);
        apply(model.get());
        bind(port);
        ModelApplyMorphs(model.get());
        Check(!std::memcmp(port.add, native.add, sizeof port.add), "additive material morph channels");
        Check(!std::memcmp(port.mul, native.mul, sizeof port.mul), "multiplicative material morph channels");
        Check(!std::memcmp(port.materials, native.materials, sizeof port.materials),
              "composed material records match MMD");
    }
}

struct Animation {
    std::unique_ptr<mdl::ModelRecord> model = std::make_unique<mdl::ModelRecord>();
    mdl::BoneRecord bone{};
    mdl::BoneKey keys[4]{};
    mdl::MorphRecord morph{};
    mdl::MorphKey morphKeys[4]{};
    mdl::DisplayKey display[4]{};
    mdl::IkChain chain{};
    mdl::BoneOrderEntry order{};
    mdl::BoneReference parents[4]{};
    std::uint8_t flags[4]{1, 0, 1, 1};
    std::uint8_t boneActive{}, morphActive{};
    std::uint32_t boneCursor{}, morphCursor{};

    explicit Animation(bool attached) {
        model->boneCount = model->morphCount = model->ikChainCount = 1;
        model->boneTable = &bone;
        model->boneKeys = keys;
        model->boneTrackActive = &boneActive;
        model->boneKeyCursors = &boneCursor;
        model->morphs = &morph;
        model->morphKeys = morphKeys;
        model->morphTrackActive = &morphActive;
        model->morphKeyCursors = &morphCursor;
        model->displayKeys = display;
        model->ikChains = &chain;
        model->boneOrderTable = &order;
        model->boneOrderCount = 1;
        bone.hasRigidBody = 1;
        bone.slotIndex = attached ? 0 : -1;
        bone.physicsPoseFrame = -1;
        bone.ikBackup[0] = 0.75f;
        bone.ikBackup[6] = 1;
        for (int i = 0; i < 4; ++i) {
            auto& key = keys[i];
            key.frame = morphKeys[i].frame = i * 6;
            display[i].frame = i * 4;
            key.previous = morphKeys[i].previous = display[i].previous = i ? i - 1 : 0;
            key.next = morphKeys[i].next = display[i].next = i == 3 ? 0 : i + 1;
            key.position[0] = i * 2.3f - 1;
            key.position[2] = 7 - i * 0.7f;
            key.rotation[1] = std::sin(0.35f * i);
            key.rotation[3] = std::cos(0.35f * i);
            if (i == 2) {
                key.rotation[1] *= -1;
                key.rotation[3] *= -1;
                key.physicsDisabled = 1;
            }
            for (int ch = 0; ch < 4; ++ch) {
                key.interpolation[ch] = 9 + ch;
                key.interpolation[ch + 4] = 49;
                key.interpolation[ch + 8] = 73;
                key.interpolation[ch + 12] = 116 - ch;
            }
            morphKeys[i].value = i * .17f;
            display[i].visible = flags[i];
            display[i].ikStates = &flags[i];
            display[i].selectorStates = &parents[i];
            parents[i].boneIndex = i < 2 ? 0 : 1;
            parents[i].modelIndex = i < 3 ? 1 : 2;
        }
    }
};

void Compare(const Animation& a, const Animation& b, float frame, int mode, const char* stage) {
    auto equal = [&](const char* field, double x, double y, double tolerance = 0) {
        if (std::abs(x - y) <= tolerance)
            return;
        std::fprintf(stderr, "%s mode %d frame %.9g %s port %.9g original %.9g\n", stage, mode,
                     frame, field, x, y);
        throw std::runtime_error("model playback mismatch");
    };
    equal("display cursor", a.model->displayKeyCursor, b.model->displayKeyCursor);
    equal("display active", a.model->displayTrackActive, b.model->displayTrackActive);
    equal("visible", a.model->loadComplete, b.model->loadComplete);
    equal("IK", a.chain.enabled, b.chain.enabled);
    equal("parent", a.order.linkedModel, b.order.linkedModel);
    equal("parent bone", a.order.linkedBone, b.order.linkedBone);
    equal("window start", a.order.windowStart, b.order.windowStart);
    equal("window end", a.order.windowEnd, b.order.windowEnd);
    equal("morph cursor", a.morphCursor, b.morphCursor);
    equal("morph active", a.morphActive, b.morphActive);
    equal("morph", a.morph.value, b.morph.value, 1e-6);
    equal("bone cursor", a.boneCursor, b.boneCursor);
    equal("bone active", a.boneActive, b.boneActive);
    equal("physics", a.bone.physicsDisabled, b.bone.physicsDisabled);
    equal("transition", a.bone.physicsPoseFrame, b.bone.physicsPoseFrame);
    for (int i = 0; i < 3; ++i) {
        equal("position", a.bone.trans[i], b.bone.trans[i], 2e-6);
        equal("saved position", a.bone.ikWorkingPos[i], b.bone.ikWorkingPos[i]);
    }
    for (int i = 0; i < 4; ++i) {
        equal("rotation", a.bone.rotQuat[i], b.bone.rotQuat[i], 2e-6);
        equal("saved rotation", a.bone.ikWorkingQuat[i], b.bone.ikWorkingQuat[i]);
    }
}

enum class ParentTrack { None, Animated, LateChange, StaticBone };

void Run(const OriginalPhysicsModule& binary, int mode, ParentTrack track) {
    using Play = void(__thiscall*)(mdl::ModelRecord*, float, int);
    using Seek = void(__thiscall*)(mdl::ModelRecord*, int, int);
    constexpr bool x64 = sizeof(void*) == 8;
    const auto init = binary.Function<Play>(x64 ? 0xD0320 : 0xA2CD0);
    const auto advance = binary.Function<Play>(x64 ? 0xD08C0 : 0xA31D0);
    const auto seek = binary.Function<Seek>(x64 ? 0xCBD90 : 0xB4260);
    const bool attached = track != ParentTrack::None;
    Animation port(attached), original(attached);
    if (track == ParentTrack::LateChange || track == ParentTrack::StaticBone) {
        for (auto* scene : {&port, &original}) {
            if (track == ParentTrack::StaticBone)
                scene->keys[0].next = 0;
            scene->display[1].frame = 6;
            scene->display[2].frame = 9;
            scene->display[3].frame = 19;
            scene->parents[0] = {-1, 0};
            scene->parents[1] = {-2, 0};
            scene->parents[2] = {-2, 0};
            scene->parents[3] = {7, 1};
        }
    }
    for (int frame : {0, 1, 5, 6, 7, 8, 9, 10, 12, 17, 18, 19, 20, 9, 3, 0}) {
        SeekModelFrame(*port.model, frame, mode);
        seek(original.model.get(), frame, mode);
        Compare(port, original, static_cast<float>(frame), mode, "seek");
    }
    for (float start : {0.0f, 0.1f, 0.2f, 0.4f, 0.6f, 0.7f}) {
        InitModelTrackCursors(port.model.get(), start, mode);
        init(original.model.get(), start, mode);
        Compare(port, original, start * 30, mode, "start");
        for (int tick = 0; tick <= 80; ++tick) {
            const float seconds = start + tick / 120.0f;
            AdvanceModelKeyframes(port.model.get(), seconds, mode);
            advance(original.model.get(), seconds, mode);
            Compare(port, original, seconds * 30, mode, "advance");
        }
    }

    // Reuse the exhausted tracks across recording restarts. A nonzero start makes
    // the samples cross both the parent switches and the physics-disabled key.
    auto app = std::make_unique<MMDApp>();
    app->state = {};
    app->state.modelSlots[0] = port.model.get();
    app->PlaybackActive() = 1;
    app->FrameStepPlayback() = 1;
    app->AviStereoOutput() = 1;
    app->state.messageSeen = 1;
    app->AviRecordStartFrame() = 3;
    app->AviRecordEndFrame() = 30;
    for (float fps : {24.0f, 30.0f, 60.0f, 29.97f}) {
        app->AviRecordFps() = fps;
        app->PlaybackPhysicsMode() = mode;
        app->PlaybackCursorSeconds() = 0.1f;
        app->state.recordedFrameCount = 0;
        SeekModelFrame(*port.model, 3, mode);
        seek(original.model.get(), 3, mode);
        InitModelTrackCursors(port.model.get(), 0.1f, mode);
        init(original.model.get(), 0.1f, mode);
        Compare(port, original, 3, mode, "restart");
        for (int sample = 1; sample <= static_cast<int>(fps * 0.75f); ++sample) {
            PlaybackCatchup(app.get(), 0);
            const float seconds = app->PlaybackCursorSeconds();
            Check(std::abs(seconds - (0.1f + sample / fps)) < 1e-6f, "recording sample time");
            advance(original.model.get(), seconds, mode);
            Compare(port, original, seconds * 30, mode, "recording");
        }
    }
    app->state.modelSlots[0] = nullptr;
}

void CheckBoneCurves(const OriginalPhysicsModule& binary) {
    using Ease = float(__thiscall*)(mdl::ModelRecord*, int, int, float);
    const auto ease = binary.Function<Ease>(sizeof(void*) == 8 ? 0xCDB00 : 0xA05A0);
    Animation animation(false);
    auto& curve = animation.keys[1].interpolation;
    for (int step = 0; step < 128; ++step) {
        curve[0] = step;
        curve[4] = (step * 7 + 20) % 128;
        curve[8] = 127 - step;
        curve[12] = (step * 11 + 107) % 128;
        for (int tick = 0; tick <= 192; ++tick) {
            const float t = tick / 192.0f;
            const float expected = ease(animation.model.get(), 0, 1, t);
            const float actual = BoneEase(animation.model.get(), 0, 1, t);
            if (actual != expected) {
                std::fprintf(stderr, "bone curve %d at %d: port %.9g, original %.9g\n", step, tick,
                             actual, expected);
                throw std::runtime_error("bone curve rounding");
            }
        }
    }
}

void CheckScenePlayback(const OriginalPhysicsModule& binary) {
    Fixture fixture(true);
    Check(fixture.ready, "create timeline fixture");
    auto& app = *fixture.app;
    app.CameraMode() = 1;
    app.PlaybackPhysicsMode() = 3;
    app.state.playbackAlwaysOnOffMode = 1;
    app.PlaybackCursorSeconds() = 0;
    for (int i = 0; i < 3; ++i) {
        auto& camera = app.CameraKeys()[i];
        auto& light = app.LightKeys()[i];
        auto& shadow = app.ShadowKeys()[i];
        auto& gravity = app.GravityKeys()[i];
        const auto link = [i](auto& key) {
            key.frame = i == 2 ? 7 : i * 6;
            key.previous = i ? i - 1 : 0;
            key.next = i == 2 ? 0 : i + 1;
        };
        link(camera);
        link(light);
        link(shadow);
        link(gravity);
        camera.parentModel = i;
        camera.parentBone = 10 + i;
        camera.perspective = i % 2;
        camera.distance = -40 + i * 5;
        camera.fov = 25 + i * 15;
        for (int c = 0; c < 6; ++c) {
            camera.interpolation[0][c] = 11 + c;
            camera.interpolation[1][c] = 49;
            camera.interpolation[2][c] = 76;
            camera.interpolation[3][c] = 114 - c;
        }
        for (int axis = 0; axis < 3; ++axis) {
            camera.eye[axis] = (axis + 1) * i * 2.5f;
            camera.target[axis] = (axis + 1) * i * 0.125f;
            light.direction[axis] = .1f * (axis + i);
            light.color[axis] = .2f * (axis + i);
            gravity.direction[axis] = -1.0f + .2f * (axis + i);
        }
        shadow.mode = i;
        shadow.distance = i * 0.125f;
        gravity.noiseEnabled = i % 2;
        gravity.noise = 8 - i * 3;
        gravity.acceleration = 9.8f + i;
    }

    auto expected = std::make_unique<MMDApp>();
    expected->state = app.state;
    constexpr bool x64 = sizeof(void*) == 8;
    using Start = void(__thiscall*)(MMDAppState*);
    using Advance = void(__thiscall*)(MMDAppState*, int);
    const auto start = binary.Function<Start>(x64 ? 0x69210 : 0x33A40);
    const auto advance = binary.Function<Advance>(x64 ? 0x69A20 : 0x175A0);
    UpdateBoneFrames(&app);
    start(&expected->state);
    Check(app.PlaybackPhysicsMode() == expected->PlaybackPhysicsMode() &&
              app.SavedPlaybackPhysicsMode() == expected->SavedPlaybackPhysicsMode() &&
              app.PhysicsResetPending() == expected->PhysicsResetPending(),
          "start physics state");

    for (int tick = 0; tick <= 36; ++tick) {
        app.PlaybackCursorSeconds() = expected->PlaybackCursorSeconds() = tick / 120.0f;
        const int substep = tick % 5 == 3;
        PlaybackPoseAdvance(&app, substep);
        advance(&expected->state, substep);
        const auto equal = [&](const char* name, double a, double b, double tolerance = 0) {
            if (std::abs(a - b) <= tolerance)
                return;
            std::fprintf(stderr, "scene tick %d %s port %.9g original %.9g\n", tick, name, a, b);
            throw std::runtime_error("scene playback mismatch");
        };
        equal("CameraTrackCursor", app.CameraTrackCursor(), expected->CameraTrackCursor());
        equal("CameraTrackActive", app.CameraTrackActive(), expected->CameraTrackActive());
        equal("CameraParentModel", app.CameraParentModel(), expected->CameraParentModel());
        equal("CameraParentBone", app.CameraParentBone(), expected->CameraParentBone());
        equal("CameraPerspective", app.CameraPerspective(), expected->CameraPerspective());
        equal("LightTrackCursor", app.LightTrackCursor(), expected->LightTrackCursor());
        equal("LightTrackActive", app.LightTrackActive(), expected->LightTrackActive());
        equal("ShadowTrackCursor", app.ShadowTrackCursor(), expected->ShadowTrackCursor());
        equal("ShadowTrackActive", app.ShadowTrackActive(), expected->ShadowTrackActive());
        equal("SelfShadowMode", app.SelfShadowMode(), expected->SelfShadowMode());
        equal("GravityTrackCursor", app.GravityTrackCursor(), expected->GravityTrackCursor());
        equal("GravityTrackActive", app.GravityTrackActive(), expected->GravityTrackActive());
        equal("GravityNoiseEnabled", app.GravityNoiseEnabled(), expected->GravityNoiseEnabled());
        equal("GravityNoise", app.GravityNoise(), expected->GravityNoise());
        equal("CameraDistance", app.CameraDistance(), expected->CameraDistance(), 5e-6);
        equal("CameraFov", app.CameraFov(), expected->CameraFov(), 5e-6);
        equal("ShadowDistance", app.ShadowDistance(), expected->ShadowDistance(), 5e-6);
        equal("GravityMagnitude", app.GravityMagnitude(), expected->GravityMagnitude(), 5e-6);
        for (int axis = 0; axis < 3; ++axis) {
            equal("CameraPosition", app.CameraPosition()[axis], expected->CameraPosition()[axis],
                  2e-6);
            equal("CameraRotation", app.CameraRotation()[axis], expected->CameraRotation()[axis],
                  2e-6);
            equal("LightDirection", app.LightDirection()[axis],
                  expected->state.reservedLightDirection[axis], 2e-6);
            equal("LightColor", app.LightColor()[axis], expected->state.reservedLightColor[axis],
                  2e-6);
            equal("GravityDirection", app.GravityDirection()[axis],
                  expected->GravityDirection()[axis], 2e-6);
        }
    }
}
} // namespace

int main(int argc, char** argv) {
    try {
        Check(argc == 3, "expected --original executable");
        OriginalPhysicsModule binary(std::filesystem::absolute(argv[2]));
#if defined(_M_IX86)
        unsigned control;
        _controlfp_s(&control, _PC_24, _MCW_PC);
#endif
        for (int mode = 0; mode <= 3; ++mode) {
            for (auto track : {ParentTrack::None, ParentTrack::Animated, ParentTrack::LateChange,
                               ParentTrack::StaticBone})
                Run(binary, mode, track);
        }
        CheckGroupWeights(binary);
        CheckBoneMorphPose(binary);
        CheckMaterialMorphs(binary);
        CheckBoneCurves(binary);
        CheckScenePlayback(binary);
        std::puts("Original model and scene playback matched");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
