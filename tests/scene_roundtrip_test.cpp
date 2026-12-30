#include "mikudancestudio/motion_files.hpp"
#include "animated_scene_fixture.hpp"
#include <btBulletDynamicsCommon.h>
#include <array>
#ifdef MDS_COMPARE_PROJECTS
#include "original_physics_module.hpp"
#endif

namespace {
#ifdef MDS_COMPARE_PROJECTS
std::unique_ptr<OriginalPhysicsModule> original;
std::filesystem::path comparisonRoot;
#endif

void SaveProject(Fixture& f, const wchar_t* name, const char* group = nullptr) {
#ifdef MDS_COMPARE_PROJECTS
    if (original) {
        // Both writers see the same scene. The original only borrows the model and track arrays.
        auto state = std::make_unique<MMDAppState>(f.app->state);
        std::memcpy(state->reservedLightColor, f.app->LightColor(), sizeof state->reservedLightColor);
        std::memcpy(state->reservedLightDirection, f.app->LightDirection(), sizeof state->reservedLightDirection);
        const auto directory = comparisonRoot / (group ? group : complexScene ? "mixed" : "pmd");
        std::filesystem::create_directories(directory / "original");
        std::filesystem::create_directories(directory / "port");
        const auto native = directory / "original" / name;
        wcscpy_s(state->envFileName, native.c_str());
        using Save = void(__thiscall*)(MMDAppState*);
        original->Function<Save>(sizeof(void*) == 8 ? 0x750A0 : 0x1B080)(state.get());
        Check(std::filesystem::file_size(native) > 1000, "original PMM save");
        f.Save(name);
        std::filesystem::copy_file(f.directory / name, directory / "port" / name);
        // The following reload and pose assertions now exercise the original writer's output.
        std::filesystem::copy_file(native, f.directory / name, std::filesystem::copy_options::overwrite_existing);
        return;
    }
#endif
    f.Save(name);
}

struct FrameState {
    std::vector<float> values;
    std::vector<int> flags;
};
std::vector<FrameState> EvaluateFrames(Fixture& f) {
    auto& app = *f.app;
    const int savedFrame = app.CurrentFrame();
    std::vector<FrameState> result;
    for (int frame : {0, 6, 12, 24, 48, savedFrame}) {
        app.CurrentFrame() = frame;
        FrameState state;
        const auto values = [&](const float* first, std::size_t count) {
            state.values.insert(state.values.end(), first, first + count);
        };
        for (int slot = 0; slot < kModelSlotCount; ++slot) {
            auto* m = app.ModelSlot(slot);
            if (!m)
                continue;
            SeekModelFrame(*m, frame, app.PlaybackPhysicsMode());
            if (complexScene) {
                ModelApplyMorphs(m);
                SetPhysicsMode(m, 0, app.ModelSlots(), 0);
                SetPhysicsMode(m, 1, app.ModelSlots(), 0);
            }
            for (unsigned i = 0; i < m->boneCount; ++i) {
                values(m->boneTable[i].trans, 3);
                values(m->boneTable[i].rotQuat, 4);
                state.flags.push_back(m->boneTable[i].physicsDisabled);
                if (complexScene) {
                    values(m->boneTable[i].matInit, 16);
                    values(m->boneTable[i].matWorld, 16);
                }
            }
            for (unsigned i = 0; i < m->morphCount; ++i)
                values(&m->morphs[i].value, 1);
        }
        ReloadModels(&app);
        values(app.CameraPosition(), 3);
        values(app.CameraRotation(), 3);
        values(&app.CameraDistance(), 1);
        values(&app.CameraFov(), 1);
        state.flags.insert(state.flags.end(), {app.CameraParentModel(), app.CameraParentBone(),
                                               app.CameraPerspective()});
        for (int slot = 0; slot < mdl::kAccessorySlotCount; ++slot) {
            auto* a = app.AccessorySlot(slot);
            if (!a)
                continue;
            ApplyAccessoryTrack(&app, slot);
            values(a->position, 3);
            values(a->rotation, 3);
            values(&a->scale, 1);
            values(&a->opacity, 1);
            state.flags.insert(state.flags.end(),
                               {a->parentModel, a->parentBone, a->visible, a->shadowEnabled});
        }
        result.push_back(std::move(state));
    }
    result.pop_back();
    return result;
}
void CompareFrames(const std::vector<FrameState>& a, const std::vector<FrameState>& b) {
    Check(a.size() == b.size(), "fixed-frame snapshot count");
    for (std::size_t frame = 0; frame < a.size(); ++frame) {
        Check(a[frame].flags == b[frame].flags, "fixed-frame state flags and attachments");
        Check(a[frame].values.size() == b[frame].values.size(), "fixed-frame value count");
        for (std::size_t i = 0; i < a[frame].values.size(); ++i)
            Near(a[frame].values[i], b[frame].values[i], "fixed-frame scene state");
    }
}

std::vector<unsigned char> ReadFile(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    Check(in.good(), "read exported file");
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
void CompareVmd(const std::filesystem::path& before, const std::filesystem::path& after) {
    auto a = ReadFile(before), b = ReadFile(after);
    const auto normalize = [](std::vector<unsigned char>& data) {
        Check(data.size() >= 54, "complete VMD header");
        // Only fixed-width header/name string tails are unspecified padding.
        for (const auto& field : {std::pair<std::size_t, std::size_t>{0, 30}, {30, 50}}) {
            bool padding = false;
            for (std::size_t i = field.first; i < field.second; ++i) {
                if (padding)
                    data[i] = 0;
                else if (data[i] == 0)
                    padding = true;
            }
        }
    };
    normalize(a);
    normalize(b);
    Check(a == b, "VMD records survive save/load/save");
}

// Optional local oracle input: native pointer addresses plus the exact records
// consumed by the original writer, seek and undo functions. No original code
// is included in the dump.
void DumpReference(Fixture& f) {
    if (referenceDirectory.empty())
        return;
    std::filesystem::create_directories(referenceDirectory);
    std::ofstream out(referenceDirectory / "memory.bin", std::ios::binary);
    const auto region = [&](const void* ptr, std::size_t size) {
        if (!ptr || !size)
            return;
        const std::uint64_t address = reinterpret_cast<std::uintptr_t>(ptr), length = size;
        out.write(reinterpret_cast<const char*>(&address), 8);
        out.write(reinterpret_cast<const char*>(&length), 8);
        out.write(static_cast<const char*>(ptr), size);
    };
    auto& app = *f.app;
    region(&app.state, sizeof app.state);
    region(f.renderer.get(), sizeof(D3DRenderer));
    for (int slot = 0; slot < kModelSlotCount; ++slot) {
        auto* m = app.ModelSlot(slot);
        if (!m)
            continue;
        region(m, sizeof(*m));
        region(m->boneTable, sizeof(mdl::BoneRecord) * m->boneCount);
        region(m->bonePhysicsState, m->boneCount);
        region(m->boneSelection, m->boneCount);
        region(m->morphs, sizeof(mdl::MorphRecord) * m->morphCount);
        region(m->ikChains, sizeof(mdl::IkChain) * m->ikChainCount);
        region(m->displayGroups, sizeof(mdl::DisplayGroup) * m->groupCount);
        region(m->boneOrderTable, sizeof(mdl::BoneOrderEntry) * m->boneOrderCount);
        region(m->boneKeys, sizeof(mdl::BoneKey) * mdl::kBoneKeyCapacity);
        region(m->morphKeys, sizeof(mdl::MorphKey) * mdl::kMorphKeyCapacity);
        region(m->displayKeys, sizeof(mdl::DisplayKey) * mdl::kDisplayKeyCapacity);
        for (const auto& ring : m->undoRings)
            for (const auto& record : ring.slots) {
                const bool keys = record.operation == mdl::UndoOperation::BoneKeys ||
                                  record.operation == mdl::UndoOperation::ChainedBoneKeys;
                region(record.bonePose,
                       sizeof(mdl::BonePoseSnapshot) * (keys ? m->boneCount : record.recordCount));
                region(record.keySnapshots, sizeof(mdl::BoneKeyUndoEntry) * record.recordCount);
            }
        for (std::size_t key = 0; key < mdl::kDisplayKeyCapacity; ++key) {
            region(mdl::IkStates(m->displayKeys[key]), m->ikChainCount);
            region(mdl::SelectorStates(m->displayKeys[key]),
                   sizeof(mdl::BoneReference) * m->boneOrderCount);
        }
    }
    region(app.CameraKeys(), sizeof(mdl::CameraKey) * mdl::kTimelineKeyCapacity);
    region(app.LightKeys(), sizeof(mdl::LightKey) * mdl::kTimelineKeyCapacity);
    region(app.ShadowKeys(), sizeof(mdl::SelfShadowKey) * mdl::kTimelineKeyCapacity);
    region(app.GravityKeys(), sizeof(mdl::GravityKey) * mdl::kTimelineKeyCapacity);
    for (int slot = 0; slot < mdl::kAccessorySlotCount; ++slot) {
        if (!app.AccessorySlot(slot))
            continue;
        region(app.AccessorySlot(slot), sizeof(mdl::AccessoryRecord));
        region(app.AccessoryKeys(slot), sizeof(mdl::AccessoryKey) * mdl::kTimelineKeyCapacity);
    }
    Check(out.good(), "write original comparison input");
    auto& m = *app.ModelSlot(0);
    std::size_t keyCount = m.boneCount;
    for (std::size_t i = keyCount; i < mdl::kBoneKeyCapacity; ++i)
        if (m.boneKeys[i].frame != 0)
            keyCount = i + 1;
    const auto hex = [](const void* source, std::size_t length) {
        static constexpr char digits[] = "0123456789abcdef";
        const auto* bytes = static_cast<const unsigned char*>(source);
        std::string result;
        for (std::size_t i = 0; i < length; ++i) {
            result += digits[bytes[i] >> 4];
            result += digits[bytes[i] & 15];
        }
        return result;
    };
    const auto pose = [&]() {
        std::string result;
        for (unsigned i = 0; i < m.boneCount; ++i)
            result += hex(m.boneTable[i].trans, 28);
        for (unsigned i = 0; i < m.morphCount; ++i)
            result += hex(&m.morphs[i].value, 4);
        return result;
    };
    std::ofstream metadata(referenceDirectory / "input.json");
    metadata << "{\"app\":" << reinterpret_cast<std::uintptr_t>(&app.state)
             << ",\"project_path_address\":" << reinterpret_cast<std::uintptr_t>(app.EnvFileName())
             << ",\"complex\":" << (complexScene ? "true" : "false")
             << ",\"pointer_width\":" << sizeof(void*)
             << ",\"model\":" << reinterpret_cast<std::uintptr_t>(&m)
             << ",\"bone_table\":" << reinterpret_cast<std::uintptr_t>(m.boneTable)
             << ",\"bone_count\":" << m.boneCount << ",\"bone_stride\":" << sizeof(mdl::BoneRecord)
             << ",\"pose_offset\":" << offsetof(mdl::BoneRecord, trans)
             << ",\"morph_table\":" << reinterpret_cast<std::uintptr_t>(m.morphs)
             << ",\"morph_count\":" << m.morphCount
             << ",\"morph_stride\":" << sizeof(mdl::MorphRecord)
             << ",\"morph_value_offset\":" << offsetof(mdl::MorphRecord, value)
             << ",\"renderer\":" << reinterpret_cast<std::uintptr_t>(f.renderer.get())
             << ",\"device_offset\":" << offsetof(D3DRenderer, device)
             << ",\"key_pointer_address\":" << reinterpret_cast<std::uintptr_t>(&m.boneKeys)
             << ",\"key_bytes\":" << sizeof(mdl::BoneKey) * keyCount
             << ",\"undo_cursor_address\":" << reinterpret_cast<std::uintptr_t>(&m.UndoCursor())
             << ",\"model_slots_address\":" << reinterpret_cast<std::uintptr_t>(&app.ModelSlot(0))
             << ",\"accessory_slots_address\":"
             << reinterpret_cast<std::uintptr_t>(&app.AccessorySlot(0))
             << ",\"physics_address\":" << reinterpret_cast<std::uintptr_t>(&app.Physics())
             << ",\"physics_reset_address\":"
             << reinterpret_cast<std::uintptr_t>(&app.PhysicsResetPending())
             << ",\"frame_address\":" << reinterpret_cast<std::uintptr_t>(&app.CurrentFrame())
             << ",\"camera_fields\":[";
    bool first = true;
    for (const void* field :
         {static_cast<void*>(app.CameraPosition()), static_cast<void*>(app.CameraRotation()),
          static_cast<void*>(&app.CameraDistance()), static_cast<void*>(&app.CameraFov()),
          static_cast<void*>(&app.CameraParentModel()), static_cast<void*>(&app.CameraParentBone()),
          static_cast<void*>(&app.CameraPerspective())}) {
        if (!first)
            metadata << ',';
        first = false;
        metadata << reinterpret_cast<std::uintptr_t>(field);
    }
    auto& accessory = *app.AccessorySlot(3);
    metadata << "],\"accessory_fields\":[";
    first = true;
    for (const void* field :
         {static_cast<void*>(accessory.position), static_cast<void*>(accessory.rotation),
          static_cast<void*>(&accessory.scale), static_cast<void*>(&accessory.opacity),
          static_cast<void*>(&accessory.parentModel), static_cast<void*>(&accessory.parentBone),
          static_cast<void*>(&accessory.visible), static_cast<void*>(&accessory.shadowEnabled)}) {
        if (!first)
            metadata << ',';
        first = false;
        metadata << reinterpret_cast<std::uintptr_t>(field);
    }
    metadata << "],\"fixed_frames\":[";
    first = true;
    for (int frame : {0, 6, 12, 24, 48}) {
        SeekModelFrame(m, frame, app.PlaybackPhysicsMode());
        app.CurrentFrame() = frame;
        ReloadModels(&app);
        ApplyAccessoryTrack(&app, 3);
        if (complexScene) {
            ModelApplyMorphs(&m);
            SetPhysicsMode(&m, 0, app.ModelSlots(), 0);
            SetPhysicsMode(&m, 1, app.ModelSlots(), 0);
        }
        if (!first)
            metadata << ',';
        first = false;
        metadata << "{\"frame\":" << frame << ",\"pose\":\"" << pose() << "\",\"camera\":\""
                 << hex(app.CameraPosition(), 12) << hex(app.CameraRotation(), 12)
                 << hex(&app.CameraDistance(), 4) << hex(&app.CameraFov(), 4)
                 << hex(&app.CameraParentModel(), 4) << hex(&app.CameraParentBone(), 4)
                 << hex(&app.CameraPerspective(), 1) << "\",\"accessory\":\""
                 << hex(accessory.position, 12) << hex(accessory.rotation, 12)
                 << hex(&accessory.scale, 4) << hex(&accessory.opacity, 4)
                 << hex(&accessory.parentModel, 4) << hex(&accessory.parentBone, 4)
                 << hex(&accessory.visible, 1) << hex(&accessory.shadowEnabled, 1) << '"';
        if (complexScene) {
            metadata << ",\"matrices\":\"";
            for (unsigned i = 0; i < m.boneCount; ++i)
                metadata << hex(m.boneTable[i].matInit, 64) << hex(m.boneTable[i].matWorld, 64);
            metadata << '"';
        }
        metadata << '}';
    }
    app.CurrentFrame() = 24;
    ReloadModels(&app);
    ApplyAccessoryTrack(&app, 3);
    SeekModelFrame(m, 24, app.PlaybackPhysicsMode());
    metadata << "],\"undo\":";
    std::int32_t frame = 24;
    UndoModelEdit(&m, frame);
    const auto undo = [&](std::int32_t currentFrame) {
        metadata << "{\"frame\":" << currentFrame << ",\"cursor\":" << m.UndoCursor()
                 << ",\"keys\":\"" << hex(m.boneKeys, sizeof(mdl::BoneKey) * keyCount)
                 << "\",\"pose\":\"" << pose() << "\"}";
    };
    undo(frame);
    RedoModelEdit(&m, frame);
    metadata << ",\"redo\":";
    undo(frame);
    metadata << '}';
}

void RoundTripGlobalEdits(Fixture& f, const wchar_t* name) {
    auto& app = *f.app;
    const auto snapshot = [](const auto* keys) {
        return std::array{keys[0], keys[1], keys[2]};
    };
    const auto cameras = snapshot(app.CameraKeys());
    const auto lights = snapshot(app.LightKeys());
    const auto shadows = snapshot(app.ShadowKeys());
    const auto gravity = snapshot(app.GravityKeys());
    const auto frame = app.CurrentFrame();
    SaveProject(f, name, "global");
    f.Reload(name);
    Check(app.CameraMode() && app.CurrentFrame() == frame && !app.SceneModified(),
          "reopen edited camera timeline at saved frame");
    const auto compare = [](const auto& before, const auto* keys, const char* track) {
        for (std::size_t i = 0; i < before.size(); ++i) {
            Check(keys[i].frame == before[i].frame, track);
            if (!i || before[i].frame)
                Check(!std::memcmp(&keys[i], &before[i], sizeof keys[i]), track);
        }
    };
    compare(cameras, app.CameraKeys(), "camera records after reload");
    compare(lights, app.LightKeys(), "light records after reload");
    compare(shadows, app.ShadowKeys(), "self-shadow records after reload");
    compare(gravity, app.GravityKeys(), "gravity records after reload");
    if (!referenceDirectory.empty()) {
        const auto resaved = std::filesystem::path(name).stem().wstring() + L"-reloaded.pmm";
        f.Save(resaved.c_str());
    }
}

void ExerciseGlobalClipboard() {
    Fixture f(true);
    Check(f.ready, "global clipboard fixture");
    auto& app = *f.app;
    app.CameraMode() = 1;
    app.CurrentFrame() = 50;
    const auto path = f.directory / L"triangle.x";
    WriteAccessory(path);
    constexpr int slot = mdl::kAccessorySlotCount - 1;
    auto& accessory = AddFixtureAccessory(f, slot, path, "upper");
    accessory.position[0] = 6.25f;
    accessory.visible = 1;
    accessory.shadowEnabled = 1;
    app.CameraDistance() = -33.0f;
    app.CameraPositionY() = 12.5f;
    app.CameraFov() = 47;
    app.CameraPerspective() = 1;
    app.LightColor()[0] = 0.375f;
    app.LightDirection()[1] = -0.75f;
    app.SelfShadowMode() = 2;
    app.ShadowDistance() = 0.03125f;
    app.GravityX() = 0.25f;
    app.GravityNoise() = 17;
    app.GravityNoiseEnabled() = 1;
    RegisterCameraState(&app, 10);
    RegisterLightState(&app, 6);
    RegisterSelfShadowState(&app, 12);
    RegisterGravityKeyCurrent(&app, 8);
    RegisterAccessoryKey(&app, 14, slot);
    app.CameraKeys()[1].interpolation[3][5] = 75;
    CommandDispatch(nullptr, panel::kCopyFramesButton);
    const auto& counts = app.ClipboardCounts();
    Check(counts.cameras == 1 && counts.lights == 1 && counts.shadows == 1 &&
              counts.gravity == 1 && counts.accessories == 1,
          "copy one selected key per global and accessory track");
    Check(app.LightClipboard()[0].frame == 0 && app.GravityClipboard()[0].frame == 2 &&
              app.CameraClipboard()[0].frame == 4 && app.ShadowClipboard()[0].frame == 6 &&
              app.AccessoryClipboard()[0].frameOffset == 8,
          "all copied tracks use the earliest selected frame as their origin");

    auto& pasted = app.AccessoryKeys(slot)[2];
    pasted.reserved[0] = 0x57;
    pasted.reservedSelection[1] = 0xab;
    app.PhysicsResetPending() = 0;
    CommandDispatch(nullptr, panel::kPasteButton);
    Check(!app.PhysicsResetPending() && app.LastRegisteredFrame() == 58,
          "global paste extends the timeline without requesting a physics reset");
    const auto checkPaste = [](const auto* keys, unsigned frame) {
        Check(!keys[1].selected && keys[1].next == 2 && keys[2].selected &&
                  keys[2].frame == frame && keys[2].previous == 1 && !keys[2].next,
              "paste selects only the new key and links it after the source");
    };
    checkPaste(app.LightKeys(), 50);
    checkPaste(app.GravityKeys(), 52);
    checkPaste(app.CameraKeys(), 54);
    checkPaste(app.ShadowKeys(), 56);
    checkPaste(app.AccessoryKeys(slot), 58);
    Check(app.LightKeys()[2].direction[1] == -0.75f && app.GravityKeys()[2].noise == 17 &&
              app.GravityKeys()[2].noiseEnabled && app.GravityKeys()[2].direction[0] == 0.25f &&
              app.CameraKeys()[2].distance == -33.0f && app.CameraKeys()[2].interpolation[3][5] == 75 &&
              app.ShadowKeys()[2].mode == 2 && app.ShadowKeys()[2].distance == 0.03125f,
          "pasted global keys preserve their source values");
    Check(pasted.position[0] == 6.25f && pasted.visible && pasted.shadowEnabled &&
              pasted.reserved[0] == 0x57 && pasted.reservedSelection[1] == 0xab,
          "pasting an accessory changes only the named fields");

    CommandDispatch(nullptr, panel::kDeleteFramesButton);
    Check(!pasted.frame && !app.GravityKeys()[2].frame && !app.GravityKeys()[1].next &&
              app.GravityKeys()[2].noise == 10 && !app.GravityKeys()[2].noiseEnabled,
          "deleting the pasted keys releases their slots and resets gravity defaults");
    CommandDispatch(nullptr, panel::kPasteButton);
    checkPaste(app.GravityKeys(), 52);
    checkPaste(app.AccessoryKeys(slot), 58);
    app.ReleaseClipboardBuffers();

    // In camera mode the loader keeps the saved view and physics settings,
    // but refreshes the light and self-shadow from the current frame.
    app.CurrentFrame() = 58;
    RefreshGlobalTracks(&app);
    app.CameraDistance() = -90.0f;
    app.LightColor()[0] = 0.75f;
    app.ShadowDistance() = 0.02f;
    app.state.selfShadowEnabled = 0;
    app.GravityX() = -0.5f;
    app.GravityNoise() = 31;
    app.GravityNoiseEnabled() = 0;
    RoundTripGlobalEdits(f, L"pasted.pmm");
    Check(app.CameraDistance() == -90.0f && app.CameraPositionY() == 12.5f &&
              app.CameraFov() == 47 && app.CameraPerspective(), "restore unregistered camera edit");
    Check(app.LightColor()[0] == 0.375f && app.LightDirection()[1] == -0.75f,
          "reload light from track");
    Check(!app.state.selfShadowEnabled && app.SelfShadowMode() == 2 &&
              app.ShadowDistance() == 0.03125f, "shadow enable is independent of the key mode");
    Check(app.GravityX() == -0.5f && app.GravityNoise() == 31 && !app.GravityNoiseEnabled(),
          "restore live gravity independently of registered gravity");
    RefreshGlobalTracks(&app);
    Check(app.CameraDistance() == -33.0f && app.GravityX() == 0.25f &&
              app.GravityNoise() == 17 && app.GravityNoiseEnabled(),
          "subsequent seek restores camera and gravity from their keys");

    app.CameraKeys()[0].selected = app.ShadowKeys()[0].selected = 1;
    app.LightKeys()[0].selected = 1;
    app.AccessoryKeys(slot)[0].selected = app.GravityKeys()[0].selected = 1;
    CommandDispatch(nullptr, panel::kDeleteFramesButton);
    Check(app.CameraKeys()[0].next == 1 && app.AccessoryKeys(slot)[0].next == 1 &&
              !app.LightKeys()[0].next && !app.ShadowKeys()[0].next && !app.GravityKeys()[0].next,
          "deleting frame zero keeps the camera and accessory links only");
    Check(app.CameraKeys()[0].eye[1] == 10.0f && app.CameraKeys()[0].distance == -45.0f &&
              app.GravityKeys()[0].acceleration == 9.8f && app.GravityKeys()[0].direction[1] == -1,
          "camera and gravity restore their frame-zero defaults");
    RoundTripGlobalEdits(f, L"deleted.pmm");
    Check(app.LightKeys()[1].frame == 6 && app.GravityKeys()[1].frame == 8 &&
              app.ShadowKeys()[1].frame == 12, "PMM retains occupied slots detached from the head");
    RefreshGlobalTracks(&app);
    Check(app.CameraDistance() == -33.0f && app.LightColor()[0] == 0.602f &&
              app.ShadowDistance() == 0.01125f && app.GravityNoise() == 10,
          "seeking follows the saved links, ignoring detached slots");
}

void CheckLinkedTracks(MMDApp& app) {
    auto* model = app.ModelSlot(0);
    Check(model && app.ModelSlot(7) && model->boneOrderCount && model->ikChainCount,
          "linked model slots and selectors");
    const auto& parent = model->boneOrderTable[0];
    const auto& key = model->displayKeys[3];
    const auto& link = mdl::SelectorStates(key)[0];
    Check(parent.windowStart == 12 && parent.windowEnd == 48 && parent.linkedModel == 7 &&
              parent.linkedBone == 1, "external parent interval and current binding");
    Check(model->displayKeys[0].next == 3 && key.frame == 12 && key.next == 4 &&
              key.visible && !mdl::IkStates(key)[0] &&
              link.modelIndex == 7 && link.boneIndex == 1,
          "display key, IK switch and linked bone");
    constexpr auto slot = mdl::kTimelineKeyCapacity - 1;
    Check(app.GravityKeys()[0].next == slot && app.GravityKeys()[slot].noise == 19 &&
              app.GravityKeys()[slot].noiseEnabled && app.GravityKeys()[slot].frame == 36 &&
              app.ShadowKeys()[0].next == slot && app.ShadowKeys()[slot].distance == .015625f &&
              app.LightKeys()[0].next == slot && app.LightKeys()[slot].color[0] == .75f,
          "sparse gravity, shadow and light keys in the final storage slot");
}

void ExerciseSceneMotion(Fixture& f) {
    auto& app = *f.app;
    app.CurrentFrame() = 24;
    RefreshGlobalTracks(&app);
    const auto gravity = app.GravityMagnitude();
    const auto parent = app.AccessorySlot(3)->parentModel;
    const auto bone = app.AccessorySlot(3)->parentBone;
    app.GravityKeys()[0].selected = 1;
    app.CameraKeys()[24].selected = 1;
    app.LightColor()[0] = .625f;
    RegisterLightState(&app, 24);
    app.SelfShadowMode() = 2;
    app.ShadowDistance() = .013f;
    RegisterSelfShadowState(&app, 24);
    const auto motion = f.directory / L"bound.vmd";
    SaveVmdFile(app, motion.c_str());

    app.CameraKeys()[24].fov = 53;
    app.LightKeys()[app.LightKeys()[0].next].color[0] = .125f;
    app.ShadowKeys()[app.ShadowKeys()[0].next].mode = 0;
    app.GravityMagnitude() = 2;
    LoadVmdMotion(app, motion.c_str());
    const auto check = [&] {
        const auto& camera = app.CameraKeys()[24];
        Check(app.CurrentFrame() == 24 && camera.parentModel == -1 && !camera.parentBone &&
                  app.CameraParentModel() == -1 && camera.fov == 42 && app.CameraFov() == 42 &&
                  app.CameraPerspective() && app.LightColor()[0] == .625f &&
                  app.SelfShadowMode() == 2 && app.ShadowDistance() == .013f,
              "VMD overrides the bound camera, light and shadow at the current frame");
        Check(app.GravityMagnitude() == gravity && app.AccessorySlot(3)->parentModel == parent &&
                  app.AccessorySlot(3)->parentBone == bone,
              "scene motion preserves gravity and the accessory parent");
    };
    check();
    SaveProject(f, L"motion-merged.pmm");
    f.Reload(L"motion-merged.pmm");
    check();
    RefreshGlobalTracks(&app);
    check();
}

void Exercise(Fixture& f) {
    auto& app = *f.app;
    SeedAnimatedScene(f);
    const auto key = app.ModelSlot(0)->boneKeys[1].next;
    const auto expectedCamera = app.CameraKeys()[24];
    const int parentSlot = expectedCamera.parentModel;
    const int parentBone = expectedCamera.parentBone;
    const auto expectedFrames = EvaluateFrames(f);
    wcscpy_s(app.EnvFileName(), 256, (f.directory / L"edited.pmm").c_str());
    DumpReference(f);
    SaveProject(f, L"edited.pmm");
    if (!referenceDirectory.empty())
        std::filesystem::copy_file(f.directory / L"edited.pmm", referenceDirectory / "port.pmm",
                                   std::filesystem::copy_options::overwrite_existing);
    auto* const floor = app.Physics()->groundBody;
    floor->setDeactivationTime(2.5f);
    f.Reload(L"edited.pmm");
    Check(app.Physics()->groundBody->getCollisionFlags() == -1 &&
              app.Physics()->groundBody->getDeactivationTime() == 2.5f,
          "PMM disables floor contact without changing the Bullet sleep timer");
    if (complexScene) {
        CheckLinkedTracks(app);
        Check(app.ModelSlot(0)->displayKeys[3].allocated, "display key selection survives reload");
    }
    auto* loaded = app.ModelSlot(0);
    Check(loaded && app.ModelSlot(7), "reload preserves sparse model slots");
    Check(app.SelectedModelSlot() == 0 && app.MainModelComboSelection() == 1,
          "model mode restores the selected model and its combo index");
    Check(app.CameraParentModel() == parentSlot && app.CameraParentBone() == parentBone,
          "restore the live camera attachment independently of model order");
    Check(loaded->undoRings[0].slots[loaded->UndoCursor()].operation == mdl::UndoOperation::Empty,
          "project reload starts with empty undo history");
    CompareFrames(expectedFrames, EvaluateFrames(f));
    Check(loaded->comboSelIndex == 1 && loaded->comboSelIndex2 == 2 &&
              app.ModelSlot(7)->comboSelIndex2 == 1,
          "reload model calculation and display order");
    Near(loaded->edgeScale, 1.37f, "reload edge thickness");
    Check(loaded->frameRegistrationSelection == 4, "reload model tail selection");
    const auto loadedKey = loaded->boneKeys[1].next;
    Check(loadedKey == key && loaded->boneKeys[loadedKey].frame == 24, "reload bone chain");
    Near(loaded->boneKeys[loadedKey].position[0], 3.25f, "reload bone key translation");
    Check(loaded->boneKeys[loadedKey].interpolation[0] == 33, "reload bone interpolation");
    Check(loaded->boneKeys[loadedKey].physicsDisabled == 1, "reload bone physics flag");
    const auto morphKey = loaded->morphKeys[1].next;
    Check(morphKey && loaded->morphKeys[morphKey].frame == 24, "reload morph chain");
    Near(loaded->morphKeys[morphKey].value, .75f, "reload morph weight");
    Check(std::memcmp(expectedCamera.interpolation, app.CameraKeys()[24].interpolation, 24) == 0,
          "reload camera interpolation");
    Check(app.CameraKeys()[24].parentModel == parentSlot &&
              app.CameraKeys()[24].parentBone == parentBone,
          "reload camera parent");
    Near(app.CameraKeys()[24].distance, -31.5f, "reload camera distance");
    Check(app.PlaybackPhysicsMode() == (complexScene ? 0 : 2) && app.state.gravityNoise == 17 &&
              app.state.gravityNoiseEnabled == 1 && app.state.floorVisible == 0,
          "reload physics settings");
    Near(app.state.gravityMagnitude, 7.5f, "reload gravity magnitude");
    Near(app.state.gravityX, .25f, "reload gravity X");
    Near(app.state.gravityY, -1, "reload gravity Y");
    Near(app.state.gravityZ, .5f, "reload gravity Z");
    auto* acc = app.AccessorySlot(3);
    Check(acc && acc->parentModel == parentSlot && acc->parentBone == parentBone,
          "reload accessory attachment");
    Near(acc->opacity, .75f, "reload accessory opacity");
    Near(acc->scale, 1.25f, "reload accessory scale");
    Check(app.AccessoryKeys(3)[app.AccessoryKeys(3)[0].next].frame == 24, "reload accessory key");
    SeekModelFrame(*loaded, 24, app.PlaybackPhysicsMode());
    Near(loaded->boneTable[1].trans[0], 3.25f, "fixed-frame reloaded bone pose");
    Near(loaded->morphs[1].value, .75f, "fixed-frame reloaded morph pose");
    SaveProject(f, L"reloaded.pmm");
    f.Pick(panel::kMainComboModel, 0);
    ApplyModelComboSelection(&app);
    SaveProject(f, L"camera-mode.pmm");
    f.Reload(L"camera-mode.pmm");
    Check(app.CameraMode() && app.MainModelComboSelection() == 2,
          "camera mode retains the combo index read from the last model record");
    Check(app.CameraParentModel() == parentSlot && app.CameraParentBone() == parentBone,
          "camera mode restores the saved parent model and bone");
    ExerciseSceneMotion(f);

    f.Reload(L"reloaded.pmm");
    CompareFrames(expectedFrames, EvaluateFrames(f));
    Near(app.ModelSlot(0)->boneKeys[key].position[0], 3.25f, "second PMM generation");
}

void ExerciseHighAccessorySlot(Fixture& f) {
    auto& app = *f.app;
    constexpr int highSlot = 254;
    auto& accessory = AddFixtureAccessory(f, highSlot, f.directory / L"triangle.x", "upper");
    accessory.parentModel = -1;
    accessory.position[0] = 8.5f;
    RegisterAccessoryKey(&app, 36, highSlot);
    for (int slot : {3, highSlot}) {
        app.SelectedAccessorySlot() = static_cast<unsigned char>(slot);
        f.Pick(panel::kAccessoryCombo, app.AccessorySlot(slot)->order);
        const auto* project = slot == highSlot ? L"high-selected.pmm" : L"high-slot.pmm";
        SaveProject(f, project);
        f.Reload(project);
        Check(app.AccessorySlot(3) && app.AccessorySlot(highSlot) &&
                  std::strcmp(app.AccessorySlot(highSlot)->name, "upper") == 0,
              "reload both sparse accessory records");
        Check(app.SelectedAccessorySlot() == slot &&
                  SendDlgItemMessageA(f.window, panel::kAccessoryCombo, CB_GETCURSEL, 0, 0) ==
                      (slot == highSlot ? 1 : 0),
              "restore the selected accessory slot and its combo entry");
        const auto* keys = app.AccessoryKeys(highSlot);
        Check(keys[keys[0].next].frame == 36, "reload last accessory slot's keyframe");
        Near(keys[keys[0].next].position[0], 8.5f, "reload last accessory slot's keyed position");
    }
}

void ExerciseMotionAndPose(Fixture& f) {
    auto& app = *f.app;
    app.SetSelectedModelSlot(0);
    app.CameraMode() = 0;
    app.CurrentFrame() = 0;
    auto& source = *app.SelectedModel();
    for (unsigned i = 0; i < source.boneCount; ++i)
        source.boneKeys[i].allocated = 1;
    for (unsigned i = 0; i < source.morphCount; ++i)
        source.morphKeys[i].allocated = 1;
    SaveVmdFile(app, (f.directory / L"motion.vmd").c_str());
    auto& target = f.LoadModel(8, 3);
    app.SetSelectedModelSlot(8);
    f.Pick(panel::kMainComboModel, 3);
    app.state.mainModelComboSelection = 3;
    RebuildTimelineTrackPanel(&app);
    LoadVmdMotion(app, (f.directory / L"motion.vmd").c_str());
    SeekModelFrame(target, 24, 0);
    Near(target.boneTable[1].trans[0], 3.25f, "VMD fixed-frame translation");
    Near(target.boneTable[1].rotQuat[2], .6f, "VMD fixed-frame quaternion");
    Near(target.morphs[1].value, .75f, "VMD fixed-frame morph");
    Check(target.boneKeys[target.boneKeys[1].next].interpolation[0] == 33,
          "VMD interpolation survives import");
    target.boneSelection[1] = 1;
    SaveVpdFile(app, (f.directory / L"pose.vpd").c_str());
    target.boneTable[1].trans[0] = -7;
    LoadVpdFile(app, (f.directory / L"pose.vpd").c_str());
    Near(target.boneTable[1].trans[0], 3.25f, "VPD pose import");
    std::int32_t frame = 0;
    UndoModelEdit(&target, frame);
    Near(target.boneTable[1].trans[0], -7, "VPD undo restores displaced pose");
    RedoModelEdit(&target, frame);
    Near(target.boneTable[1].trans[0], 3.25f, "VPD redo restores imported pose");
    SaveVpdFile(app, (f.directory / L"pose-again.vpd").c_str());
    Check(ReadFile(f.directory / L"pose.vpd") == ReadFile(f.directory / L"pose-again.vpd"),
          "VPD text survives save/load/save");
    SaveVmdFile(app, (f.directory / L"motion-again.vmd").c_str());
    CompareVmd(f.directory / L"motion.vmd", f.directory / L"motion-again.vmd");
    app.CameraMode() = 1;
    app.CurrentFrame() = 0;
    app.CameraKeys()[0].selected = app.CameraKeys()[24].selected = 1;
    SaveVmdFile(app, (f.directory / L"camera.vmd").c_str());
    const auto expected = app.CameraKeys()[24];
    std::memset(app.CameraKeys(), 0, sizeof(mdl::CameraKey) * mdl::kTimelineKeyCapacity);
    LoadVmdMotion(app, (f.directory / L"camera.vmd").c_str());
    const auto& camera = app.CameraKeys()[app.CameraKeys()[0].next];
    Check(camera.frame == 24 && camera.fov == 42, "VMD camera frame and FOV");
    Near(camera.distance, expected.distance, "VMD camera distance");
    Check(std::memcmp(camera.interpolation, expected.interpolation, 24) == 0,
          "VMD camera interpolation");
    SaveVmdFile(app, (f.directory / L"camera-again.vmd").c_str());
    CompareVmd(f.directory / L"camera.vmd", f.directory / L"camera-again.vmd");
}

void CheckCrossLoadedScene(Fixture& f, const std::vector<FrameState>& expected) {
    CompareFrames(expected, EvaluateFrames(f));
    auto& app = *f.app;
    auto* model = app.ModelSlot(0);
    Check(model && app.ModelSlot(7), "cross-load sparse model slots");
    if (complexScene)
        CheckLinkedTracks(app);
    Check(model->comboSelIndex == 1 && model->comboSelIndex2 == 2 &&
              app.ModelSlot(7)->comboSelIndex2 == 1,
          "cross-load independent model orders");
    const auto key = model->boneKeys[1].next;
    Check(key && model->boneKeys[key].previous == 1 && model->boneKeys[key].next == 0 &&
              model->boneKeys[key].frame == 24,
          "cross-load complete bone key chain");
    Check(model->boneKeys[key].interpolation[0] == 33 &&
              model->boneKeys[key].physicsDisabled == 1,
          "cross-load curve and per-bone physics flag");
    const int parentSlot = complexScene ? 0 : 7;
    const int parentBone = complexScene ? 6 : 1;
    Check(app.CameraKeys()[24].parentModel == parentSlot &&
              app.CameraKeys()[24].parentBone == parentBone &&
              app.AccessorySlot(3)->parentModel == parentSlot &&
              app.AccessorySlot(3)->parentBone == parentBone,
          "cross-load camera and accessory parents");
    Check(app.PlaybackPhysicsMode() == (complexScene ? 0 : 2) && app.state.floorVisible == 0 &&
              app.state.gravityNoise == 17 && app.state.gravityNoiseEnabled == 1,
          "cross-load physics configuration");
    Near(app.state.gravityMagnitude, 7.5f, "cross-load gravity");
}

void ExerciseCrossLoading(Fixture& f) {
    const auto expected = EvaluateFrames(f);
    for (const auto* name : {L"original.pmm", L"original-reloaded.pmm"}) {
        const auto source = referenceDirectory / name;
        Check(std::filesystem::is_regular_file(source), "original oracle PMM exists");
        f.Reload(source.c_str());
        CheckCrossLoadedScene(f, expected);
        const auto output = std::filesystem::path(name).stem().wstring() + L"-port-resaved.pmm";
        SaveProject(f, output.c_str());
    }
    std::puts("original-to-port cross-loading passed");
}

LRESULT CALLBACK SceneCommandProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam,
                                  UINT_PTR id, DWORD_PTR) {
    if (message == WM_COMMAND && HIWORD(wParam) == BN_CLICKED) {
        CommandDispatch(reinterpret_cast<HWND>(lParam), wParam);
        return 0;
    }
    if (message == WM_NCDESTROY)
        RemoveWindowSubclass(window, SceneCommandProc, id);
    return DefSubclassProc(window, message, wParam, lParam);
}

void ExerciseUiCommands(Fixture& f) {
    f.Reload(L"reloaded.pmm");
    auto& app = *f.app;
    auto& model = *app.ModelSlot(0);
    const unsigned selectedBone = complexScene ? 5 : 1;
    app.SetSelectedModelSlot(0);
    app.CameraMode() = 0;
    f.Pick(panel::kMainComboModel, 1);
    app.state.mainModelComboSelection = 1;
    model.selectedBone = selectedBone;
    std::memset(model.boneSelection, 0, model.boneCount);
    model.boneSelection[selectedBone] = 1;
    RebuildTimelineTrackPanel(&app);
    Check(SetWindowSubclass(f.window, SceneCommandProc, 1, 0) != FALSE,
          "install production command fixture");
    std::ofstream snapshots;
    if (!referenceDirectory.empty()) {
        snapshots.open(referenceDirectory / "ui-commands.json");
        snapshots << '[';
    }
    bool firstSnapshot = true;
    const auto command = [&](int id) {
        SendMessageA(GetDlgItem(f.window, id), BM_CLICK, 0, 0);
        Check(app.SceneModified() != 0, "UI command marks scene modified");
        Check(model.selectedBone == selectedBone && model.boneSelection[selectedBone] == 1,
              "UI command preserves bone selection");
        if (snapshots.is_open()) {
            if (!firstSnapshot)
                snapshots << ',';
            firstSnapshot = false;
            snapshots << "{\"id\":" << id << ",\"bone\":" << selectedBone
                      << ",\"frame\":" << app.CurrentFrame() << ",\"cursor\":" << model.UndoCursor()
                      << ",\"latest\":" << model.LatestUndoCursor() << ",\"undo_enabled\":"
                      << (IsWindowEnabled(GetDlgItem(f.window, panel::kUndoButton)) ? 1 : 0)
                      << ",\"redo_enabled\":"
                      << (IsWindowEnabled(GetDlgItem(f.window, panel::kRedoButton)) ? 1 : 0)
                      << ",\"physics_reset\":" << (app.PhysicsResetPending() ? 1 : 0)
                      << ",\"selection\":[";
            for (unsigned i = 0; i < model.boneCount; ++i) {
                if (i)
                    snapshots << ',';
                snapshots << static_cast<unsigned>(model.boneSelection[i]);
            }
            snapshots << ']' << ",\"keys\":\"";
            const auto* data = reinterpret_cast<const unsigned char*>(model.boneKeys);
            constexpr char digits[] = "0123456789abcdef";
            for (std::size_t i = 0; i < sizeof(mdl::BoneKey) * model.boneCount * 4; ++i)
                snapshots << digits[data[i] >> 4] << digits[data[i] & 15];
            snapshots << "\"}";
        }
    };
    app.CurrentFrame() = 36;
    model.boneTable[selectedBone].trans[0] = 4.5f;
    if (complexScene) {
        auto& axis = model.boneTable[selectedBone];
        axis.rotQuat[0] = .2f;
        axis.rotQuat[1] = .3f;
        axis.rotQuat[2] = .1f;
        axis.rotQuat[3] = std::sqrt(.86f);
    }
    const int startCursor = model.UndoCursor();
    command(panel::kRegisterFrameButton);
    const auto previous = model.boneKeys[selectedBone].next;
    const auto added = model.boneKeys[previous].next;
    Check(added && model.boneKeys[added].frame == 36 && model.UndoCursor() != startCursor,
          "register UI command adds a key and undo record");
    if (complexScene) {
        Near(model.boneKeys[added].rotation[0], .2f,
             "button registration retains edited quaternion X");
        Near(model.boneKeys[added].rotation[2], .1f,
             "button registration retains edited quaternion Z");
        Check((model.boneTable[selectedBone].flags & mdl::kBoneFlagLocalAxes) != 0,
              "generated PMX local-axis metadata survives reload");
    }
    model.boneTable[selectedBone].trans[0] = 6.25f;
    command(panel::kRegisterFrameButton);
    Check(model.boneKeys[previous].next == added && model.boneKeys[added].next == 0,
          "overwrite UI command preserves key-chain shape");
    Near(model.boneKeys[added].position[0], 6.25f, "overwrite UI value");
    for (std::size_t i = 0; i < mdl::kBoneKeyCapacity; ++i)
        model.boneKeys[i].allocated = 0;
    for (std::size_t i = 0; i < mdl::kMorphKeyCapacity; ++i)
        model.morphKeys[i].allocated = 0;
    for (std::size_t i = 0; i < mdl::kDisplayKeyCapacity; ++i)
        model.displayKeys[i].allocated = 0;
    model.boneKeys[added].allocated = 1;
    command(panel::kDeleteFramesButton);
    Check(model.boneKeys[previous].next == 0, "delete UI command unlinks the key");
    command(panel::kUndoButton);
    Check(model.boneKeys[previous].next == added, "undo UI command restores deleted key");
    Near(model.boneKeys[added].position[0], 6.25f, "undo delete restores overwritten value");
    Check(IsWindowEnabled(GetDlgItem(f.window, panel::kRedoButton)), "undo enables redo button");
    command(panel::kUndoButton);
    Near(model.boneKeys[added].position[0], 4.5f, "undo overwrite restores first value");
    command(panel::kUndoButton);
    Check(model.boneKeys[previous].next == 0 && model.UndoCursor() == startCursor,
          "continuous undo reaches the initial state");
    for (int i = 0; i < 3; ++i)
        command(panel::kRedoButton);
    Check(model.boneKeys[previous].next == 0 &&
              !IsWindowEnabled(GetDlgItem(f.window, panel::kRedoButton)) &&
              IsWindowEnabled(GetDlgItem(f.window, panel::kUndoButton)),
          "continuous redo restores deletion and button states");
    Check(app.PhysicsResetPending() != 0, "UI undo/redo requests pose refresh");
    if (snapshots.is_open())
        snapshots << ']';
    RemoveWindowSubclass(f.window, SceneCommandProc, 1);
    const auto expected = EvaluateFrames(f);
    SaveProject(f, L"ui-edited.pmm");
    f.Reload(L"ui-edited.pmm");
    CompareFrames(expected, EvaluateFrames(f));
    std::puts("UI command edit/undo/redo/save/reload passed");
}

void ExerciseProjectCycles(Fixture& f) {
    auto& app = *f.app;
    const auto reset = [&] {
        ResetAppState(&app);
        Check(!app.ModelSlot(0) && !app.ModelSlot(7) && !app.AccessorySlot(3) &&
                  !app.CameraKeys()[0].next && !app.GravityKeys()[0].next &&
                  !app.ShadowKeys()[0].next && !app.LightKeys()[0].next &&
                  !app.CameraClipboard() && !app.ClipboardCounts().cameras && app.CurrentFrame() == 0,
              "new project releases scene objects, clipboard and sparse tracks");
        f.device->AddRef();
        return f.device->Release();
    };
    const auto baseline = reset();
    const wchar_t* source = L"ui-edited.pmm";
    float weight = .375f;
    for (const auto* target : {L"cycle-1.pmm", L"cycle-2.pmm"}) {
        f.Reload(source);
        CheckLinkedTracks(app);
        auto& model = *app.ModelSlot(0);
        Check(!model.UndoCursor() && !model.displayKeys[3].allocated,
              "loaded model starts with empty undo history and retains the UI deselection");
        model.morphs[1].value = weight;
        RegisterMorphKeyCurrent(&model, 1, 48);
        SaveProject(f, target);
        f.Reload(target);
        CheckLinkedTracks(app);
        const auto& restored = *app.ModelSlot(0);
        const auto key = restored.morphKeys[restored.morphKeys[1].next].next;
        Check(key && restored.morphKeys[key].frame == 48 && restored.morphKeys[key].value == weight,
              "morph edit survives a full save and reopen");
        app.CameraMode() = 1;
        app.CameraKeys()[24].selected = 1;
        CommandDispatch(nullptr, panel::kCopyFramesButton);
        Check(app.CameraClipboard() && app.ClipboardCounts().cameras, "copy before new project");
        Check(reset() == baseline, "D3D9 device references return to the empty project baseline");
        source = target;
        weight += .25f;
    }
}

void CheckLegacyModel(MMDApp& app) {
    auto* model = app.ModelSlot(0);
    Check(model && !app.ModelSlot(7) && !app.ModelSlot(8), "v1 releases old model slots");
    Check(model->boneKeys[1].next == 2 && model->boneKeys[2].frame == 24,
          "v1 bone chain and pool index");
    Near(model->boneKeys[2].position[0], 2.5f, "v1 bone translation");
    Near(model->morphKeys[2].value, .625f, "v1 morph value");
}

void ExerciseLegacy(Fixture& f) {
    const auto modelPath = f.directory / L"legacy.pmd";
    WriteModel(modelPath);
    WriteLegacyScene(f.directory / L"legacy.pmm", modelPath);
    f.Reload(L"legacy.pmm");
    CheckLegacyModel(*f.app);
    SaveProject(f, L"upgraded.pmm");
    f.Reload(L"upgraded.pmm");
    auto* model = f.app->ModelSlot(0);
    Check(model && model->boneKeys[1].next == 2, "v1 to v2 preserves bone chain");
    SeekModelFrame(*model, 24, 0);
    Near(model->boneTable[1].trans[0], 2.5f, "v1 to v2 fixed-frame pose");
    Near(model->morphs[1].value, .625f, "v1 to v2 fixed-frame morph");
}

void ExerciseLegacyExtensions(Fixture& f) {
    const LegacyAccessory accessory{f.directory / L"triangle.x", 0, 1};
    WriteLegacyScene(f.directory / L"legacy-extended.pmm", f.directory / L"legacy.pmd",
                     BrokenLegacyChain::None, &accessory, LegacyTail::Extended);
    const auto check = [&] {
        auto& app = *f.app;
        const auto* model = app.ModelSlot(0);
        Check(model && model->additiveBlend && app.AccessorySlot(3) &&
                  app.AccessorySlot(3)->additiveBlend && model->edgeScale == 1.375f,
              "legacy blend and individual edge settings");
        Check(app.state.gravityNoise == 17 && app.state.gravityNoiseEnabled &&
                  app.ShadowKeys()[0].mode == 2 && app.ShadowKeys()[0].selected &&
                  app.state.blackBackgroundEnabled,
              "legacy physics, self-shadow track and background");
        const auto* cameras = app.CameraKeys();
        Check(cameras[0].parentModel == -1 && cameras[0].next == 5 && cameras[5].frame == 24 &&
                  cameras[5].parentModel == 0 && cameras[5].parentBone == 1 &&
                  app.CameraParentModel() == 0 && app.CameraParentBone() == 1,
              "unattached camera root permits sparse and live parent references");
        Check(app.Physics()->groundBody->getCollisionFlags() == 1 &&
                  app.Physics()->groundBody->getDeactivationTime() == 2.5f,
              "legacy floor contact is restored independently of the sleep timer");
        Check(app.state.cameraAttachmentBasis[13] == 3.25f && app.state.followCameraEnabled &&
                  app.CameraAttachmentTransformSuppressed() && app.state.floorVisible &&
                  model->comboSelIndex2 == 1,
              "camera basis, floor and model order survive the legacy upgrade");
    };
    f.app->Physics()->groundBody->setCollisionFlags(-1);
    f.app->Physics()->groundBody->setDeactivationTime(2.5f);
    f.Reload(L"legacy-extended.pmm");
    check();
    SaveProject(f, L"upgraded-extended.pmm");
    f.Reload(L"upgraded-extended.pmm");
    check();
    if (crossCheck) {
        f.Reload((referenceDirectory / L"legacy-extended-original.pmm").c_str());
        check();
        SaveProject(f, L"legacy-extended-port-resaved.pmm");
    }

    // The low byte of the sparse key count is 1. It must never become a matrix flag.
    WriteLegacyScene(f.directory / L"legacy-invalid-parent.pmm", f.directory / L"legacy.pmd",
                     BrokenLegacyChain::None, &accessory, LegacyTail::InvalidCameraParent);
    f.Reload(L"legacy-invalid-parent.pmm");
    Check(f.app->CameraKeys()[0].parentModel == -2 && f.app->CameraParentModel() == -1 &&
              f.app->CameraAttachmentBasis()._11 == 1.0f && !f.app->state.followCameraEnabled,
          "out-of-range legacy camera parent stops all later extensions");
}

void ExerciseLegacyAccessoryParents(Fixture& f) {
    const auto modelPath = f.directory / L"legacy.pmd";
    const auto accessoryPath = f.directory / L"triangle.x";
    const auto checkPanel = [&](int parentSlot) {
        auto& app = *f.app;
        const auto* accessory = app.AccessorySlot(3);
        Check(accessory && app.SelectedAccessorySlot() == 3 && accessory->parentModel == parentSlot &&
                  accessory->parentBone == 1,
              "restore the accessory slot and saved attachment");
        const auto* track = app.AccessoryKeys(3);
        Check(track[0].parentModel == parentSlot && track[0].parentBone == 1,
              "preserve the frame-zero attachment");
        const auto combo = [&](int control, UINT message) {
            return SendDlgItemMessageA(f.window, control, message, 0, 0);
        };
        const bool ground = parentSlot == -1;
        Check(combo(panel::kAccessoryCombo, CB_GETCURSEL) == 0 &&
                  combo(panel::kMainComboGround, CB_GETCURSEL) == (ground ? 0 : 1),
              "restore accessory and parent combo selections");
        Check(combo(panel::kAttachBoneCombo, CB_GETCOUNT) == (ground ? 0 : 2) &&
                  combo(panel::kAttachBoneCombo, CB_GETCURSEL) == (ground ? CB_ERR : 1),
              "ground clears the bone list and a model restores the child bone");
        if (!ground) {
            char bone[32]{};
            SendDlgItemMessageA(f.window, panel::kAttachBoneCombo, CB_GETLBTEXT, 1,
                                reinterpret_cast<LPARAM>(bone));
            Check(std::strcmp(bone, "child") == 0, "show the stored parent bone by name");
        }
    };
    for (int parentSlot : {0, -1}) {
        const LegacyAccessory accessory{accessoryPath, parentSlot, 1};
        const wchar_t* scene = parentSlot == -1 ? L"legacy-ground.pmm" : L"legacy-attached.pmm";
        WriteLegacyScene(f.directory / scene, modelPath, BrokenLegacyChain::None, &accessory);
        f.Reload(scene);
        checkPanel(parentSlot);
        const auto* upgraded = parentSlot == -1 ? L"upgraded-ground.pmm" : L"upgraded-attached.pmm";
        SaveProject(f, upgraded);
        f.Reload(upgraded);
        checkPanel(parentSlot);
    }
}

#ifdef MDS_COMPARE_PROJECTS
void ExchangeModelProjects(const std::filesystem::path& directory, bool exporting) {
    complexScene = true;
    if (exporting) {
        referenceDirectory = directory;
        comparisonRoot = directory;
    }
    Fixture f(true);
    Check(f.ready, "initialize model project exchange");
    SeedAnimatedScene(f);
    const auto expected = EvaluateFrames(f);
    if (exporting) {
        SaveProject(f, L"models.pmm");
        WriteLegacyScene(directory / L"legacy.pmm", f.directory / L"second.pmd");
        return;
    }

    for (const auto* writer : {L"original", L"port"}) {
        const auto project = directory / L"mixed" / writer / L"models.pmm";
        f.Reload(project.c_str());
        CheckCrossLoadedScene(f, expected);
        const auto* pmx = f.app->ModelSlot(0);
        const auto* pmd = f.app->ModelSlot(7);
        Check(pmx->pmxVertices && pmd->rawVertices && pmx->ikChainCount == 1 &&
                  std::filesystem::equivalent(pmx->path, directory / L"assets/complex.pmx") &&
                  std::filesystem::equivalent(pmd->path, directory / L"assets/second.pmd"),
              "load models from the other architecture's project directory");
        f.Save(L"resaved.pmm");
        f.Reload(L"resaved.pmm");
        CheckCrossLoadedScene(f, expected);
    }
    f.Reload((directory / L"legacy.pmm").c_str());
    CheckLegacyModel(*f.app);
}
#endif
} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc == 3 &&
        (std::wcscmp(argv[1], L"--reference") == 0 || std::wcscmp(argv[1], L"--cross-check") == 0)) {
        referenceDirectory = std::filesystem::absolute(argv[2]);
        crossCheck = std::wcscmp(argv[1], L"--cross-check") == 0;
    }
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    SetWindowsHookExA(WH_CBT, CloseUnexpectedDialog, nullptr, GetCurrentThreadId());
    try {
#ifdef MDS_COMPARE_PROJECTS
        if (argc == 5 && std::wcscmp(argv[1], L"--original") == 0) {
            const bool exporting = std::wcscmp(argv[3], L"--export-projects") == 0;
            Check(exporting || std::wcscmp(argv[3], L"--peer-projects") == 0,
                  "unknown model project exchange mode");
            if (exporting)
                original = std::make_unique<OriginalPhysicsModule>(argv[2]);
            ExchangeModelProjects(std::filesystem::absolute(argv[4]), exporting);
            Check(dialogs == 0, "no unexpected project exchange dialogs");
            return 0;
        }
        if (argc == 4 && std::wcscmp(argv[1], L"--original") == 0) {
            comparisonRoot = std::filesystem::absolute(argv[3]);
            original = std::make_unique<OriginalPhysicsModule>(argv[2]);
        }
#endif
        const auto rootReference = referenceDirectory;
        for (bool complex : {false, true}) {
            complexScene = complex;
            if (!rootReference.empty())
                referenceDirectory = complex ? rootReference / "complex" : rootReference;
            // Reference dumps contain scene records. The original loader uses its own device stubs.
            Fixture fixture(true);
            if (!fixture.ready) {
                std::puts("SKIP: D3D9 devices unavailable");
                return 77;
            }
            Exercise(fixture);
            if (crossCheck)
                ExerciseCrossLoading(fixture);
            if (!complex) {
                ExerciseMotionAndPose(fixture);
                ExerciseLegacy(fixture);
                ExerciseLegacyAccessoryParents(fixture);
                ExerciseLegacyExtensions(fixture);
            }
            ExerciseUiCommands(fixture);
            if (referenceDirectory.empty()) {
                if (complex)
                    ExerciseProjectCycles(fixture);
                else
                    ExerciseHighAccessorySlot(fixture);
            }
        }
        if (!rootReference.empty())
            referenceDirectory = rootReference / "global";
        ExerciseGlobalClipboard();
        Check(dialogs == 0, "no unexpected dialogs");
        std::puts("scene roundtrip passed");
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "scene roundtrip: %s\n", e.what());
        return 1;
    }
}
