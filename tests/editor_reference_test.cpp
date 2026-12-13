#include "original_model.hpp"
#include "mikudancestudio/menu_commands.h"

namespace mikudancestudio {
void ApplyFrameRangeScale(HWND dialog);
void ApplyPhysicsOnOff(int disabled);
}

namespace {
int confirmations = 0;
LRESULT CALLBACK ConfirmPaste(int code, WPARAM window, LPARAM data) {
    if (confirmations && code == HCBT_ACTIVATE) {
        const HWND hwnd = reinterpret_cast<HWND>(window);
        if (GetDlgItem(hwnd, IDOK) && GetDlgItem(hwnd, IDCANCEL)) {
            --confirmations;
            SendMessageA(hwnd, WM_COMMAND, IDOK, 0);
            return CallNextHookEx(nullptr, code, window, data);
        }
    }
    return CloseUnexpectedDialog(code, window, data);
}

// The original dispatcher reads its own clipboard from the app image. The port
// stores these buffers outside the image, so the two sides never share storage.
struct NativeEditor {
    OriginalPhysicsModule& binary;
    std::unique_ptr<MMDApp> app = std::make_unique<MMDApp>();
    NativeEditor(OriginalModelScene& original, MMDApp& port) : binary(original.module) {
        app->state = port.state;
        app->ModelSlot(0) = original.model.get();
        app->Renderer() = original.renderer.get();
        app->Physics() = &original.scene;
        app->CameraKeys() = Track<mdl::CameraKey>();
        app->LightKeys() = Track<mdl::LightKey>();
        app->ShadowKeys() = Track<mdl::SelfShadowKey>();
        app->GravityKeys() = Track<mdl::GravityKey>();
        for (int slot = 0; slot < mdl::kAccessorySlotCount; ++slot)
            app->AccessoryKeys(slot) = Track<mdl::AccessoryKey>();
        app->CameraKeys()[0] = port.CameraKeys()[0];
        app->LightKeys()[0] = port.LightKeys()[0];
        app->ShadowKeys()[0] = port.ShadowKeys()[0];
        app->GravityKeys()[0] = port.GravityKeys()[0];
#if defined(_M_X64)
        *binary.Function<MMDAppState**>(0x1445F8) = &app->state;
#endif
        RebuildTimelineTrackPanel(app.get());
    }
    void Dispatch(int id) {
#if defined(_M_X64)
        binary.Function<void (*)(HWND, WPARAM)>(0x3F550)(nullptr, id);
#else
        using Command = void(__thiscall*)(MMDAppState*, HWND, WPARAM);
        binary.Function<Command>(0x7E8A0)(&app->state, nullptr, id);
#endif
    }
    void SetPhysicsDisabled(bool disabled) {
#if defined(_M_X64)
        binary.Function<void (*)(char)>(0x9ED40)(disabled);
#else
        binary.Function<void(__thiscall*)(MMDAppState*, char)>(0x403C0)(&app->state, disabled);
#endif
    }
    void Scale(HWND dialog) {
#if defined(_M_X64)
        binary.Function<void (*)(HWND)>(0x9D470)(dialog);
#else
        binary.Function<void(__thiscall*)(MMDAppState*, HWND)>(0x3E970)(&app->state, dialog);
#endif
    }
    ~NativeEditor() {
        ReleaseGlobalTimelineTracks(*app);
        for (int slot = 0; slot < mdl::kAccessorySlotCount; ++slot)
            ::operator delete(app->AccessoryKeys(slot));
        using Release = void (*)(void*);
#if defined(_M_X64)
        *binary.Function<MMDAppState**>(0x1445F8) = nullptr;
        auto release = reinterpret_cast<Release>(
            GetProcAddress(GetModuleHandleW(L"msvcr90.dll"), "??_V@YAXPEAX@Z"));
        constexpr auto first = 0x388;
#else
        auto release = binary.Function<Release>(0x109154);
        constexpr auto first = 0x350;
#endif
        void* records[9]{};
        std::memcpy(records, reinterpret_cast<const char*>(&app->state) + first, sizeof records);
        auto* displays = static_cast<mdl::DisplayClipboardRecord*>(records[3]);
        for (std::uint32_t i = 0; i < app->state.reservedClipboardCounts.displays; ++i) {
            release(displays[i].ikStates);
            release(displays[i].selectorStates);
        }
        for (auto* buffer : records)
            if (buffer)
                release(buffer);
    }
};

void Seed(mdl::ModelRecord& model) {
    model.UndoCursor() = model.LatestUndoCursor() = mdl::kUndoHistoryDepth - 2;
    strcpy_s(model.boneTable[0].name, "A\x8D\xB6leg");
    strcpy_s(model.boneTable[4].name, "B\x89\x45leg");
    for (std::uint32_t i = 0; i < model.boneCount; ++i)
        model.boneKeys[i].allocated = 0;
    for (std::uint32_t i = 0; i < model.morphCount; ++i)
        model.morphKeys[i].allocated = 0;
    auto& key = model.boneKeys[0];
    key.allocated = 1;
    key.position[0] = 1.5f;
    key.rotation[1] = .6f;
    key.rotation[3] = .8f;
    key.physicsDisabled = 1;
    key.interpolation[4] = 42;
    key.next = model.boneCount;
    auto& second = model.boneKeys[key.next];
    second = key;
    second.next = 0;
    second.frame = 2;
    second.position[0] = 4;
    model.morphKeys[0].allocated = 1;
    model.morphKeys[0].value = .75f;
    model.displayKeys[0].allocated = 1;
    mdl::IkStates(model.displayKeys[0])[0] = 0;
}

void Compare(MMDApp& port, MMDApp& native) {
    auto& a = *port.SelectedModel();
    auto& b = *native.SelectedModel();
    Check(port.CurrentFrame() == native.CurrentFrame() &&
              port.SceneModified() == native.SceneModified() &&
              port.PhysicsResetPending() == native.PhysicsResetPending(),
          "editor flags and frame");
    Check(a.UndoCursor() == b.UndoCursor() && a.LatestUndoCursor() == b.LatestUndoCursor() &&
              a.undoDirty == b.undoDirty && a.redoDirty == b.redoDirty,
          "editor history state");
    Check(a.maxFrame == b.maxFrame && port.LastRegisteredFrame() == native.LastRegisteredFrame(),
          "last frame");
    const auto& counts = port.ClipboardCounts();
    const auto& ref = native.state.reservedClipboardCounts;
    Check(counts.bones == ref.bones && counts.morphs == ref.morphs &&
              counts.displays == ref.displays && counts.cameras == ref.cameras &&
              counts.lights == ref.lights && counts.shadows == ref.shadows &&
              counts.gravity == ref.gravity && counts.accessories == ref.accessories &&
              port.BonePoseClipboardCount() == native.state.reservedCopiedBoneCount,
          "clipboard counts");
    for (int ring = 0; ring < 2; ++ring) {
        for (int slot = 0; slot < mdl::kUndoHistoryDepth; ++slot) {
            const auto& undo = a.undoRings[ring].slots[slot];
            const auto& expected = b.undoRings[ring].slots[slot];
            Check(undo.operation == expected.operation && undo.recordCount == expected.recordCount,
                  "undo kinds and sizes");
            if (undo.operation == mdl::UndoOperation::BoneKeys ||
                undo.operation == mdl::UndoOperation::ChainedBoneKeys) {
                if (ring == 0)
                    Check(undo.frame == expected.frame, "undo frame");
                for (int k = 0; k < undo.recordCount; ++k)
                    Check(undo.keySnapshots[k].index == expected.keySnapshots[k].index,
                          "undo slot order");
            }
        }
    }
    for (unsigned i = 0; i < 32; ++i) {
        if (port.CameraMode()) {
            const auto equal = [](const auto& lhs, const auto& rhs) {
                return lhs.frame == rhs.frame && lhs.next == rhs.next &&
                       lhs.previous == rhs.previous && lhs.selected == rhs.selected;
            };
            Check(equal(port.CameraKeys()[i], native.CameraKeys()[i]), "camera track");
            Check(equal(port.LightKeys()[i], native.LightKeys()[i]), "light track");
            Check(equal(port.ShadowKeys()[i], native.ShadowKeys()[i]), "shadow track");
            Check(equal(port.GravityKeys()[i], native.GravityKeys()[i]), "gravity track");
            if (i == 0 || port.CameraKeys()[i].frame)
                Near(port.CameraKeys()[i].distance, native.CameraKeys()[i].distance,
                     "camera distance");
            if (i == 0 || port.LightKeys()[i].frame)
                Near(port.LightKeys()[i].direction[1], native.LightKeys()[i].direction[1],
                     "light direction");
        }
        auto& key = a.boneKeys[i];
        auto& other = b.boneKeys[i];
        if (key.frame != other.frame || key.previous != other.previous || key.next != other.next ||
            key.allocated != other.allocated || key.physicsDisabled != other.physicsDisabled) {
            std::fprintf(
                stderr,
                "bone slot %u: frame,prev,next,selected,physics %u,%u,%u,%d,%d vs %u,%u,%u,%d,%d\n",
                i, key.frame, key.previous, key.next, key.allocated, key.physicsDisabled,
                other.frame, other.previous, other.next, other.allocated, other.physicsDisabled);
            Check(false, "bone links and flags");
        }
        if (key.frame || i < a.boneCount) {
            Check(!std::memcmp(key.interpolation, other.interpolation, 16), "interpolation");
            for (int j = 0; j < 3; ++j)
                Near(key.position[j], other.position[j], "key position");
            for (int j = 0; j < 4; ++j)
                Near(key.rotation[j], other.rotation[j], "key rotation");
        }
        auto& morph = a.morphKeys[i];
        auto& otherMorph = b.morphKeys[i];
        Check(morph.frame == otherMorph.frame && morph.next == otherMorph.next &&
                  morph.allocated == otherMorph.allocated && morph.value == otherMorph.value,
              "morph keys");
        auto& display = a.displayKeys[i];
        auto& otherDisplay = b.displayKeys[i];
        Check(display.frame == otherDisplay.frame && display.next == otherDisplay.next &&
                  display.visible == otherDisplay.visible &&
                  display.allocated == otherDisplay.allocated,
              "display keys");
        if (display.frame || i == 0) {
            Check(mdl::IkStates(display)[0] == mdl::IkStates(otherDisplay)[0], "IK state");
            for (std::uint32_t j = 0; j < a.boneOrderCount; ++j) {
                const auto& actual = mdl::SelectorStates(display)[j];
                const auto& wanted = mdl::SelectorStates(otherDisplay)[j];
                Check(actual.modelIndex == wanted.modelIndex &&
                          actual.boneIndex == wanted.boneIndex,
                      "external parent");
            }
        }
    }
}

void Exercise(Fixture& fixture, NativeEditor& editor) {
    auto& app = *fixture.app;
    auto& native = *editor.app;
    auto& model = *app.SelectedModel();
    Seed(model);
    Seed(*native.SelectedModel());
    auto command = [&](int id) {
        std::fprintf(stderr, "command %d frame %d\n", id, app.CurrentFrame());
        const auto controls = [&] {
            return std::array<BOOL, 4>{
                IsWindowEnabled(GetDlgItem(fixture.window, panel::kUndoButton)),
                IsWindowEnabled(GetDlgItem(fixture.window, panel::kRedoButton)),
                IsWindowEnabled(GetDlgItem(fixture.window, panel::kPasteButton)),
                IsWindowEnabled(GetDlgItem(fixture.window, panel::kReversePasteButton))};
        };
        const auto before = controls();
        CommandDispatch(nullptr, id);
        const auto after = controls();
        const int buttons[] = {panel::kUndoButton, panel::kRedoButton, panel::kPasteButton,
                               panel::kReversePasteButton};
        for (std::size_t i = 0; i < before.size(); ++i)
            EnableWindow(GetDlgItem(fixture.window, buttons[i]), before[i]);
        editor.Dispatch(id);
        Check(controls() == after, "editor buttons");
        Compare(app, native);
    };
    auto frame = [&](int f) { app.CurrentFrame() = native.CurrentFrame() = f; };
    auto select = [&](const char* name, const char* start, const char* end) {
        SendDlgItemMessageA(fixture.window, panel::kRegisterScopeCombo, CB_RESETCONTENT, 0, 0);
        fixture.Add(panel::kRegisterScopeCombo, name);
        fixture.Pick(panel::kRegisterScopeCombo, 0);
        SetDlgItemTextA(fixture.window, panel::kRangeStartEdit, start);
        SetDlgItemTextA(fixture.window, panel::kRangeStopEdit, end);
        command(panel::kSelectRangeButton);
    };
    command(panel::kCopyFramesButton);
    Check(app.ClipboardCounts().bones == 2 && app.ClipboardCounts().morphs == 1 &&
              app.ClipboardCounts().displays == 1,
          "mixed copy");
    frame(10);
    command(panel::kPasteButton);
    command(panel::kUndoButton);
    command(panel::kRedoButton);
    frame(20);
    command(panel::kReversePasteButton);
    Check(model.boneKeys[4].next && model.boneKeys[model.boneKeys[4].next].position[0] == -1.5f,
          "mirror matches side suffix despite unequal prefixes");
    command(panel::kUndoButton);
    command(panel::kRedoButton);
    frame(12);
    command(MDS_CMD_INSERT_BONE_CAMERA_FRAME_LINE);
    command(MDS_CMD_DELETE_BONE_CAMERA_FRAME_LINE);
    command(panel::kUndoButton);
    command(panel::kRedoButton);

    select("All frame", "10", "12");
    select("All facial", "20", "10");
    select("All bone", "12", "12");
    command(panel::kSelectColumnButton);
    model.boneTable[0].hasRigidBody = native.SelectedModel()->boneTable[0].hasRigidBody = 1;
    ApplyPhysicsOnOff(0);
    editor.SetPhysicsDisabled(false);
    Compare(app, native);
    command(panel::kUndoButton);
    command(panel::kRedoButton);
    for (auto* m : {&model, native.SelectedModel()}) {
        Check(m->boneOrderCount && m->displayKeys[0].next, "external parent setup");
        m->boneOrderTable[0].boneIndex = 2;
        strcpy_s(m->boneTable[2].name, "\x83\x8B\x81\x5B\x83\x67");
        mdl::SelectorStates(m->displayKeys[m->displayKeys[0].next])[0] = {-1, 2};
    }

    HWND dialog = CreateWindowA("STATIC", "", WS_CHILD, 0, 0, 1, 1, fixture.window, nullptr,
                                nullptr, nullptr);
    Check(dialog != nullptr, "range controls");
    for (int id :
         {panel::kScaleFromEdit, panel::kScaleToEdit, panel::kScaleRateEdit,
          panel::kScaleBoneCheckbox, panel::kScaleMorphCheckbox, panel::kScaleDispIkCheckbox}) {
        const bool checkbox = id >= panel::kScaleBoneCheckbox;
        Check(CreateWindowA(checkbox ? "BUTTON" : "EDIT", "",
                            WS_CHILD | (checkbox ? BS_CHECKBOX : 0), 0, 0, 1, 1, dialog,
                            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr,
                            nullptr) != nullptr,
              "scale field");
        if (checkbox)
            CheckDlgButton(dialog, id, BST_CHECKED);
    }
    SetDlgItemTextA(dialog, panel::kScaleFromEdit, "10");
    SetDlgItemTextA(dialog, panel::kScaleToEdit, "18");
    for (const auto* scale : {"0.25", "1.5"}) {
        std::fprintf(stderr, "scale %s\n", scale);
        SetDlgItemTextA(dialog, panel::kScaleRateEdit, scale);
        ApplyFrameRangeScale(dialog);
        editor.Scale(dialog);
        Compare(app, native);
        Check(app.ClipboardCounts().bones == 2 && app.BoneClipboard()[1].frame == 2,
              "range edit preserves clipboard");
        Check(mdl::SelectorStates(model.displayKeys[model.displayKeys[0].next])[0].boneIndex == 2,
              "range edit preserves root selector");
        if (std::strcmp(scale, "0.25") == 0) {
            const auto& first = model.boneKeys[model.boneKeys[0].next];
            const auto& merged = model.boneKeys[first.next];
            Check(merged.frame == 10 && merged.position[0] == 4, "last slot wins after truncation");
        }
        command(panel::kUndoButton);
        command(panel::kRedoButton);
    }
    DestroyWindow(dialog);
    for (auto* m : {&model, native.SelectedModel()}) {
        std::memset(m->boneSelection, 0, m->boneCount);
        m->boneSelection[0] = 1;
        m->boneTable[0].trans[0] = 7;
        m->boneTable[0].rotQuat[1] = .6f;
        m->boneTable[0].rotQuat[3] = .8f;
    }
    command(panel::kCopyBonePoseButton);
    command(panel::kBoneReversePasteButton);
    Check(model.boneSelection[4] && native.SelectedModel()->boneSelection[4],
          "mirror selects opposite bone");
    Near(model.boneTable[4].trans[0], -7, "mirrored position");
    Near(model.boneTable[4].trans[0], native.SelectedModel()->boneTable[4].trans[0],
         "native mirrored position");
    command(panel::kUndoButton);
    command(panel::kRedoButton);
    command(panel::kBonePasteButton);

    frame(35);
    model.selectedBone = native.SelectedModel()->selectedBone = 4;
    confirmations = 2;
    command(MDS_CMD_PASTE_AT_DIFFERENT_FRAME);
    Check(!confirmations, "both editors confirmed target paste");
    command(panel::kUndoButton);
    command(panel::kRedoButton);
    frame(10);
    command(MDS_CMD_INSERT_MORPH_LIGHT_FRAME_LINE);
    command(MDS_CMD_DELETE_MORPH_LIGHT_FRAME_LINE);
    command(MDS_CMD_REGISTER_ALL_MORPH_FRAMES);
    frame(0);
    command(MDS_CMD_DELETE_BONE_CAMERA_FRAME_LINE);
    command(MDS_CMD_DELETE_BONE_CAMERA_FRAME_LINE);
    command(panel::kUndoButton);
    command(panel::kRedoButton);
    for (auto* side : {&app, &native}) {
        side->CameraMode() = 1;
        side->CameraKeys()[0].selected = 1;
        side->LightKeys()[0].direction[1] = -1;
        side->LightKeys()[0].selected = 1;
        side->GravityKeys()[0].selected = 1;
        side->ShadowKeys()[0].selected = 1;
    }
    command(panel::kCopyFramesButton);
    frame(6);
    command(panel::kPasteButton);
    command(MDS_CMD_INSERT_BONE_CAMERA_FRAME_LINE);
    command(MDS_CMD_INSERT_MORPH_LIGHT_FRAME_LINE);
    command(MDS_CMD_DELETE_BONE_CAMERA_FRAME_LINE);
    command(MDS_CMD_DELETE_MORPH_LIGHT_FRAME_LINE);
    select("camera", "6", "6");
    command(panel::kSelectColumnButton);
    command(panel::kDeleteFramesButton);
    command(panel::kCopyFramesButton);
    command(panel::kPasteButton);
    app.ReleaseClipboardBuffers();
}
} // namespace

int main(int argc, char** argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    SetWindowsHookExA(WH_CBT, ConfirmPaste, nullptr, GetCurrentThreadId());
    try {
        Check(argc == 3 && std::string(argv[1]) == "--original", "original MMD path");
        OriginalPhysicsModule binary(std::filesystem::absolute(argv[2]));
        Fixture fixture(true);
        Check(fixture.ready, "fixture");
        const auto path = fixture.directory / L"editor.pmx";
        WriteComplexModel(path);
        fixture.LoadModelFile(path, 0, 0);
        OriginalModelScene original(binary, fixture, path, 1, true);
        fixture.app->SetSelectedModelSlot(0);
        fixture.app->CameraMode() = 0;
        fixture.app->PlaybackPhysicsMode() = 0;
        RebuildTimelineTrackPanel(fixture.app.get());
        NativeEditor editor(original, *fixture.app);
        Exercise(fixture, editor);
        Check(!dialogs, "unexpected dialogs");
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
    return 0;
}
