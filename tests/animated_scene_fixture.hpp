#pragma once

#include "scene_fixture.hpp"

namespace {
void AddLinkedTracks(MMDApp& app, mdl::ModelRecord& model) {
    Check(model.boneOrderCount && model.ikChainCount, "external parent and IK selectors");
    model.displayKeys[0].next = 3;
    auto& key = model.displayKeys[3];
    key.frame = 12;
    key.visible = key.allocated = 1;
    mdl::IkStates(key)[0] = 0;
    mdl::SelectorStates(key)[0] = {7, 1};
    key.next = 4;
    auto& detached = model.displayKeys[4];
    detached.previous = 3;
    detached.frame = 48;
    detached.visible = detached.allocated = 1;
    mdl::IkStates(detached)[0] = 1;
    mdl::SelectorStates(detached)[0] = {-1, 0};

    const auto append = [](auto* keys) -> auto& {
        constexpr auto slot = mdl::kTimelineKeyCapacity - 1;
        keys[0].next = slot;
        auto& last = keys[slot];
        last.frame = 36;
        last.selected = 1;
        return last;
    };
    auto& gravity = append(app.GravityKeys());
    gravity.noise = 19;
    gravity.noiseEnabled = 1;
    gravity.acceleration = 8.5f;
    gravity.direction[1] = -1.0f;
    auto& shadow = append(app.ShadowKeys());
    shadow.mode = 2;
    shadow.distance = .015625f;
    auto& light = append(app.LightKeys());
    light.color[0] = .75f;
    light.direction[1] = -.5f;
}

void SeedAnimatedScene(Fixture& f, bool renderFeatures = false) {
    auto& app = *f.app;
    const auto path = f.directory / L"animated.pmx";
    if (renderFeatures)
        WriteComplexModel(path, false, true);
    auto& model = renderFeatures ? f.LoadModelFile(path, 0, 1) : f.LoadModel(0, 1);
    auto& second = f.LoadModel(7, 2);
    app.SetSelectedModelSlot(0);
    app.CameraMode() = 0;
    f.Pick(panel::kMainComboModel, 1);
    app.state.mainModelComboSelection = 1;
    RebuildTimelineTrackPanel(&app);
    model.selectedBone = 1;
    model.boneSelection[1] = 1;
    model.boneTable[1].trans[0] = 3.25f;
    model.boneTable[1].rotQuat[2] = .6f;
    model.boneTable[1].rotQuat[3] = .8f;
    model.boneTable[1].physicsDisabled = 1;
    if (complexScene) {
        Check(model.boneCount == 7 && model.ikChainCount == 1 &&
                  model.morphCount == (renderFeatures ? 4 : 3),
              "complex PMX fixture topology");
        for (int i : {4, 5, 6})
            model.boneSelection[i] = 1;
        model.boneTable[4].trans[0] = .75f;
        model.boneTable[4].trans[1] = .5f;
        model.boneTable[4].trans[2] = 1;
        model.boneTable[5].trans[0] = .5f;
        model.boneTable[5].rotQuat[1] = .3f;
        model.boneTable[5].rotQuat[3] = std::sqrt(.91f);
    }
    app.CurrentFrame() = 24;
    RegisterSelectedBoneKeys(&model, 24, 0);
    const auto key = model.boneKeys[1].next;
    Check(key >= model.boneCount && model.boneKeys[key].frame == 24, "registered sparse bone key");
    model.boneKeys[key].interpolation[0] = 33;
    model.boneKeys[key].physicsDisabled = 1;
    std::int32_t frame = 24;
    UndoModelEdit(&model, frame);
    Check(model.boneKeys[1].next == 0, "undo removes registered bone key");
    RedoModelEdit(&model, frame);
    Check(model.boneKeys[1].next == key, "redo restores registered bone key");
    Near(model.boneKeys[key].position[0], 3.25f, "redo bone translation");
    // Change the curve after redo so this also tests serialization of edited curves.
    model.boneKeys[key].interpolation[0] = 33;
    model.morphs[1].value = .75f;
    RegisterMorphKeyCurrent(&model, 1, 24);
    if (complexScene) {
        model.morphs[2].value = .5f;
        RegisterMorphKeyCurrent(&model, 2, 24);
        if (renderFeatures) {
            model.morphs[3].value = .625f;
            RegisterMorphKeyCurrent(&model, 3, 24);
        }
    }
    model.comboSelIndex2 = 2;
    second.comboSelIndex2 = 1;
    model.edgeScale = 1.37f;
    second.edgeScale = .63f;
    model.frameRegistrationSelection = 4;
    app.PlaybackPhysicsMode() = complexScene ? 0 : 2;
    app.state.gravityMagnitude = 7.5f;
    app.state.gravityX = .25f;
    app.state.gravityY = -1;
    app.state.gravityZ = .5f;
    app.state.gravityNoise = 17;
    app.state.gravityNoiseEnabled = 1;
    app.state.floorVisible = 0;
    app.CameraKeys()[0].next = 24;
    auto& camera = app.CameraKeys()[24];
    camera.frame = 24;
    camera.distance = -31.5f;
    camera.eye[0] = 2;
    camera.eye[1] = 7;
    camera.target[0] = .2f;
    const int parentSlot = complexScene ? 0 : 7;
    const int parentBone = complexScene ? 6 : 1;
    camera.parentModel = parentSlot;
    camera.parentBone = parentBone;
    camera.fov = 42;
    camera.perspective = 1;
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 6; ++c)
            camera.interpolation[r][c] = 10 + r * 20 + c;
    const auto accessoryPath = f.directory / L"triangle.x";
    if (renderFeatures) {
        std::ofstream out(accessoryPath);
        out << "xof 0303txt 0032\n"
               "Mesh {3;0;0;0;,1;0;0;,0;1;0;;2;3;0,1,2;,3;2,1,0;;\n"
               " MeshMaterialList {1;2;0,0;;\n"
               " Material {0.8;0.6;0.3;1;;1;0;0;0;;0.5;0.1;0.2;;} } }\n";
        Check(out.good(), "write two-sided accessory");
    } else {
        WriteAccessory(accessoryPath);
    }
    auto& accessory = AddFixtureAccessory(f, 3, accessoryPath, "triangle");
    accessory.parentModel = parentSlot;
    accessory.parentBone = parentBone;
    accessory.position[0] = 4;
    accessory.scale = 1.25f;
    accessory.opacity = .75f;
    accessory.visible = 1;
    accessory.shadowEnabled = 1;
    app.SelectedAccessorySlot() = 3;
    f.Pick(panel::kAccessoryCombo, 0);
    RegisterAccessoryKey(&app, 24, 3);
    if (complexScene)
        AddLinkedTracks(app, model);
}
} // namespace
