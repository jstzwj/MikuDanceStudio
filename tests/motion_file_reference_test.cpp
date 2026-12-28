#include "mikudancestudio/motion_files.hpp"
#include "original_model.hpp"

namespace {
using Path = std::filesystem::path;
constexpr bool x64 = sizeof(void*) == 8;
Path peerDirectory;
bool expectVsqError = false;
int expectedLimits = 0;

LRESULT CALLBACK MotionDialog(int code, WPARAM window, LPARAM data) {
    if ((expectVsqError || expectedLimits > 0) && code == HCBT_ACTIVATE) {
        auto dialog = reinterpret_cast<HWND>(window);
        char title[64]{}, text[128]{};
        GetWindowTextA(dialog, title, sizeof title);
        GetDlgItemTextA(dialog, 0xffff, text, sizeof text);
        if (expectVsqError && !std::strcmp(title, "vsq analysis") &&
            !std::strcmp(text, "vsq analysis error!!")) {
            expectVsqError = false;
        } else if (expectedLimits > 0 && !std::strcmp(title, "register frame") &&
                   !std::strcmp(text, "You cannot regist over 10000point.\n"
                                      "Please execute 'delete unused frame'")) {
            --expectedLimits;
        } else {
            return CloseUnexpectedDialog(code, window, data);
        }
        SendMessageA(dialog, WM_COMMAND, IDOK, 0);
        return CallNextHookEx(nullptr, code, window, data);
    }
    return CloseUnexpectedDialog(code, window, data);
}

Path InputFile(const Path& local) {
    return peerDirectory.empty() ? local : peerDirectory / local.filename();
}

void OriginalMotion(OriginalPhysicsModule& mmd, MMDApp& app, const Path& file, bool save) {
    using Motion = int(__thiscall*)(MMDAppState*, const wchar_t*);
    const auto address = x64 ? (save ? 0x6C450 : 0x6D170) : (save ? 0x19370 : 0x34B60);
    mmd.Function<Motion>(address)(&app.state, file.c_str());
}

std::string BytesOf(const Path& file) {
    std::ifstream input(file, std::ios::binary);
    Check(input.good(), "read exported file");
    return {std::istreambuf_iterator<char>(input), {}};
}

void CompareMotion(const Path& port, const Path& native) {
    auto actual = BytesOf(port);
    auto expected = BytesOf(native);
    Check(actual.size() == expected.size() && actual.size() > 74, "VMD size");
    // The native writer leaves the last four bytes of the version field unspecified.
    expected.replace(26, 4, 4, '\0');
    if (actual != expected) {
        for (std::size_t i = 0; i < expected.size(); ++i)
            if (actual[i] != expected[i])
                std::fprintf(stderr, "VMD byte %zu: %02x vs %02x\n", i, (unsigned char)actual[i],
                             (unsigned char)expected[i]);
        Check(false, "VMD payload");
    }
}

void SeedModel(mdl::ModelRecord& model) {
    Check(model.boneCount >= 6 && model.morphCount >= 2 && model.ikChainCount == 1, "PMX tracks");
    for (std::size_t i = 0; i < mdl::kBoneKeyCapacity; ++i)
        model.boneKeys[i].allocated = 0;
    for (std::size_t i = 0; i < mdl::kMorphKeyCapacity; ++i)
        model.morphKeys[i].allocated = 0;
    for (std::size_t i = 0; i < mdl::kDisplayKeyCapacity; ++i)
        model.displayKeys[i].allocated = 0;
    strcpy_s(model.boneTable[0].name, "\x83\x5a\x83\x93\x83\x5e\x81\x5b");
    auto& bone = model.boneKeys[0];
    bone.allocated = 1;
    bone.frame = 10;
    bone.physicsDisabled = 1;
    bone.position[0] = 1.234567f;
    bone.rotation[3] = 1;
    for (int i = 0; i < 16; ++i)
        bone.interpolation[i] = static_cast<unsigned char>(10 + 6 * i);
    auto& morph = model.morphKeys[1];
    morph.allocated = 1;
    morph.frame = 13;
    morph.value = .625f;
    auto& display = model.displayKeys[0];
    display.allocated = 1;
    display.visible = 1;
    display.frame = 16;
    mdl::IkStates(display)[0] = 0;
}

void TestModel(OriginalPhysicsModule& mmd, Fixture& fixture, MMDApp& native) {
    auto& app = *fixture.app;
    auto& model = *app.SelectedModel();
    auto& ref = *native.SelectedModel();
    const auto portFile = fixture.directory / L"model.vmd";
    const auto nativeFile = fixture.directory / L"native.vmd";
    SeedModel(model);
    SeedModel(ref);
    SaveVmdFile(app, portFile.c_str());
    OriginalMotion(mmd, native, nativeFile, true);
    CompareMotion(portFile, nativeFile);
    for (auto* m : {&model, &ref}) {
        m->boneKeys[0] = {};
        m->boneKeys[0].rotation[3] = 1;
        m->morphKeys[1] = {};
        m->displayKeys[0].frame = 0;
        mdl::IkStates(m->displayKeys[0])[0] = 1;
        m->bonePhysicsState[0] = 3;
        m->boneTable[0].trans[0] = 7;
    }
    app.CurrentFrame() = native.CurrentFrame() = 20;
    LoadVmdMotion(app, InputFile(nativeFile).c_str());
    OriginalMotion(mmd, native, InputFile(portFile), false);
    auto& bone = model.boneKeys[model.boneKeys[0].next];
    auto& origBone = ref.boneKeys[ref.boneKeys[0].next];
    Check(bone.frame == 20 && origBone.frame == 20 && bone.physicsDisabled == 1 &&
              origBone.physicsDisabled == 1 && bone.position[0] == 1.234567f &&
              bone.position[0] == origBone.position[0] &&
              !std::memcmp(bone.interpolation, origBone.interpolation, 16),
          "VMD bone controls");
    auto& morph = model.morphKeys[model.morphKeys[1].next];
    auto& origMorph = ref.morphKeys[ref.morphKeys[1].next];
    Check(morph.frame == 23 && origMorph.frame == 23 && morph.value == .625f &&
              origMorph.value == .625f,
          "VMD morph");
    auto& display = model.displayKeys[model.displayKeys[0].next];
    auto& origDisplay = ref.displayKeys[ref.displayKeys[0].next];
    Check(display.frame == 26 && origDisplay.frame == 26 &&
              display.visible == origDisplay.visible && !mdl::IkStates(display)[0] &&
              !mdl::IkStates(origDisplay)[0],
          "VMD display and IK");
    auto& undo = model.undoRings[0].slots[model.UndoCursor()];
    auto& expected = ref.undoRings[0].slots[ref.UndoCursor()];
    Check(undo.operation == expected.operation && undo.recordCount == expected.recordCount &&
              undo.frame == expected.frame && undo.bonePose[0].position[0] == 7 &&
              expected.bonePose[0].position[0] == 7 &&
              undo.bonePose[0].poseEdited == expected.bonePose[0].poseEdited,
          "VMD undo");
    // Reimport at the same offset. Each track must overwrite the existing slot.
    const auto boneSlot = model.boneKeys[0].next;
    const auto morphSlot = model.morphKeys[1].next;
    const auto displaySlot = model.displayKeys[0].next;
    for (auto* side : {&model, &ref}) {
        side->boneKeys[side->boneKeys[0].next].position[0] = 3;
        side->morphKeys[side->morphKeys[1].next].value = .125f;
        side->displayKeys[side->displayKeys[0].next].visible = 0;
    }
    LoadVmdMotion(app, InputFile(nativeFile).c_str());
    OriginalMotion(mmd, native, InputFile(portFile), false);
    Check(model.boneKeys[0].next == boneSlot && model.morphKeys[1].next == morphSlot &&
              model.displayKeys[0].next == displaySlot && !bone.next && !morph.next &&
              !display.next && bone.position[0] == origBone.position[0] &&
              bone.position[0] == 1.234567f && morph.value == origMorph.value &&
              morph.value == .625f && display.visible == origDisplay.visible &&
              display.visible == 1,
          "VMD reimport overwrites all three tracks at the active frame offset");
    const auto& merged = model.undoRings[0].slots[model.UndoCursor()];
    const auto& refMerged = ref.undoRings[0].slots[ref.UndoCursor()];
    Check(merged.recordCount == 1 && merged.recordCount == refMerged.recordCount &&
              merged.keySnapshots[0].index == refMerged.keySnapshots[0].index &&
              merged.keySnapshots[0].index == boneSlot && model.maxFrame == ref.maxFrame,
          "VMD overwrite snapshot and timeline length");
    using Seek = void(__thiscall*)(mdl::ModelRecord*, int, int);
    auto seek = mmd.Function<Seek>(x64 ? 0xCBD90 : 0xB4260);
    for (int frame : {0, 9, 20, 23, 26}) {
        SeekModelFrame(model, frame, 0);
        seek(&ref, frame, 0);
        Near(model.boneTable[0].trans[0], ref.boneTable[0].trans[0], "imported VMD evaluation");
    }
}

void WriteVsq(const Path& file, bool single, int tick) {
    Bytes track;
    track.data = {0, 0xff, 0x51, 3, 7, 0xa1, 0x20};
    if (tick >= 1024)
        track.data.insert(track.data.end(), {0x83, 0x60, 0xff, 0x51, 3, 6, 0x1a, 0x80});
    if (tick >= 1536)
        track.data.insert(track.data.end(), {0x83, 0x60, 0xff, 0x51, 3, 9, 0x27, 0xc0});
    std::string text = "[EventList]\n0=ID#0000\n";
    if (!single)
        text += "96=ID#0001\n";
    text += std::to_string(tick) + (single ? "=ID#0001\n" : "=ID#0002\n");
    if (!single)
        text += "[ID#0001]\nLength=192\nLyricHandle=h#0000\n[ID#0002]\n";
    else
        text += "[ID#0001]\n";
    text += "Length=" + std::to_string(tick) + "\nLyricHandle=h#0001\n";
    if (!single)
        text += "[h#0000]\nL0=\"i\",\"k' i\"\n";
    text += "[h#0001]\nL0=\"a\",\"a\"\n";
    for (size_t i = 0; i < text.size(); i += 80) {
        const auto chunk = text.substr(i, 80);
        track.data.insert(track.data.end(), {0, 0xff, 1});
        track.U(static_cast<unsigned>(chunk.size() + 8), 1);
        track.Text("DM:0000:", 8);
        track.Text(chunk.c_str(), chunk.size());
    }
    track.data.insert(track.data.end(), {0, 0xff, 0x2f, 0});
    Bytes midi;
    midi.Text("MThd", 4);
    midi.data.insert(midi.data.end(), {0, 0, 0, 6, 0, 0, 0, 1, 1, 0xe0});
    midi.Text("MTrk", 4);
    for (int shift : {24, 16, 8, 0})
        midi.U(static_cast<unsigned>(track.data.size()) >> shift, 1);
    midi.data.insert(midi.data.end(), track.data.begin(), track.data.end());
    midi.Save(file);
}

void TestLipSync(OriginalPhysicsModule& binary, Fixture& fixture, MMDApp& native) {
    using Load = void(__thiscall*)(MMDAppState*, wchar_t*);
    const auto load = binary.Function<Load>(x64 ? 0x6E880 : 0x35FE0);
    auto& app = *fixture.app;
    for (auto* side : {&app, &native}) {
        auto& model = *side->SelectedModel();
        Check(model.morphCount >= 4, "four mouth morphs");
        const char* names[] = {"\x82\xa0", "\x82\xa2", "\x82\xa4", "\x82\xa8"};
        for (int i = 0; i < 4; ++i)
            strcpy_s(model.morphs[i].name, names[i]);
    }
    const auto portFile = fixture.directory / L"port.vsq";
    const auto nativeFile = fixture.directory / L"native.vsq";
    for (int tick : {480, 544, 672, 960, 1024, 1536}) {
        WriteVsq(portFile, false, tick);
        std::filesystem::copy_file(portFile, nativeFile,
                                   std::filesystem::copy_options::overwrite_existing);
        std::wstring originalPath = nativeFile.wstring();
        LoadVsqFile(app, portFile.c_str());
        load(&native.state, originalPath.data());
        const auto actual = BytesOf(fixture.directory / L"port.txt");
        const auto expectedText = BytesOf(fixture.directory / L"native.txt");
        if (actual != expectedText)
            std::fprintf(stderr, "tick %d, port [%s] vs MMD [%s]\n", tick, actual.c_str(),
                         expectedText.c_str());
        Check(actual == expectedText, "VSQ timing report and consonant conversion");
        if (!referenceDirectory.empty())
            std::filesystem::copy_file(fixture.directory / L"port.txt",
                                       fixture.directory / (std::to_wstring(tick) + L".txt"));
        Check(app.CurrentFrame() == native.CurrentFrame() &&
                  app.state.timelineStartFrame == native.state.timelineStartFrame &&
                  app.LastRegisteredFrame() == native.LastRegisteredFrame(),
              "VSQ frame and timeline");
        const auto& model = *app.SelectedModel();
        const auto& expected = *native.SelectedModel();
        for (int i : {0, 1}) {
            unsigned index = i;
            do {
                const auto& key = model.morphKeys[index];
                const auto& ref = expected.morphKeys[index];
                Check(key.frame == ref.frame && key.value == ref.value &&
                          key.allocated == ref.allocated && key.previous == ref.previous &&
                          key.next == ref.next,
                      "VSQ key and links");
                index = key.next;
            } while (index);
        }
    }
    const auto single = fixture.directory / L"single.VSQ";
    WriteVsq(single, true, 544);
    LoadVsqFile(app, single.c_str());
    Check(app.CurrentFrame() == 34 && app.state.timelineStartFrame == 28 &&
              std::filesystem::exists(fixture.directory / L"single.txt"),
          "single VSQ lyric and uppercase extension");

    const auto report = BytesOf(fixture.directory / L"single.txt");
    std::filesystem::resize_file(single, 22);
    expectVsqError = true;
    LoadVsqFile(app, single.c_str());
    Check(!expectVsqError && app.CurrentFrame() == 34 &&
              BytesOf(fixture.directory / L"single.txt") == report,
          "truncated VSQ reports failure before changing the timeline or timing file");
}

void TestPose(OriginalPhysicsModule& mmd, Fixture& fixture, MMDApp& native) {
    using Pose = int(__thiscall*)(MMDAppState*, const wchar_t*);
    auto& app = *fixture.app;
    auto& model = *app.SelectedModel();
    auto& ref = *native.SelectedModel();
    const auto portFile = fixture.directory / L"port.vpd";
    const auto nativeFile = fixture.directory / L"native.vpd";
    for (auto* m : {&model, &ref}) {
        std::memset(m->boneSelection, 0, m->boneCount);
        m->boneSelection[0] = m->boneSelection[5] = 1;
        auto& root = m->boneTable[0];
        root.hasRigidBody = 1;
        root.physicsDisabled = 0;
        std::memset(root.ikBackup, 0, 7 * sizeof(float));
        root.ikBackup[0] = 1.5f;
        root.ikBackup[6] = 1;
        auto& axis = m->boneTable[5];
        axis.trans[0] = .125f;
        axis.trans[1] = .0078125f;
        axis.trans[2] = -.0078125f;
        axis.rotQuat[0] = .36f;
        axis.rotQuat[1] = -.48f;
        axis.rotQuat[2] = 0;
        axis.rotQuat[3] = .8f;
    }
    const auto save = mmd.Function<Pose>(x64 ? 0x6B720 : 0x18750);
    const auto load = mmd.Function<Pose>(x64 ? 0x6BA00 : 0x18A10);
    for (int mode : {1, 3, 2}) {
        app.PlaybackPhysicsMode() = native.PlaybackPhysicsMode() = mode;
        for (int flags : {2, 3, 1}) {
            for (auto* m : {&model, &ref}) {
                m->boneTable[0].hasRigidBody = static_cast<unsigned char>(flags);
                m->boneTable[0].physicsDisabled = mode == 3;
            }
            Check(SaveVpdFile(app, portFile.c_str()), "save pose");
            save(&native.state, nativeFile.c_str());
            Check(BytesOf(portFile) == BytesOf(nativeFile),
                  "VPD physics source and six-decimal rounding");
        }
    }

    for (auto* m : {&model, &ref}) {
        for (int i : {0, 5}) {
            m->boneSelection[i] = 0;
            m->bonePhysicsState[i] = 3;
            m->boneTable[i].trans[0] = 9;
            m->boneTable[i].rotQuat[1] = 0;
        }
    }
    Check(LoadVpdFile(app, InputFile(nativeFile).c_str()), "load original pose");
    load(&native.state, InputFile(portFile).c_str());
    for (int i : {0, 5}) {
        Check(model.boneSelection[i] == 1 && ref.boneSelection[i] == 1 &&
                  model.bonePhysicsState[i] == 1 && ref.bonePhysicsState[i] == 1,
              "VPD flags");
        Near(model.boneTable[i].trans[0], ref.boneTable[i].trans[0], "VPD translation");
        for (int j = 0; j < 4; ++j)
            Near(model.boneTable[i].rotQuat[j], ref.boneTable[i].rotQuat[j], "VPD fixed axis");
    }
    Check(model.boneTable[0].trans[0] == 1.5f, "VPD physics pose");
    auto& undo = model.undoRings[0].slots[model.UndoCursor()];
    auto& expected = ref.undoRings[0].slots[ref.UndoCursor()];
    Check(undo.operation == expected.operation && undo.recordCount == 2 &&
              expected.recordCount == 2 && undo.bonePose[1].position[0] == 9 &&
              expected.bonePose[1].position[0] == 9 &&
              undo.bonePose[1].poseEdited == expected.bonePose[1].poseEdited,
          "VPD undo");

    // Replace the root with a second axis match, leaving the first file record unmatched.
    for (auto* m : {&model, &ref}) {
        auto& first = m->boneTable[0];
        strcpy_s(first.name, m->boneTable[5].name);
        first.type = mdl::BoneType::FixedAxis;
        first.flags |= mdl::kBoneFlagFixedAxis;
        first.axis[0] = 1;
        first.axis[1] = first.axis[2] = 0;
        first.trans[0] = 12;
        m->boneTable[5].trans[0] = 15;
        m->boneSelection[0] = m->boneSelection[5] = 0;
    }
    Check(LoadVpdFile(app, InputFile(nativeFile).c_str()), "load duplicate bone pose");
    load(&native.state, InputFile(portFile).c_str());
    for (int i : {0, 5}) {
        Check(model.boneSelection[i] && ref.boneSelection[i] &&
                  model.boneTable[i].trans[0] == .125f && ref.boneTable[i].trans[0] == .125f,
              "VPD duplicate name matches");
        for (int j = 0; j < 4; ++j)
            Near(model.boneTable[i].rotQuat[j], ref.boneTable[i].rotQuat[j], "VPD axis order");
    }
    for (auto* m : {&model, &ref}) {
        const auto& record = m->undoRings[0].slots[m->UndoCursor()];
        Check(record.recordCount == 2 && record.bonePose[1].boneIndex == 5 &&
                  record.bonePose[1].position[0] == 15,
              "VPD last match owns the undo slot");
    }
}

void TestLegacyModel(OriginalPhysicsModule& mmd, Fixture& fixture) {
    auto& app = *fixture.app;
    const auto file = fixture.directory / L"legacy-model.vmd";
    const auto path = fixture.directory / L"legacy-model.pmd";
    const char fullName[] = "123456789abcdeF";
    const char name[] = "123456789abcde";
    if (peerDirectory.empty())
        WriteModel(path, fullName);
    else
        std::filesystem::copy_file(peerDirectory / L"enhanced.pmd", path);
    auto& port = fixture.LoadModelFile(path, 1, 1);
    OriginalModelScene original(mmd, fixture, path, 1, true);
    const auto enhanced = fixture.directory / L"enhanced.pmd";
    Check(!SavePmdFile(port, enhanced.c_str(), app.Renderer()), "save enhanced motion model");
    app.SetSelectedModelSlot(1);
    app.CurrentFrame() = 4;
    app.PlaybackPhysicsMode() = 0;
    auto native = std::make_unique<MMDApp>();
    native->state = app.state;
    native->ModelSlot(0) = nullptr;
    native->ModelSlot(1) = original.model.get();
    native->Renderer() = original.renderer.get();
    native->Physics() = &original.scene;
    RebuildTimelineTrackPanel(&app);
    RebuildTimelineTrackPanel(native.get());
    for (auto* model : {&port, original.model.get()}) {
        model->boneTable[0].type = mdl::BoneType::FixedAxis;
        model->boneTable[0].tailBone = 1;
    }
    Bytes motion;
    motion.Text("Vocaloid Motion Data file", 30);
    motion.Text("loop", 10);
    motion.U(1);
    auto writeBone = [&](const char* bone, int frame, float x) {
        motion.Text(bone, 15);
        motion.U(frame);
        for (float value : {x, 0.f, 0.f, .36f, -.48f, 0.f, .8f})
            motion.F(value);
        for (int i = 0; i < 64; ++i)
            motion.U(20 + i, 1);
    };
    writeBone(fullName, 9, 1);
    motion.U(0);
    motion.Save(file);
    LoadVmdMotion(app, file.c_str());
    OriginalMotion(mmd, *native, file, false);
    Check(!port.boneKeys[1].next && !original.model->boneKeys[1].next,
          "full-width V1 bone names retain the header suffix");

    strcpy_s(port.boneTable[1].name, name);
    strcpy_s(original.model->boneTable[1].name, name);
    motion.data.resize(40);
    motion.U(5);
    writeBone(name, 9, 1);
    writeBone(name, 2, 2);
    writeBone(name, 2, 3);
    writeBone("root", 1, 4);
    writeBone("missing", 50, 5);
    motion.U(0);
    motion.Save(file);
    LoadVmdMotion(app, file.c_str());
    OriginalMotion(mmd, *native, file, false);
    auto& ref = *original.model;
    for (auto* model : {&port, &ref}) {
        const auto* keys = model->boneKeys;
        const auto first = keys[1].next;
        const auto last = keys[first].next;
        Check(first && last && keys[first].frame == 6 && keys[first].position[0] == 3 &&
                  keys[last].frame == 13 && keys[last].previous == first && !keys[last].next,
              "V1 model insert and overwrite");
        Check(model->maxFrame == 13, "unmatched V1 name");
        const auto& twist = keys[keys[0].next];
        Check(twist.frame == 5 && twist.position[0] == 0, "PMD rotation-only key");
        Near(twist.rotation[1], -.6f, "PMD axis from tail bone");
    }
    auto& undo = port.undoRings[0].slots[port.UndoCursor()];
    auto& expected = ref.undoRings[0].slots[ref.UndoCursor()];
    Check(undo.recordCount == expected.recordCount && undo.recordCount > 0, "V1 undo count");
    for (int i = 0; i < undo.recordCount; ++i)
        Check(undo.keySnapshots[i].index == expected.keySnapshots[i].index, "V1 undo order");
    app.SetSelectedModelSlot(0);
}

void ResetSceneTracks(MMDApp& app) {
    std::fill_n(app.CameraKeys(), mdl::kTimelineKeyCapacity, mdl::CameraKey{});
    std::fill_n(app.LightKeys(), mdl::kTimelineKeyCapacity, mdl::LightKey{});
    std::fill_n(app.ShadowKeys(), mdl::kTimelineKeyCapacity, mdl::SelfShadowKey{});
    std::fill_n(app.GravityKeys(), mdl::kTimelineKeyCapacity, mdl::GravityKey{});
    app.CameraKeys()[0].parentModel = -1;
    app.CameraKeys()[0].fov = 45;
    app.CameraKeys()[0].distance = -30;
    app.GravityKeys()[0].selected = 1;
    app.GravityKeys()[0].acceleration = 8.75f;
    app.GravityKeys()[0].direction[1] = -1;
    app.GravityKeys()[0].noise = 4;
    app.GravityMagnitude() = 3;
    app.CurrentFrame() = 0;
    app.LastRegisteredFrame() = 0;
    app.CameraParentModel() = 0;
    app.CameraParentBone() = 1;
}

void SeedSceneSelection(MMDApp& app) {
    ResetSceneTracks(app);
    // Slot order differs from time order. Only the self-shadow starts at 6.
    auto& first = app.CameraKeys()[2];
    first.frame = 30;
    first.selected = 1;
    first.parentModel = 0;
    first.parentBone = 1;
    first.fov = 57;
    first.distance = -36;
    first.eye[1] = 5;
    first.target[2] = .25f;
    first.perspective = 2;
    for (int row = 0; row < 4; ++row)
        for (int col = 0; col < 6; ++col)
            first.interpolation[row][col] = static_cast<unsigned char>(10 + 30 * row + col);
    auto& earlier = app.CameraKeys()[7];
    earlier = first;
    earlier.frame = 12;
    auto& duplicate = app.CameraKeys()[mdl::kTimelineKeyCapacity - 1];
    duplicate = earlier;
    duplicate.fov = 63;
    duplicate.interpolation[2][3] = 94;
    auto& light = app.LightKeys()[9];
    light.selected = 1;
    light.frame = 9;
    light.color[0] = .875f;
    light.direction[2] = -.75f;
    app.LightKeys()[11] = light;
    app.LightKeys()[11].frame = 21;
    app.ShadowKeys()[4].selected = 1;
    app.ShadowKeys()[4].frame = 6;
    app.ShadowKeys()[4].mode = 2;
    app.ShadowKeys()[4].distance = .014f;
    app.ShadowKeys()[5] = app.ShadowKeys()[4];
    app.ShadowKeys()[5].frame = 22;
}

template <class Key> void FillTrack(Key* keys) {
    for (unsigned i = 1; i < mdl::kTimelineKeyCapacity; ++i) {
        keys[i - 1].next = i;
        keys[i].previous = i - 1;
        keys[i].frame = i == 1 ? 6 : i * 10;
    }
}

void TestSceneMerge(OriginalPhysicsModule& mmd, Fixture& fixture, MMDApp& native) {
    auto& app = *fixture.app;
    const auto portFile = fixture.directory / L"tracks.vmd";
    const auto nativeFile = fixture.directory / L"native-tracks.vmd";
    SeedSceneSelection(app);
    SeedSceneSelection(native);
    SaveVmdFile(app, portFile.c_str());
    OriginalMotion(mmd, native, nativeFile, true);
    CompareMotion(portFile, nativeFile);

    // Both readers share a window and a device. Reset their outputs between
    // calls so a missed refresh cannot inherit the previous reader's result.
    native.Renderer()->aspectRatio = app.Renderer()->aspectRatio;
    const auto read = [&](bool original, int limits, D3DMATRIX& projection) {
        const int edits[] = {panel::kFovEdit, panel::kLightColorEditR, panel::kLightDirEditX,
                             panel::kSelfShadowRangeEdit};
        for (int id : edits)
            SetDlgItemTextA(fixture.window, id, "");
        fixture.Pick(panel::kMainComboNormal, -1);
        D3DXMATRIX identity;
        D3DXMatrixIdentity(&identity);
        Check(SUCCEEDED(fixture.device->SetTransform(D3DTS_PROJECTION, &identity)), "reset projection");
        expectedLimits = limits;
        if (original)
            OriginalMotion(mmd, native, InputFile(portFile), false);
        else
            LoadVmdMotion(app, InputFile(nativeFile).c_str());
        Check(expectedLimits == 0, "track limit dialogs");
        Check(SUCCEEDED(fixture.device->GetTransform(D3DTS_PROJECTION, &projection)) &&
                  projection._44 == 0, "refreshed camera projection");
        Check(SendDlgItemMessageA(fixture.window, panel::kMainComboNormal, CB_GETCURSEL, 0, 0) == 0,
              "detached camera selected on the panel");
        std::vector<std::string> controls;
        for (int id : edits) {
            char text[32]{};
            Check(GetDlgItemTextA(fixture.window, id, text, sizeof text) > 0, "motion panel text");
            controls.emplace_back(text);
        }
        return controls;
    };
    const auto load = [&](int limits) {
        const int undo = app.SelectedModel()->UndoCursor();
        D3DMATRIX portProjection{}, nativeProjection{};
        const auto controls = read(false, limits, portProjection);
        Check(read(true, limits, nativeProjection) == controls, "motion panel differs from MMD");
        Check(!std::memcmp(&portProjection, &nativeProjection, sizeof portProjection),
              "motion projection differs from MMD");
        const auto compare = [](const auto* left, const auto* right, const char* name) {
            Check(!std::memcmp(left, right, mdl::kTimelineKeyCapacity * sizeof(*left)), name);
        };
        compare(app.CameraKeys(), native.CameraKeys(), "merged cameras, links and selection");
        compare(app.LightKeys(), native.LightKeys(), "merged lights, links and selection");
        compare(app.ShadowKeys(), native.ShadowKeys(), "merged shadows, links and selection");
        compare(app.GravityKeys(), native.GravityKeys(), "existing gravity track");
        Check(app.GravityMagnitude() == 8.75f && app.GravityMagnitude() == native.GravityMagnitude() &&
                  app.GravityNoise() == native.GravityNoise() &&
                  app.LastRegisteredFrame() == native.LastRegisteredFrame() &&
                  app.CurrentFrame() == native.CurrentFrame() && app.SelectedModel()->UndoCursor() == undo,
              "scene import resamples gravity and preserves model undo");
        Check(app.CameraFov() == native.CameraFov() &&
                  app.CameraPerspective() == native.CameraPerspective() &&
                  app.CameraParentModel() == native.CameraParentModel() &&
                  app.CameraParentBone() == native.CameraParentBone() &&
                  app.SelfShadowMode() == native.SelfShadowMode() &&
                  app.ShadowDistance() == native.ShadowDistance() &&
                  !std::memcmp(app.LightColor(), native.state.reservedLightColor, 3 * sizeof(float)) &&
                  !std::memcmp(app.LightDirection(), native.state.reservedLightDirection, 3 * sizeof(float)),
              "active camera, light and shadow after import");
    };

    for (auto* side : {&app, &native}) {
        ResetSceneTracks(*side);
        side->CurrentFrame() = 40;
        auto* keys = side->CameraKeys();
        keys[0].next = 4;
        keys[0].selected = 1;
        keys[4].frame = 46;
        keys[4].parentModel = 0;
        keys[4].parentBone = 1;
        keys[4].next = 8;
        keys[8] = keys[4];
        keys[8].previous = 4;
        keys[8].frame = 80;
        keys[8].next = 0;
        side->LastRegisteredFrame() = 80;
    }
    load(0);
    const auto* keys = app.CameraKeys();
    Check(keys[0].selected && keys[4].parentModel == -1 && !keys[4].parentBone &&
              keys[4].fov == 63 && keys[4].interpolation[2][3] == 94 && keys[4].next == 1 &&
              keys[1].frame == 64 && keys[1].next == 8 && keys[8].parentModel == 0 &&
              keys[8].parentBone == 1 && app.LightKeys()[1].frame == 43 &&
              app.ShadowKeys()[1].frame == 40,
          "shared frame origin, ordered overwrite and preservation of adjacent bindings");

    for (auto full : {GlobalTimelineTrack::Camera, GlobalTimelineTrack::Light,
                      GlobalTimelineTrack::SelfShadow}) {
        for (auto* side : {&app, &native}) {
            ResetSceneTracks(*side);
            side->LastRegisteredFrame() = (mdl::kTimelineKeyCapacity - 1) * 10;
            if (full == GlobalTimelineTrack::Camera)
                FillTrack(side->CameraKeys());
            else if (full == GlobalTimelineTrack::Light)
                FillTrack(side->LightKeys());
            else
                FillTrack(side->ShadowKeys());
        }
        load(1);
        Check(app.ShadowKeys()[0].mode == 2 && app.ShadowKeys()[0].selected,
              "even a full shadow track accepts its frame-zero overwrite");
        if (full == GlobalTimelineTrack::Camera)
            Check(!app.CameraKeys()[1].selected && app.LightKeys()[1].frame == 3,
                  "first rejected camera stops later overwrites but allows lights");
    }
}

void TestCamera(OriginalPhysicsModule& mmd, Fixture& fixture, MMDApp& native) {
    auto& app = *fixture.app;
    std::vector<mdl::CameraKey> cameras(mdl::kTimelineKeyCapacity);
    std::vector<mdl::LightKey> lights(mdl::kTimelineKeyCapacity);
    std::vector<mdl::SelfShadowKey> shadows(mdl::kTimelineKeyCapacity);
    std::vector<mdl::GravityKey> gravity(mdl::kTimelineKeyCapacity);
    native.CameraKeys() = cameras.data();
    native.LightKeys() = lights.data();
    native.ShadowKeys() = shadows.data();
    native.GravityKeys() = gravity.data();
    gravity[0] = app.GravityKeys()[0];
    const auto portFile = fixture.directory / L"camera.vmd";
    const auto nativeFile = fixture.directory / L"scene.vmd";
    for (auto* target : {&app, &native}) {
        target->CameraMode() = 1;
        target->CurrentFrame() = 40;
        auto& camera = target->CameraKeys()[1];
        camera.frame = 15;
        camera.selected = 1;
        camera.fov = 39;
        camera.perspective = 1;
        camera.distance = -47.5f;
        camera.eye[1] = .5f;
        camera.target[2] = .25f;
        for (int row = 0; row < 4; ++row)
            for (int col = 0; col < 6; ++col)
                camera.interpolation[row][col] = static_cast<unsigned char>(12 + row * 30 + col);
        auto& light = target->LightKeys()[1];
        light.frame = 18;
        light.selected = 1;
        light.color[2] = .75f;
        light.direction[1] = -.25f;
        auto& shadow = target->ShadowKeys()[1];
        shadow.frame = 21;
        shadow.selected = 1;
        shadow.mode = 2;
        shadow.distance = .0125f;
        RebuildTimelineTrackPanel(target);
    }
    SaveVmdFile(app, portFile.c_str());
    OriginalMotion(mmd, native, nativeFile, true);
    CompareMotion(portFile, nativeFile);
    const auto legacyFile = fixture.directory / L"legacy.vmd";
    // V1 keeps the pose and first curve, followed immediately by the light track.
    const auto v2 = BytesOf(nativeFile);
    Check(v2.size() == 62 + 61 + 4 + 28 + 4 + 9 + 4, "V2 scene layout");
    std::string legacy = "Vocaloid Motion Data file";
    legacy.resize(30);
    legacy.append(v2, 30, 10);
    legacy.append(v2, 50, 12 + 36);
    legacy.append(v2, 62 + 61, 4 + 28);
    std::ofstream(legacyFile, std::ios::binary) << legacy;
    for (bool v1 : {false, true}) {
        for (auto* target : {&app, &native}) {
            target->CameraKeys()[0] = {};
            target->CameraKeys()[0].parentModel = -1;
            target->CameraKeys()[1] = {};
            target->LightKeys()[0] = {};
            target->LightKeys()[1] = {};
            target->ShadowKeys()[0] = {};
            target->ShadowKeys()[1] = {};
        }
        LoadVmdMotion(app, InputFile(v1 ? legacyFile : nativeFile).c_str());
        OriginalMotion(mmd, native, InputFile(v1 ? legacyFile : portFile), false);
        for (auto* target : {&app, &native}) {
            const auto& camera = target->CameraKeys()[target->CameraKeys()[0].next];
            Check(camera.frame == 40 && camera.distance == -47.5f && camera.fov == (v1 ? 45 : 39) &&
                      camera.perspective == !v1 && camera.eye[1] == .5f &&
                      camera.target[2] == .25f && camera.parentModel == -1,
                  "camera data and V1 defaults");
            for (int row = 0; row < 4; ++row)
                for (int col = 0; col < 6; ++col)
                    Check(camera.interpolation[row][col] == 12 + row * 30 + (v1 ? 0 : col),
                          "camera curves");
            const auto& light = target->LightKeys()[target->LightKeys()[0].next];
            Check(light.frame == 43 && light.color[2] == .75f && light.direction[1] == -.25f,
                  "light data");
            const auto& shadow = target->ShadowKeys()[target->ShadowKeys()[0].next];
            Check(v1 ? shadow.frame == 0
                     : shadow.frame == 46 && shadow.mode == 2 && shadow.distance == .0125f,
                  "shadow data");
        }
    }
    TestSceneMerge(mmd, fixture, native);
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    try {
        Check(SetWindowsHookExA(WH_CBT, MotionDialog, nullptr, GetCurrentThreadId()) != nullptr,
              "install motion dialog observer");
        Check((argc == 3 || argc == 5) && std::wstring(argv[1]) == L"--original",
              "expected original MMD path and optional --export or --peer directory");
        if (argc == 5) {
            const auto directory = std::filesystem::absolute(argv[4]);
            if (std::wstring(argv[3]) == L"--export") {
                Check(std::filesystem::create_directory(directory),
                      "expected new output directory");
                referenceDirectory = directory;
            } else {
                Check(std::wstring(argv[3]) == L"--peer" &&
                          std::filesystem::is_directory(directory),
                      "expected existing peer directory");
                peerDirectory = directory;
            }
        }
        OriginalPhysicsModule binary(std::filesystem::absolute(argv[2]));
        Fixture fixture(true);
        Check(fixture.ready, "scene fixture");
        auto path = fixture.directory / L"motion.pmx";
        WriteComplexModel(path, false, true);
        fixture.LoadModelFile(path, 0, 0);
        OriginalModelScene original(binary, fixture, path, 1, true);
        auto& app = *fixture.app;
        app.SetSelectedModelSlot(0);
        app.CameraMode() = 0;
        app.PlaybackPhysicsMode() = 0;
        auto native = std::make_unique<MMDApp>();
        native->state = app.state;
        native->ModelSlot(0) = original.model.get();
        native->Renderer() = original.renderer.get();
        native->Physics() = &original.scene;
        RebuildTimelineTrackPanel(&app);
        RebuildTimelineTrackPanel(native.get());
        TestModel(binary, fixture, *native);
        TestPose(binary, fixture, *native);
        TestLipSync(binary, fixture, *native);
        TestLegacyModel(binary, fixture);
        TestCamera(binary, fixture, *native);
        Check(dialogs == 0, "unexpected dialogs");
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
}
