#include "original_model.hpp"
#include "../src/model/global_key_track.hpp"
#include "../src/app/pump_input.hpp"
#include "../src/window/panel_layout.hpp"
#include "../src/window/outside_parent.hpp"
#include "mikudancestudio/menu_commands.h"
#include "mikudancestudio/screen_vertex.hpp"

#include <fstream>
#include <iterator>
#include <tuple>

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
    MMDAppState** global = binary.Function<MMDAppState**>(sizeof(void*) == 8 ? 0x1445F8 : 0x14593C);
    MMDAppState* previous = *global;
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
        *global = &app->state;
        RebuildTimelineTrackPanel(app.get());
    }
    void RegisterGravity() {
#if defined(_M_X64)
        binary.Function<BOOL (*)()>(0x95DD0)();
#else
        binary.Function<int(__thiscall*)(MMDAppState*, int)>(0x60080)(&app->state, 0);
#endif
    }
    void Paint() {
#if defined(_M_X64)
        binary.Function<void (*)(MMDAppState*)>(0x60EA0)(&app->state);
#else
        binary.Function<void(__thiscall*)(MMDAppState*)>(0x14610)(&app->state);
#endif
    }
    void Move(int x, int y) {
#if defined(_M_X64)
        binary.Function<void (*)(WORD, WORD)>(0x380C0)(WORD(x), WORD(y));
#else
        using MouseMove = void(__thiscall*)(MMDAppState*, WORD, WORD);
        binary.Function<MouseMove>(0x44CC0)(&app->state, WORD(x), WORD(y));
#endif
    }
    // The original stores one count and pointer for each of its eight tracks.
    struct DragBand {
        int count;
        TimelineSelectionRecord* records;
    };
    DragBand DragSelection(TimelineSelectionBand band) const {
        DragBand selected{};
        const auto offset = offsetof(MMDAppState, reservedTimelineSelectionSlots) +
                            static_cast<std::size_t>(band) * sizeof(DragBand);
        std::memcpy(&selected, reinterpret_cast<const char*>(&app->state) + offset,
                    sizeof selected);
        return selected;
    }
    std::vector<TimelineSelectionRecord*> gravityBuffers;
    void Button(bool down) {
#if defined(_M_X64)
        binary.Function<void (*)()>(down ? 0x39C60 : 0x3D670)();
#else
        binary.Function<void(__thiscall*)(MMDAppState*)>(down ? 0x46A70 : 0x4A9A0)(&app->state);
#endif
        // Both native builds forget to free the gravity track at mouse-up.
        if (down && app->CameraMode() && app->DraggingTimelineKeys()) {
            if (auto* records = DragSelection(TimelineSelectionBand::Gravity).records)
                gravityBuffers.push_back(records);
        }
    }
    void Dispatch(WPARAM message, HWND control = nullptr) {
#if defined(_M_X64)
        binary.Function<void (*)(HWND, WPARAM)>(0x3F550)(control, message);
#else
        using Command = void(__thiscall*)(MMDAppState*, HWND, WPARAM);
        binary.Function<Command>(0x7E8A0)(&app->state, control, message);
#endif
    }
    void SetEnglishNameDialog(HWND window) {
        app->state.reservedEnglishNameDialog = window;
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
        *global = previous;
        ReleaseGlobalTimelineTracks(*app);
        for (int slot = 0; slot < mdl::kAccessorySlotCount; ++slot)
            ::operator delete(app->AccessoryKeys(slot));
        using Release = void (*)(void*);
#if defined(_M_X64)
        auto release = reinterpret_cast<Release>(
            GetProcAddress(GetModuleHandleW(L"msvcr90.dll"), "??_V@YAXPEAX@Z"));
        constexpr auto first = 0x388;
#else
        auto release = binary.Function<Release>(0x109154);
        constexpr auto first = 0x350;
#endif
        for (auto* buffer : gravityBuffers)
            release(buffer);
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

// Use a colour-coded marker sheet so that an incorrect icon or mask row
// shows up in the comparison even without loading either application's UI resources.
struct TimelineSurface {
    static constexpr int width = 256;
    static constexpr int height = 128;
    MMDApp& app;
    HDC dc = CreateCompatibleDC(nullptr);
    void* pixels = nullptr;
    HBITMAP bitmap = nullptr;
    HGDIOBJ previous = nullptr;

    explicit TimelineSurface(MMDApp& target) : app(target) {
        BITMAPINFO info{};
        info.bmiHeader = {sizeof(BITMAPINFOHEADER), width, -height, 1, 32, BI_RGB};
        bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
        Check(dc && bitmap && pixels, "timeline surface");
        previous = SelectObject(dc, bitmap);
        app.PanelDC() = dc;
        app.PanelSpareBitmap() = CreateCompatibleBitmap(dc, width, height);
        std::array<DWORD, 55 * 22> sheet{};
        for (int y = 0; y < 22; ++y)
            for (int x = 0; x < 44; ++x)
                sheet[y * 55 + x] = (1 + x / 11 + 4 * (y / 11)) * 0x102030;
        app.state.bmpRes101 = CreateBitmap(55, 22, 1, 32, sheet.data());
        Check(app.PanelSpareBitmap() && app.state.bmpRes101,
              "timeline background and marker sheet");
        app.Renderer()->screenWidth = app.Renderer()->screenHeight = 900;
    }
    ~TimelineSurface() {
        SelectObject(dc, previous);
        DeleteObject(bitmap);
        DeleteObject(app.PanelSpareBitmap());
        DeleteObject(app.state.bmpRes101);
        DeleteDC(dc);
        app.PanelDC() = nullptr;
        app.PanelSpareBitmap() = nullptr;
        app.state.bmpRes101 = nullptr;
    }
    void CompareGrid(const TimelineSurface& other) const {
        GdiFlush();
        // Exclude the text ruler and the track names.
        for (int y = 16; y < height; ++y) {
            const auto* a = static_cast<const DWORD*>(pixels) + y * width;
            const auto* b = static_cast<const DWORD*>(other.pixels) + y * width;
            for (int x = 94; x < 230; ++x) {
                if (a[x] != b[x]) {
                    std::fprintf(stderr, "timeline (%d,%d): %08lx vs %08lx\n", x, y, a[x], b[x]);
                    Check(false, "timeline grid pixels");
                }
            }
        }
    }
};

void ExerciseTimeline(MMDApp& port, NativeEditor& editor) {
    auto& native = *editor.app;
    TimelineSurface actualPanel(port), expectedPanel(native);
    auto compare = [&] {
        actualPanel.CompareGrid(expectedPanel);
        Check(port.MouseX() == native.MouseX() && port.MouseY() == native.MouseY() &&
                  port.TimelineDragActive() == native.TimelineDragActive() &&
                  port.DraggingTimelineKeys() == native.DraggingTimelineKeys() &&
                  port.WindowLayoutReady() == native.WindowLayoutReady(),
              "mouse state");
        Compare(port, native);
        const auto sameHits = [](const auto& left, const auto& right) {
            return std::equal(std::begin(left), std::end(left), std::begin(right));
        };
        Check(sameHits(port.state.rowHitBone, native.state.rowHitBone) &&
                  sameHits(port.state.rowHitMorph, native.state.rowHitMorph) &&
                  sameHits(port.state.rowHitIk, native.state.rowHitIk),
              "model hit maps");
        Check(sameHits(port.state.rowHitBand0, native.state.rowHitBand0) &&
                  sameHits(port.state.rowHitBand1, native.state.rowHitBand1) &&
                  sameHits(port.state.rowHitBand2, native.state.rowHitBand2) &&
                  sameHits(port.state.rowHitBand3, native.state.rowHitBand3) &&
                  sameHits(port.state.rowHitAcc, native.state.rowHitAcc),
              "global hit maps");
        for (int i = 0; i < 8; ++i) {
            const auto band = static_cast<TimelineSelectionBand>(i);
            const auto& actual = port.TimelineSelectionRecords(band);
            if (!port.DraggingTimelineKeys()) {
                Check(actual.empty(), "released drag records");
                continue;
            }
            const auto expected = editor.DragSelection(band);
            Check(actual.size() == static_cast<std::size_t>(expected.count), "drag count");
            for (std::size_t j = 0; j < actual.size(); ++j) {
                const auto& a = actual[j];
                const auto& b = expected.records[j];
                Check(a.originalFrame == b.originalFrame, "original drag frame");
                if (band == TimelineSelectionBand::Accessory)
                    Check(a.accessoryKeyIndex == b.accessoryKeyIndex &&
                              a.accessorySlot == b.accessorySlot,
                          "accessory drag record");
                else
                    Check(a.keyIndex == b.keyIndex, "drag record");
            }
        }
        for (int slot : {2, 17}) {
            for (int i = 0; i < 4; ++i) {
                auto& key = port.AccessoryKeys(slot)[i];
                auto& other = native.AccessoryKeys(slot)[i];
                Check(key.frame == other.frame && key.selected == other.selected &&
                          key.previous == other.previous && key.next == other.next,
                      "accessory selection and frames");
            }
        }
    };
    auto move = [&](int x, int y) {
        std::fprintf(stderr, "move %d %d\n", x, y);
        HandleMouseMove(WORD(x), WORD(y));
        editor.Move(x, y);
        compare();
    };
    auto down = [&](int x, int y) {
        move(x, y);
        HandleLButtonDown(&port);
        editor.Button(true);
        compare();
    };
    auto up = [&] {
        HandleLButtonUp(&port);
        editor.Button(false);
        compare();
    };
    auto click = [&](int x, int y) {
        down(x, y);
        up();
    };
    auto modifiers = [&](bool shift, bool ctrl = false) {
        port.ShiftModifierState() = native.ShiftModifierState() = shift ? 3 : 0;
        port.CtrlModifierState() = native.CtrlModifierState() = ctrl ? 3 : 0;
    };
    auto paint = [&] {
        PanelPaint(&port);
        editor.Paint();
        compare();
    };
    using Rebuild = void(__thiscall*)(MMDAppState*);
    const auto rebuild = editor.binary.Function<Rebuild>(sizeof(void*) == 8 ? 0x5F7F0 : 0x2F1E0);
    for (int scroll : {0, 3}) {
        for (bool expanded : {false, true}) {
            for (auto* side : {&port, &native}) {
                auto& model = *side->SelectedModel();
                model.boneListPos = scroll;
                for (int group = 2; group < model.groupCount; ++group)
                    model.displayGroups[group].flags = expanded;
            }
            RebuildTimelineTrackPanel(&port);
            rebuild(&native.state);
            const auto& a = *port.SelectedModel();
            const auto& b = *native.SelectedModel();
            Check(
                a.boneListRows == b.boneListRows && a.boneListSelLine == b.boneListSelLine &&
                    !std::memcmp(a.boneListRowType, b.boneListRowType, sizeof a.boneListRowType) &&
                    !std::memcmp(a.boneListRowRecord, b.boneListRowRecord,
                                 sizeof a.boneListRowRecord) &&
                    std::equal(a.boneTimelineRows, a.boneTimelineRows + a.boneCount,
                               b.boneTimelineRows) &&
                    std::equal(a.morphTimelineRows, a.morphTimelineRows + a.morphCount,
                               b.morphTimelineRows),
                "scrolled and collapsed track mappings");
        }
    }
    port.SelectedModel()->boneListPos = native.SelectedModel()->boneListPos = 0;

    // Allocate out of frame order. The two selected keys can move together
    // between the root and the stationary key at frame 8.
    auto seedTrack = [](auto* keys, unsigned first) {
        unsigned previous = 0;
        unsigned frame = 0;
        for (auto slot : {first + 1, first, first + 2}) {
            auto& key = keys[slot];
            key = keys[0];
            key.previous = previous;
            key.next = 0;
            key.frame = frame += 2;
            keys[previous].next = slot;
            previous = slot;
        }
        keys[previous].frame = 8;
    };
    for (auto* app : {&port, &native}) {
        auto& model = *app->SelectedModel();
        std::fill_n(model.boneTimelineRows, model.boneCount, 0);
        std::fill_n(model.morphTimelineRows, model.morphCount, 0);
        model.boneTimelineRows[0] = 1;
        model.morphTimelineRows[0] = 2;
        model.boneListSelLine = 3;
        seedTrack(model.boneKeys, model.boneCount);
        seedTrack(model.morphKeys, model.morphCount);
        RegisterDisplayKeyCurrent(&model, 4);
        model.boneTable[0].hasRigidBody = 1;
        model.maxFrame = app->LastRegisteredFrame() = 8;
    }
    paint();
    auto& model = *port.SelectedModel();
    // A real marker must have been painted, otherwise equal empty surfaces
    // could mask a broken test fixture.
    const auto marker = GetPixel(port.PanelDC(), 100, 35);
    Check(marker != CLR_INVALID && marker != 0, "test marker visible");
    const auto first = model.boneKeys[0].next;
    const auto second = model.boneKeys[first].next;
    port.PlaybackActive() = native.PlaybackActive() = 1;
    click(126, 180);
    Check(!model.boneKeys[first].allocated, "playback ignores timeline presses");
    port.PlaybackActive() = native.PlaybackActive() = 0;
    click(126, 180);
    modifiers(true);
    click(152, 180);
    click(100, 180);
    click(152, 208);
    click(152, 194);
    click(152, 194);
    Check(!model.morphKeys[model.morphCount].allocated, "Shift toggles the morph off");
    click(152, 194);
    modifiers(false);
    Check(model.boneKeys[0].allocated && model.boneKeys[first].allocated &&
              model.boneKeys[second].allocated && model.morphKeys[model.morphCount].allocated &&
              model.displayKeys[model.displayKeys[0].next].allocated,
          "mixed model selection");
    down(152, 180);
    move(164, 180);
    Check(model.boneKeys[first].frame == 2, "sub-frame motion leaves the key in place");
    move(230, 180);
    Check(model.boneKeys[first].frame == 6 && model.boneKeys[second].frame == 7,
          "drag stops at next unselected key");
    move(74, 180);
    Check(model.boneKeys[0].frame == 0 && model.boneKeys[first].frame == 1 &&
              model.boneKeys[second].frame == 2,
          "drag stops at fixed root");
    move(152, 180);
    Check(model.boneKeys[first].frame == 2 && model.boneKeys[second].frame == 4,
          "returning to the anchor restores both frames");
    move(165, 180);
    up();
    for (int id : {panel::kUndoButton, panel::kRedoButton}) {
        CommandDispatch(nullptr, id);
        editor.Dispatch(id);
        compare();
    }
    Check(model.boneKeys[first].frame == 3 && model.boneKeys[second].frame == 5,
          "redo restores the drag");
    click(115, 230);
    const auto history = model.UndoCursor();
    click(165, 208);
    down(165, 208);
    move(178, 208);
    up();
    Check(model.displayKeys[model.displayKeys[0].next].frame == 6 && model.UndoCursor() == history,
          "display-only drag creates no bone undo");
    down(205, 230);
    move(97, 175);
    move(142, 195);
    up();
    modifiers(true, true);
    down(201, 230);
    move(105, 175);
    up();
    modifiers(false);

    // A collapsed row is painted once per member. Shift-clicking an
    // already selected bone group differs from doing so on a morph group.
    for (auto* app : {&port, &native}) {
        auto& m = *app->SelectedModel();
        m.boneTimelineRows[0] = -1;
        m.boneTimelineRows[1] = -1;
        m.morphTimelineRows[0] = -2;
    }
    paint();
    click(139, 180);
    Check(model.boneKeys[first].allocated, "click selects the collapsed bone group");
    modifiers(true);
    click(139, 180);
    Check(!model.boneKeys[first].allocated, "Shift clears the collapsed bone group");
    click(165, 194);
    click(165, 194);
    Check(model.morphKeys[model.morphCount].allocated, "Shift preserves the collapsed morph group");
    modifiers(false);
    down(194, 212);
    move(105, 169);
    up();

    for (auto* app : {&port, &native}) {
        app->CameraMode() = 1;
        app->LightKeys()[0].direction[1] = -1;
        seedTrack(app->CameraKeys(), 1);
        seedTrack(app->LightKeys(), 1);
        seedTrack(app->ShadowKeys(), 1);
        seedTrack(app->GravityKeys(), 1);
        std::fill_n(app->state.jointLineMap, 200, -1);
        app->state.jointLineMap[0] = 17;
        app->state.jointLineMap[1] = 2;
        for (int slot : {2, 17})
            seedTrack(app->AccessoryKeys(slot), 1);
    }
    paint();
    click(96, 165);
    Check(port.CameraKeys()[0].selected, "the first four pixels before the ruler hit frame zero");
    modifiers(true);
    click(99, 165);
    Check(!port.CameraKeys()[0].selected, "Shift toggles the same key at the ruler edge");
    modifiers(false);
    down(110, 165);
    move(170, 243);
    Check(port.AccessoryKeys(17)[1].selected && port.AccessoryKeys(2)[1].selected,
          "box includes both accessories");
    move(170, 220);
    up();
    Check(!port.AccessoryKeys(2)[1].selected, "shrinking box clears second accessory");
    modifiers(true);
    click(152, 236);
    modifiers(false);
    down(152, 165);
    move(240, 165);
    move(-10, 165);
    move(152, 165);
    move(165, 165);
    up();
    click(204, 165);
    down(204, 165);
    move(269, 165);
    move(204, 165);
    up();
    Check(port.CameraKeys()[3].frame == 8 && port.LastRegisteredFrame() == 13,
          "returning from a rightward drag preserves the timeline extent");

    port.state.timelineStartFrame = native.state.timelineStartFrame = 2;
    paint();
    down(109, 165);
    move(158, 174);
    up();
    Check(port.CameraKeys()[1].selected && port.LightKeys()[1].selected,
          "a box touching the fixed track boundary includes both tracks");
    modifiers(true, true);
    down(109, 165);
    move(158, 173);
    up();
    Check(!port.CameraKeys()[1].selected && port.LightKeys()[1].selected,
          "Ctrl subtracts just the covered track while Shift preserves the other");
    modifiers(false);

    for (auto* app : {&port, &native}) {
        app->CurrentFrame() = 0;
        app->SelectGlobalTimelineTrack(GlobalTimelineTrack::Camera);
        app->GlobalTrackSelected(GlobalTimelineTrack::Light) = 1;
        app->GlobalTrackSelected(GlobalTimelineTrack::SelfShadow) = 1;
        app->GlobalTrackSelected(GlobalTimelineTrack::Gravity) = 1;
        app->LightKeys()[1].frame = 4;
        app->ShadowKeys()[1].frame = 6;
        app->GravityKeys()[1].frame = 7;
    }
    const auto jump = [&](int id) {
        CommandDispatch(nullptr, id);
        editor.Dispatch(id);
        Check(port.CurrentFrame() == native.CurrentFrame() &&
                  port.state.timelineStartFrame == native.state.timelineStartFrame &&
                  port.PhysicsResetPending() == native.PhysicsResetPending(),
              "nearest selected track and frame refresh");
    };
    for (int i = 0; i < 7; ++i)
        jump(panel::kNextKeyframeButton);
    Check(port.CurrentFrame() == 8, "forward jump stops at the last selected key");
    for (int i = 0; i < 7; ++i)
        jump(panel::kPreviousKeyframeButton);
    Check(port.CurrentFrame() == 0, "backward jump falls back to the root");
}

struct CurveSurface {
    MMDApp& app;
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP bitmap{};
    HGDIOBJ previous{};
    void* pixels{};

    explicit CurveSurface(MMDApp& target) : app(target) {
        BITMAPINFO info{};
        info.bmiHeader = {sizeof(BITMAPINFOHEADER), 128, -128, 1, 32, BI_RGB};
        bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
        Check(dc && bitmap && pixels, "curve surface");
        previous = SelectObject(dc, bitmap);
        app.CurveDC() = dc;
    }
    ~CurveSurface() {
        app.CurveDC() = nullptr;
        SelectObject(dc, previous);
        DeleteObject(bitmap);
        DeleteDC(dc);
    }
};

void ExerciseCurves(Fixture& fixture, NativeEditor& editor) {
    auto& app = *fixture.app;
    auto& native = *editor.app;
    CurveSurface portPanel(app), nativePanel(native);
    TimelineSurface portTimeline(app), nativeTimeline(native);
    const auto window = fixture.window;
    const int combo = panel::kInterpCurveCombo;
    SendDlgItemMessageA(window, combo, CB_RESETCONTENT, 0, 0);
    for (int i = 0; i < 7; ++i)
        fixture.Add(combo, "channel");
    RECT client{};
    GetClientRect(window, &client);
    const int bottom = client.bottom;
    const HWND buttons[] = {GetDlgItem(window, panel::kCurveCopyButton),
                            GetDlgItem(window, panel::kCurvePasteButton),
                            GetDlgItem(window, panel::kCurveLinearButton)};
    const auto buttonState = [&] {
        std::array<BOOL, 3> enabled{};
        for (std::size_t i = 0; i < enabled.size(); ++i)
            enabled[i] = IsWindowEnabled(buttons[i]);
        return enabled;
    };
    int steps = 0;
    const auto check = [&](const char* action) {
        ++steps;
        const auto& a = app.state;
        const auto& b = native.state;
        Check(a.curveHandlesVisible == b.curveHandlesVisible &&
                  !std::memcmp(a.curveHandles, b.curveHandles, sizeof a.curveHandles) &&
                  app.DraggedInterpolationPoint() == native.DraggedInterpolationPoint(),
              "curve handle state");
        Check(!std::memcmp(&a.curveClipboard, &b.curveClipboard, sizeof a.curveClipboard),
              "curve clipboard");
        Check(app.SceneModified() == native.SceneModified(), "curve scene dirty flag");
        Check(app.SelectedModel()->UndoCursor() == native.SelectedModel()->UndoCursor() &&
                  app.SelectedModel()->LatestUndoCursor() ==
                      native.SelectedModel()->LatestUndoCursor(),
              "curve undo history");
        for (unsigned i = 0; i < app.SelectedModel()->boneCount + 16; ++i) {
            Check(!std::memcmp(app.CameraKeys()[i].interpolation,
                               native.CameraKeys()[i].interpolation, 24),
                  "camera curve bytes");
            Check(!std::memcmp(app.SelectedModel()->boneKeys[i].interpolation,
                               native.SelectedModel()->boneKeys[i].interpolation, 16),
                  "bone curve bytes");
        }
        GdiFlush();
        const auto* actual = static_cast<const DWORD*>(portPanel.pixels);
        const auto* expected = static_cast<const DWORD*>(nativePanel.pixels);
        for (int i = 0; i < 128 * 128; ++i)
            if (actual[i] != expected[i]) {
                std::fprintf(stderr, "step %d %s pixel (%d,%d) %08lx, native %08lx\n", steps,
                             action, i % 128, i / 128, actual[i], expected[i]);
                Check(false, "curve panel pixels");
            }
    };
    const auto command = [&](WPARAM message, HWND control = nullptr) {
        const auto before = buttonState();
        CommandDispatch(control, message);
        const auto actual = buttonState();
        // The fixture shares its controls between the two editors.
        for (std::size_t i = 0; i < before.size(); ++i)
            EnableWindow(buttons[i], before[i]);
        editor.Dispatch(message, control);
        Check(buttonState() == actual, "copy, paste and linear button availability");
        check(LOWORD(message) == combo ? "channel change" : "command");
    };
    const auto selectChannel = [&](int channel) {
        fixture.Pick(combo, channel);
        command(MAKEWPARAM(combo, CBN_SELCHANGE), GetDlgItem(window, combo));
    };
    const auto press = [&](int x, int y) {
        app.MouseX() = native.MouseX() = x;
        app.MouseY() = native.MouseY() = y;
        HandleLButtonDown(&app);
        editor.Button(true);
        check("press");
    };
    const auto release = [&] {
        HandleLButtonUp(&app);
        editor.Button(false);
        check("release");
    };
    const auto move = [&](int x, int y) {
        HandleMouseMove(WORD(x), WORD(y));
        editor.Move(x, y);
        check("move");
    };
    for (auto* side : {&app, &native}) {
        Seed(*side->SelectedModel());
        side->CameraKeys()[0].selected = side->CameraKeys()[1].selected = 1;
        side->CameraKeys()[0].next = 1;
        side->CameraKeys()[1].frame = 12;
    }
    for (bool camera : {true, false}) {
        app.CameraMode() = native.CameraMode() = camera;
        const int channels = camera ? 6 : 4;
        enum class Pattern {
            Empty,
            Uniform,
            ByChannel,
            ByKey
        };
        const auto seed = [&](Pattern pattern) {
            for (auto* side : {&app, &native}) {
                auto& model = *side->SelectedModel();
                for (int i = 0; i < 2; ++i) {
                    auto& bone = model.boneKeys[i ? model.boneCount : 0];
                    auto& key = side->CameraKeys()[i];
                    if (camera)
                        key.selected = pattern != Pattern::Empty;
                    else
                        bone.allocated = pattern != Pattern::Empty;
                    for (int c = 0; c < channels; ++c) {
                        const int offset = (pattern >= Pattern::ByChannel ? c : 0) +
                                           (pattern == Pattern::ByKey ? i : 0);
                        const int values[] = {20 + offset, 36 - offset, 98 - offset, 107 + offset};
                        for (int j = 0; j < 4; ++j) {
                            const auto value = static_cast<std::uint8_t>(values[j]);
                            if (camera)
                                key.interpolation[j][c] = value;
                            else
                                bone.interpolation[4 * j + c] = value;
                        }
                    }
                }
            }
        };
        for (auto pattern :
             {Pattern::Empty, Pattern::Uniform, Pattern::ByChannel, Pattern::ByKey}) {
            seed(pattern);
            selectChannel(CB_ERR);
            for (int channel = 0; channel <= channels; ++channel)
                selectChannel(channel);
        }
        seed(Pattern::ByChannel);
        selectChannel(channels);
        command(panel::kCurveCopyButton);
        command(panel::kCurveLinearButton);
        command(panel::kCurvePasteButton);
        selectChannel(2);
        command(panel::kCurveCopyButton);
        selectChannel(channels);
        command(panel::kCurvePasteButton);
        for (int channel : {channels, 1}) {
            seed(Pattern::Uniform);
            app.SceneModified() = native.SceneModified() = 0;
            selectChannel(channel);
            press(8 + 20 + 5, bottom - 8 - 36);
            release();
            press(8 + 98, bottom - 8 - 107 - 5);
            Check(app.DraggedInterpolationPoint() == InterpolationControlPoint::None,
                  "five pixels above the second handle is outside its hit area");
            release();
            press(8 + 98 - 4, bottom - 8 - 107 + 4);
            Check(app.DraggedInterpolationPoint() == InterpolationControlPoint::Second,
                  "the handle hit area includes its four-pixel corners");
            release();
            app.PlaybackActive() = native.PlaybackActive() = 1;
            press(8 + 20, bottom - 8 - 36);
            release();
            app.PlaybackActive() = native.PlaybackActive() = 0;
            press(8 + 20 - 4, bottom - 8 - 36);
            Check(app.DraggedInterpolationPoint() == InterpolationControlPoint::First,
                  "first handle");
            move(-6, bottom + 3);
            move(119, bottom - 34);
            move(72, bottom - 71);
            release();
            selectChannel(channel);
            press(8 + 98, bottom - 8 - 107);
            Check(app.DraggedInterpolationPoint() == InterpolationControlPoint::Second,
                  "second handle");
            move(156, bottom - 160);
            move(30, bottom - 63);
            release();
            selectChannel(channel);
            if (!camera) {
                command(panel::kUndoButton);
                command(panel::kRedoButton);
            }
            command(panel::kCurveLinearButton);
            command(panel::kCurvePasteButton);
        }
    }
    // The two handles overlap. A press at their common center takes the first.
    app.CameraMode() = native.CameraMode() = 1;
    for (auto* side : {&app, &native}) {
        for (int i : {0, 1}) {
            auto& curves = side->CameraKeys()[i].interpolation;
            for (int channel = 0; channel < 6; ++channel) {
                curves[0][channel] = curves[2][channel] = 50 + channel;
                curves[1][channel] = curves[3][channel] = 70 + channel;
            }
        }
    }
    selectChannel(0);
    press(58, bottom - 78);
    Check(app.DraggedInterpolationPoint() == InterpolationControlPoint::First,
          "overlapping handles");
    move(38, bottom - 65);
    release();
    selectChannel(6);
    command(panel::kCurveCopyButton);
    app.CameraMode() = native.CameraMode() = 0;
    selectChannel(4);
    command(panel::kCurvePasteButton);
    command(panel::kCurveLinearButton);
    // An all-channel bone copy replaces only four of the six camera slots.
    command(panel::kCurveCopyButton);
    app.CameraMode() = native.CameraMode() = 1;
    selectChannel(6);
    command(panel::kCurveLinearButton);
    command(panel::kCurvePasteButton);
    Check(app.CameraKeys()[0].interpolation[0][3] == 20 &&
              app.CameraKeys()[0].interpolation[0][4] == 54 &&
              app.CameraKeys()[0].interpolation[0][5] == 55,
          "distance and FOV clipboard slots");
    // Sweep the whole control range with crossed, flat and steep curves.
    for (int x = 0; x <= 127; ++x) {
        for (auto* side : {&app, &native}) {
            for (int i : {0, 1}) {
                auto& curve = side->CameraKeys()[i].interpolation;
                curve[0][0] = x;
                curve[1][0] = (37 * x) % 128;
                curve[2][0] = 127 - x;
                curve[3][0] = (13 * x) % 128;
            }
        }
        selectChannel(0);
    }
    for (auto* side : {&app, &native}) {
        side->SelectGlobalTimelineTrack(GlobalTimelineTrack::Camera);
        auto& model = *side->SelectedModel();
        std::fill_n(model.boneSelection, model.boneCount, 0);
        model.boneSelection[0] = 1;
    }

    for (bool camera : {true, false}) {
        app.CameraMode() = native.CameraMode() = camera;
        selectChannel(camera ? 6 : 4);
        for (int autoMode : {BST_UNCHECKED, BST_CHECKED}) {
            Check(CheckDlgButton(window, panel::kAutoInterpolationCheckbox, autoMode) != FALSE,
                  "set automatic interpolation");
            // Overwrite, append and insert between existing keys. Include a
            // turn, a constant lane and a run in the same direction.
            for (int frame : {2, 10, 6, 4, 8, 0, autoMode == BST_CHECKED ? 5 : 9}) {
                for (auto* side : {&app, &native}) {
                    side->CurrentFrame() = frame;
                    auto& bone = side->SelectedModel()->boneTable[0];
                    bone.trans[0] = static_cast<float>(frame);
                    bone.trans[1] = frame == 6 ? -2.0f : 3.0f;
                    bone.trans[2] = 0;
                }
                command(camera ? panel::kRegisterCameraButton : panel::kRegisterFrameButton);
                const auto& model = *app.SelectedModel();
                if (camera) {
                    const auto* keys = app.CameraKeys();
                    Check(std::any_of(keys, keys + 12,
                                      [frame](const auto& key) {
                                          return key.selected &&
                                                 key.frame == static_cast<unsigned>(frame);
                                      }),
                          "registered camera key");
                } else {
                    Check(std::any_of(model.boneKeys, model.boneKeys + model.boneCount + 12,
                                      [frame](const auto& key) {
                                          return key.allocated &&
                                                 key.frame == static_cast<unsigned>(frame);
                                      }),
                          "registered bone key");
                }
            }
        }
    }
    for (auto* side : {&app, &native}) {
        side->CameraMode() = 1;
        for (std::size_t i = 0; i < mdl::kTimelineKeyCapacity; ++i)
            side->CameraKeys()[i].selected = 0;
        auto& last = side->CameraKeys()[mdl::kTimelineKeyCapacity - 1];
        last = {};
        last.frame = 123;
        last.selected = 1;
        last.interpolation[2][2] = last.interpolation[3][2] = 127;
        side->DraggedInterpolationPoint() = InterpolationControlPoint::Second;
        side->state.curveClipboard = {};
    }
    selectChannel(CB_ERR);
    Check(app.state.curveHandlesVisible && IsWindowEnabled(buttons[0]) &&
              IsWindowEnabled(buttons[1]) && IsWindowEnabled(buttons[2]),
          "last camera slot preview without a channel");
    std::printf("%d curve editor states match MMD\n", steps);
}

struct PlaybackPanel {
    MMDApp& app;
    MMDApp& native;
    HMENU menu = CreateMenu();

    void Initialize(IDirect3DDevice9* device) {
        Check(AppendMenuA(menu, MF_STRING, MDS_CMD_PASTE_AT_DIFFERENT_FRAME, "Paste") &&
                  SetMenu(app.MainWindow(), menu),
              "editor menu");
        for (auto* side : {&app, &native}) {
            for (auto* buffer : {&side->LeftViewportVertices(), &side->RightViewportVertices()})
                Check(SUCCEEDED(device->CreateVertexBuffer(kBackgroundQuadBytes, D3DUSAGE_WRITEONLY,
                                                           kTexturedScreenVertexFvf,
                                                           D3DPOOL_MANAGED, buffer, nullptr)),
                      "viewport quad");
        }
    }

    ~PlaybackPanel() {
        for (auto* side : {&app, &native}) {
            for (auto* buffer : {&side->LeftViewportVertices(), &side->RightViewportVertices()}) {
                if (*buffer)
                    (*buffer)->Release();
                *buffer = nullptr;
            }
        }
        SetMenu(app.MainWindow(), nullptr);
        DestroyMenu(menu);
    }
};

void CompareControlDrawing(Fixture& fixture, NativeEditor& editor, WNDPROC original) {
    auto& app = *fixture.app;
    auto& native = *editor.app;
    const HWND window = fixture.window;
    const auto draw = [&](UINT_PTR id, DWORD stage = CDDS_PREPAINT) {
        NMCUSTOMDRAW notification{};
        notification.hdr.hwndFrom = GetDlgItem(window, static_cast<int>(id));
        notification.hdr.idFrom = id;
        notification.hdr.code = NM_CUSTOMDRAW;
        notification.dwDrawStage = stage;
        notification.rc = {0, 0, 80, 22};
        const auto paint = [&](MMDApp& side, WNDPROC proc) {
            const HDC dc = side.PanelDC();
            notification.hdc = dc;
            PatBlt(dc, 0, 0, 80, 22, WHITENESS);
            SetTextColor(dc, RGB(1, 2, 3));
            SetBkMode(dc, OPAQUE);
            const auto result =
                proc(window, WM_NOTIFY, id, reinterpret_cast<LPARAM>(&notification));
            return std::make_tuple(result, GetTextColor(dc), GetBkMode(dc));
        };
        const auto actual = paint(app, MainWndProc);
        const auto expected = paint(native, original);
        if (actual != expected) {
            std::fprintf(stderr, "control %llu, draw result %lld vs %lld, color %lx vs %lx\n",
                         static_cast<unsigned long long>(id),
                         static_cast<long long>(std::get<0>(actual)),
                         static_cast<long long>(std::get<0>(expected)), std::get<1>(actual),
                         std::get<1>(expected));
            Check(false, "custom draw notification");
        }
    };

    draw(panel::kCameraDistanceButton, CDDS_POSTPAINT);
    draw(panel::kCameraDistanceButton);
    for (auto mode : {ViewportEditMode::Bone, ViewportEditMode::BoneBox, ViewportEditMode::Move,
                      ViewportEditMode::Rotate, ViewportEditMode::None}) {
        app.EditMode() = native.EditMode() = mode;
        for (int id : {panel::kBoneSelectRadio, panel::kBoxSelectRadio, panel::kBoneMoveRadio,
                       panel::kBoneRotateRadio})
            draw(id);
    }
    for (int state : {1, 0}) {
        for (auto* side : {&app, &native}) {
            side->PlaybackActive() = state;
            side->GroundGridEnabled() = state;
            side->FpsOverlayEnabled() = state;
            side->FrameVolumeControlEnabled() = state;
            side->CameraPerspective() = state;
            side->state.followCameraEnabled = state;
            side->SelectedModel()->shadowEnabled = state;
            side->SelectedModel()->additiveBlend = state;
        }
        for (int id : {panel::kPlayButton, panel::kInfoCheckbox, panel::kCoordAxisCheckbox,
                       panel::kPerspectiveCheckbox, panel::kFollowCameraCheckbox,
                       panel::kFrameVolumeCheckbox, panel::kShadowCheckbox,
                       panel::kAddBlendCheckbox, panel::kPhysicsCheckbox,
                       panel::kSelfShadowCheckbox, panel::kAccessoryAddBlendCheckbox})
            draw(id);
        for (int id = panel::kResetPositionXButton; id <= panel::kResetRotationZButton; ++id)
            draw(id);
    }
    for (int mode : {1, 2, 0}) {
        app.SelfShadowMode() = native.SelfShadowMode() = mode;
        for (int id :
             {panel::kEditOffCheckbox, panel::kEditMode1Checkbox, panel::kEditMode2Checkbox})
            draw(id);
    }
}

void CompareWindowSettings(Fixture& fixture, NativeEditor& editor, WNDPROC original) {
    const auto previous = std::filesystem::current_path();
    const auto save = [&](MMDApp& app, WNDPROC proc, const char* name) {
        const auto root = std::filesystem::absolute(fixture.directory / name);
        std::filesystem::create_directories(root / "Data");
        wcscpy_s(app.state.exeDir, root.c_str());
        wcscpy_s(app.state.dirModel, L"models");
        wcscpy_s(app.state.dirAccs, L"accessories");
        wcscpy_s(app.state.dirPose, L"poses");
        wcscpy_s(app.state.dirWave, L"waves");
        wcscpy_s(app.state.dirMotion, L"motions");
        wcscpy_s(app.state.dirUser, L"user");
        wcscpy_s(app.state.dirBg, L"backgrounds");
        app.SidebarRatio() = 0.3125f;
        app.FrameNormalization() = 41;
        std::filesystem::current_path(root);
        const auto result = proc(fixture.window, WM_DESTROY, 0, 0);
        std::filesystem::current_path(previous);
        MSG quit{};
        while (PeekMessageA(&quit, nullptr, 0, 0, PM_REMOVE) && quit.message != WM_QUIT) {}
        Check(result == 0 && quit.message == WM_QUIT && quit.wParam == 0, "window shutdown");
        std::ifstream config(root / "Data" / "mmconfig.ini", std::ios::binary);
        Check(config.good(), "window settings written");
        return std::string(std::istreambuf_iterator<char>(config), {});
    };
    const auto actual = save(*fixture.app, MainWndProc, "port");
    const auto expected = save(*editor.app, original, "original");
    Check(!actual.empty() && actual == expected, "saved window settings");
}

void CompareMenuCommands(MMDApp& app, MMDApp& native, HMENU menu, WNDPROC original) {
    constexpr int commands[] = {
        MDS_CMD_FPS_30,
        MDS_CMD_FPS_60,
        MDS_CMD_FPS_UNLIMITED,
        MDS_CMD_SCREEN_CAPTURE_MODE_1,
        MDS_CMD_SCREEN_CAPTURE_MODE_2,
        MDS_CMD_SCREEN_CAPTURE_MODE_3,
        MDS_CMD_SCREEN_CAPTURE_OFF,
        MDS_CMD_PHYSICS_ALWAYS,
        MDS_CMD_PHYSICS_ON_OFF,
        MDS_CMD_PHYSICS_TRACE,
        MDS_CMD_PHYSICS_DISABLED,
        MDS_CMD_TOGGLE_SELF_SHADOW,
        MDS_CMD_TOGGLE_MODEL_TRANSPARENCY,
        MDS_CMD_TOGGLE_COORDINATE_AXIS,
        MDS_CMD_TOGGLE_BACKGROUND_VIDEO,
        MDS_CMD_TOGGLE_PLAYBACK_PHYSICS_ON_OFF,
        MDS_CMD_TOGGLE_CAMERA_TRACKING,
    };
    for (const int command : commands)
        Check(AppendMenuA(menu, MF_STRING, command, "Command"), "add view command");

    const auto checked = [&] {
        std::array<UINT, std::size(commands)> checks{};
        for (std::size_t i = 0; i < checks.size(); ++i)
            checks[i] = GetMenuState(menu, commands[i], MF_BYCOMMAND) & MF_CHECKED;
        return checks;
    };
    const auto state = [](MMDApp& side) {
        return std::make_tuple(side.state.fpsLimit, side.CaptureMode(), side.PlaybackPhysicsMode(),
                               side.PhysicsResetPending(), side.state.selfShadowEnabled,
                               side.SelectedModel()->displayState,
                               side.state.playbackAlwaysOnOffMode, side.state.followCameraEnabled,
                               side.ViewOffsetX(), side.ViewOffsetY(), side.SceneModified());
    };
    const HWND window = app.MainWindow();
    app.CameraMode() = native.CameraMode() = 1;
    app.ViewOffsetX() = native.ViewOffsetX() = 4.0f;
    for (int command : commands) {
        app.PhysicsResetPending() = native.PhysicsResetPending() = 0;
        for (auto* side : {&app, &native})
            std::memset(side->state.letterKeyState, 0, sizeof side->state.letterKeyState);
        const auto before = checked();
        MainWndProc(window, WM_COMMAND, command, 0);
        const auto after = checked();
        for (std::size_t i = 0; i < before.size(); ++i)
            CheckMenuItem(menu, commands[i], before[i]);
        original(window, WM_COMMAND, command, 0);
        if (after != checked() || state(app) != state(native) ||
            std::memcmp(app.state.letterKeyState, native.state.letterKeyState,
                        sizeof app.state.letterKeyState)) {
            std::fprintf(stderr, "view command %d\n", command);
            Check(false, "menu check marks and scene state");
        }
    }
}

void CompareBoneReadouts(MMDApp& app, NativeEditor& editor) {
    using Refresh = void(__thiscall*)(MMDAppState*);
    const auto refresh = editor.binary.Function<Refresh>(sizeof(void*) == 8 ? 0x20DD0 : 0xD130);
    const auto read = [&] {
        std::array<std::array<char, 32>, 6> values{};
        for (int i = 0; i < 6; ++i)
            GetDlgItemTextA(app.MainWindow(), panel::kReadoutPosXEdit + i, values[i].data(), 32);
        return values;
    };
    for (int flag : {0, 1, 2, 3}) {
        for (auto* side : {&app, editor.app.get()}) {
            side->CameraMode() = 0;
            side->PlaybackPhysicsMode() = 3;
            auto& model = *side->SelectedModel();
            model.selectedBone = 0;
            auto& bone = model.boneTable[0];
            bone.hasRigidBody = static_cast<std::uint8_t>(flag);
            bone.trans[0] = 0.125f;
            bone.trans[1] = -3.125f;
            bone.trans[2] = 0.375f;
            bone.rotQuat[0] = bone.rotQuat[1] = bone.rotQuat[2] = bone.rotQuat[3] = 0.5f;
            const float backup[] = {-0.125f, 2.5f, 0.875f, 0, 0, 0, 1};
            std::copy_n(backup, 7, bone.ikBackup);
        }
        PostViewRefresh(&app);
        const auto actual = read();
        refresh(&editor.app->state);
        Check(actual == read(), "bone readout rounding and physics backup pose");
    }
}

void ComparePanelLayout(MMDApp& app, NativeEditor& editor) {
    auto& native = *editor.app;
    const HWND window = app.MainWindow();
    RECT client{};
    GetClientRect(window, &client);
    using Layout = void(__thiscall*)(MMDAppState*);
    const auto resize = editor.binary.Function<Layout>(sizeof(void*) == 8 ? 0x1D250 : 0x43300);
    const auto sidebar = editor.binary.Function<Layout>(sizeof(void*) == 8 ? 0x1CB40 : 0x42EB0);

    const auto controls = [&] {
        std::array<RECT, panel::kExpandSelfShadowPanelButton - panel::kUndoButton + 1> rects{};
        for (int id = panel::kUndoButton; id <= panel::kExpandSelfShadowPanelButton; ++id)
            Check(GetWindowRect(GetDlgItem(window, id), &rects[id - panel::kUndoButton]),
                  "read panel geometry");
        return rects;
    };
    const auto compare = [&](bool sidebarOnly) {
        if (sidebarOnly)
            RelayoutSidebarControls(&app);
        else
            HandleWindowSize(&app);
        const auto actual = controls();
        (sidebarOnly ? sidebar : resize)(&native.state);
        const auto expected = controls();
        Check(app.SidebarWidth() == native.SidebarWidth() &&
                  EqualRect(&app.ViewportRect(), &native.ViewportRect()),
              "sidebar width and fitted viewport");
        for (std::size_t i = 0; i < actual.size(); ++i) {
            if (EqualRect(&actual[i], &expected[i]))
                continue;
            std::fprintf(stderr, "control %d at (%ld,%ld), native (%ld,%ld)\n",
                         panel::kUndoButton + static_cast<int>(i), actual[i].left, actual[i].top,
                         expected[i].left, expected[i].top);
            Check(false, "panel control bounds");
        }
    };
    for (bool camera : {false, true}) {
        for (int mask = 0; mask < (camera ? 16 : 4); ++mask) {
            for (auto* side : {&app, &native}) {
                side->CameraMode() = camera;
                side->SidebarRatio() = static_cast<float>(245 + mask * 19) / client.right;
                side->PanelExpanded(UiPanel::Camera) = mask & 1;
                side->PanelExpanded(UiPanel::Light) = (mask >> 1) & 1;
                side->PanelExpanded(UiPanel::SelfShadow) = (mask >> 2) & 1;
                side->PanelExpanded(UiPanel::Accessory) = (mask >> 3) & 1;
                side->PanelExpanded(UiPanel::Bone) = mask & 1;
                side->PanelExpanded(UiPanel::Morph) = (mask >> 1) & 1;
            }
            compare(false);
        }
    }
    for (int width : {250, 317, 475}) {
        app.SidebarWidth() = native.SidebarWidth() = width;
        compare(true);
    }

    const auto viewport = editor.binary.Function<Layout>(sizeof(void*) == 8 ? 0x1FA90 : 0xCAC0);
    // Reuse the fixture's hidden control window as the detached viewport.
    app.FloatingWindow() = native.FloatingWindow() = window;
    for (int width : {441, 616, 900}) {
        MoveWindow(window, 0, 0, width, 600, FALSE);
        LayoutViewportPanels(&app);
        const auto actual = controls();
        viewport(&native.state);
        const auto expected = controls();
        for (int id = panel::kModelEditToggle; id <= panel::kCoordAxisCheckbox; ++id) {
            const int index = id - panel::kUndoButton;
            Check(EqualRect(&actual[index], &expected[index]), "floating viewport control bounds");
        }
    }
    app.FloatingWindow() = native.FloatingWindow() = nullptr;
}

void ExerciseMessages(Fixture& fixture, NativeEditor& editor) {
    auto& app = *fixture.app;
    auto& native = *editor.app;
    const HWND window = fixture.window;
    TimelineSurface timeline(app), originalTimeline(native);
    CurveSurface curves(app), originalCurves(native);
    PlaybackPanel panelState{app, native};
    panelState.Initialize(fixture.device);
    const auto original = editor.binary.Function<WNDPROC>(sizeof(void*) == 8 ? 0xDBBF0 : 0xC3A10);
    const auto send = [&](UINT msg, WPARAM w, LPARAM l = 0) {
        const HWND sender = msg == WM_COMMAND ? reinterpret_cast<HWND>(l) : nullptr;
        app.MessageSeen() = native.MessageSeen() = 0;
        SetFocus(sender);
        const auto actual = MainWndProc(window, msg, w, l);
        const auto focus = GetFocus();
        SetFocus(sender);
        const auto expected = original(window, msg, w, l);
        Check(actual == expected && app.MessageSeen() == native.MessageSeen() &&
                  app.MessageSeen() == 1,
              "window message result");
        if (focus != GetFocus()) {
            std::fprintf(stderr, "message %u, id %u, notify %u, focus %p vs %p\n", msg, LOWORD(w),
                         HIWORD(w), focus, GetFocus());
            Check(false, "focus after message");
        }
    };

    const auto scope = GetDlgItem(window, panel::kRegisterScopeCombo);
    fixture.Add(panel::kRegisterScopeCombo, "Selected");
    fixture.Pick(panel::kRegisterScopeCombo, 0);
    const auto command = [&](int id, int notification, HWND sender) {
        app.SelectedModel()->frameRegistrationSelection = -1;
        native.SelectedModel()->frameRegistrationSelection = -1;
        send(WM_COMMAND, MAKEWPARAM(id, notification), reinterpret_cast<LPARAM>(sender));
        Check(app.state.groundGridEnabled == native.state.groundGridEnabled,
              "explicit command takes priority over combo notification");
        Check(app.SelectedModel()->frameRegistrationSelection ==
                  native.SelectedModel()->frameRegistrationSelection,
              "combo sender identity");
    };
    command(panel::kRegisterScopeCombo, CBN_SELCHANGE, scope);
    command(panel::kRegisterScopeCombo, CBN_CLOSEUP, scope);
    command(panel::kMainComboModel, CBN_SELCHANGE, scope);
    command(700, CBN_SELCHANGE, scope);
    command(panel::kCoordAxisCheckbox, CBN_SELCHANGE, scope);
    command(panel::kFrameVolumeSlider, CBN_SELCHANGE, scope);
    command(panel::kGotoFrameEdit, CBN_SELCHANGE, scope);
    command(MDS_CMD_TOGGLE_COORDINATE_AXIS, CBN_SELCHANGE, scope);
    command(MDS_CMD_TOGGLE_COORDINATE_AXIS, 1, nullptr);
    command(700, 1, nullptr);
    command(700, CBN_SELCHANGE, GetDlgItem(window, panel::kCurrentFrameEdit));
    app.EnglishNameDialog() = window;
    editor.SetEnglishNameDialog(window);
    command(panel::kMainComboModel, CBN_SELCHANGE, GetDlgItem(window, panel::kMainComboModel));
    app.EnglishNameDialog() = nullptr;
    editor.SetEnglishNameDialog(nullptr);
    Check(AppendMenuA(panelState.menu, MF_STRING, MDS_CMD_TOGGLE_LOW_POWER, "Low power"),
          "power menu");
    for (int id : {MDS_CMD_TOGGLE_LOW_POWER, panel::kFrameVolumeCheckbox}) {
        const auto before = GetMenuState(panelState.menu, MDS_CMD_TOGGLE_LOW_POWER, MF_BYCOMMAND);
        MainWndProc(window, WM_COMMAND, id, 0);
        const auto after = GetMenuState(panelState.menu, MDS_CMD_TOGGLE_LOW_POWER, MF_BYCOMMAND);
        CheckMenuItem(panelState.menu, MDS_CMD_TOGGLE_LOW_POWER, before & MF_CHECKED);
        original(window, WM_COMMAND, id, 0);
        Check(after == GetMenuState(panelState.menu, MDS_CMD_TOGGLE_LOW_POWER, MF_BYCOMMAND) &&
                  app.FrameVolumeControlEnabled() == native.FrameVolumeControlEnabled(),
              "low power menu and viewport checkbox");
    }
    send(WM_ERASEBKGND, 0);
    for (int i = 0; i < 11; ++i) {
        const auto brush = GetSysColorBrush(i);
        app.SetUiBrush(i, brush);
        native.SetUiBrush(i, brush);
    }
    for (int id : {panel::kFovSlider, panel::kFrameVolumeSlider, panel::kLightColorSliderR,
                   panel::kLightColorSliderG, panel::kLightColorSliderB, panel::kLightDirSliderX,
                   panel::kLightDirSliderY, panel::kLightDirSliderZ, panel::kMorphSlider0,
                   panel::kMorphSlider1, panel::kMorphSlider2, panel::kMorphSlider3,
                   panel::kSelfShadowRangeSlider, panel::kFovEdit, panel::kMorphEdit0})
        send(WM_CTLCOLORSTATIC, reinterpret_cast<WPARAM>(app.PanelDC()),
             reinterpret_cast<LPARAM>(GetDlgItem(window, id)));
    send(WM_TIMER, 102);
    app.AutoRepeatCount() = native.AutoRepeatCount() = 3;
    send(WM_TIMER, 101);
    Check(app.AutoRepeatCount() == native.AutoRepeatCount(), "repeat timer cutoff");

    const int registerMorphs[] = {panel::kRegisterMorphButton0, panel::kRegisterMorphButton1,
                                  panel::kRegisterMorphButton2, panel::kRegisterMorphButton3};
    for (int lane = 0; lane < 4; ++lane) {
        for (auto* side : {&app, &native}) {
            side->CurrentFrame() = 1 + lane;
            auto& model = *side->SelectedModel();
            for (int i = 0; i < 4; ++i)
                model.selectedMorphs[i] = i == lane ? 1 : 2;
            model.morphs[1].value = 0.125f * (lane + 1);
        }
        send(WM_COMMAND, registerMorphs[lane]);
        const auto& a = *app.SelectedModel();
        const auto& b = *native.SelectedModel();
        const auto index = a.morphKeys[1].next;
        Check(index != 0 && index == b.morphKeys[1].next &&
                  a.morphKeys[2].next == b.morphKeys[2].next &&
                  app.LastRegisteredFrame() == native.LastRegisteredFrame(),
              "morph registration row");
    }
    for (int id : {panel::kFirstFrameButton, panel::kLastFrameButton, panel::kGoToFrameButton}) {
        SetDlgItemTextA(window, panel::kGotoFrameEdit, "7");
        send(WM_COMMAND, id);
        Check(app.CurrentFrame() == native.CurrentFrame(), "frame navigation command");
    }

    for (auto* side : {&app, &native}) {
        side->SidebarWidth() = 250;
        side->state.timelineStartFrame = 10;
        side->state.timelineScrollNPos = 10;
        side->state.scrollNPos = 1;
        side->SelectedModel()->boneListPos = 1;
        side->SelectedModel()->selectedBone = 1;
        side->SelectedModel()->boneSelection[1] = 1;
    }
    for (const auto point : {MAKELPARAM(140, 170), MAKELPARAM(-5, -2), MAKELPARAM(400, 200)}) {
        send(WM_MOUSEMOVE, 0, point);
        Check(app.MouseX() == native.MouseX() && app.MouseY() == native.MouseY(),
              "mouse coordinates");
    }
    send(WM_HSCROLL, MAKEWPARAM(SB_THUMBTRACK, 13),
         reinterpret_cast<LPARAM>(GetDlgItem(window, panel::kTimelineHScroll)));
    Check(app.state.timelineStartFrame == native.state.timelineStartFrame, "horizontal thumb");
    send(WM_VSCROLL, MAKEWPARAM(SB_THUMBTRACK, 3),
         reinterpret_cast<LPARAM>(GetDlgItem(window, panel::kTimelineVScroll)));
    Check(app.SelectedModel()->boneListPos == native.SelectedModel()->boneListPos,
          "vertical thumb");
    for (int delta : {-WHEEL_DELTA, WHEEL_DELTA}) {
        app.MouseX() = native.MouseX() = 20;
        send(WM_MOUSEWHEEL, MAKEWPARAM(0, delta));
        Check(app.SelectedModel()->boneListPos == native.SelectedModel()->boneListPos,
              "timeline wheel");
        app.MouseX() = native.MouseX() = 360;
        send(WM_MOUSEWHEEL, MAKEWPARAM(0, delta));
        Check(app.CameraDistance() == native.CameraDistance(), "viewport wheel");
    }

    const auto separate = editor.binary.Function<WNDPROC>(sizeof(void*) == 8 ? 0xA48A0 : 0x66A10);
    const HWND floating = CreateWindowExA(0, "STATIC", "", WS_POPUP, 0, 0, 400, 300, window,
                                          nullptr, GetModuleHandleW(nullptr), nullptr);
    Check(floating != nullptr, "viewport window");
    const auto viewportCommand = [&](bool detached, int id) {
        if (!detached) {
            send(WM_COMMAND, id);
            return;
        }
        app.MessageSeen() = native.MessageSeen() = 0;
        const auto result = MicWndProc(floating, WM_COMMAND, id, 0);
        const auto expected = separate(floating, WM_COMMAND, id, 0);
        Check(result == expected && app.MessageSeen() == native.MessageSeen(),
              "viewport command result");
    };
    for (bool detached : {false, true}) {
        app.FloatingWindow() = native.FloatingWindow() = detached ? floating : nullptr;
        for (int axis = 0; axis < 3; ++axis) {
            for (auto* side : {&app, &native})
                side->SelectedModel()->boneTable[1].trans[axis] = 10.0f;
            viewportCommand(detached, panel::kResetPositionXButton + axis);
            Check(app.SelectedModel()->boneTable[1].trans[axis] == 0.0f &&
                      native.SelectedModel()->boneTable[1].trans[axis] == 0.0f,
                  "viewport position reset");
            for (auto* side : {&app, &native}) {
                side->BoneRotationEditDegreesX() = 39.11f;
                side->BoneRotationEditDegreesY() = 12.34567f;
                side->BoneRotationEditDegreesZ() = -98.76543f;
            }
            viewportCommand(detached, panel::kResetRotationXButton + axis);
            const auto& a = *app.SelectedModel();
            const auto& b = *native.SelectedModel();
            Check(!std::memcmp(a.boneTable[1].rotQuat, b.boneTable[1].rotQuat, sizeof(float) * 4),
                  "viewport rotation quaternion");
            Check(a.bonePhysicsState[1] == b.bonePhysicsState[1] &&
                      a.UndoCursor() == b.UndoCursor(),
                  "viewport rotation history");
        }
    }
    for (bool detached : {false, true}) {
        for (auto* side : {&app, &native}) {
            side->FloatingWindow() = detached ? floating : nullptr;
            side->CameraMode() = 1;
            side->CameraDistance() = -12.0f;
            side->ClearGlobalTimelineTrackSelection();
        }
        viewportCommand(detached, panel::kCameraDistanceButton);
        Check(app.CameraDistance() == native.CameraDistance() &&
                  app.GlobalTrackSelected(GlobalTimelineTrack::Camera) ==
                      native.GlobalTrackSelected(GlobalTimelineTrack::Camera),
              "viewport camera selection");
    }
    app.FloatingWindow() = native.FloatingWindow() = nullptr;
    DestroyWindow(floating);

    const struct {
        UiPanel panel;
        int expand;
        int collapse;
    } groups[] = {
        {UiPanel::Camera, panel::kExpandCameraPanelButton, panel::kCollapseCameraPanelButton},
        {UiPanel::Light, panel::kExpandLightPanelButton, panel::kCollapseLightPanelButton},
        {UiPanel::Accessory, panel::kExpandAccessoryPanelButton,
         panel::kCollapseAccessoryPanelButton},
        {UiPanel::SelfShadow, panel::kExpandSelfShadowPanelButton,
         panel::kCollapseSelfShadowPanelButton},
        {UiPanel::Bone, panel::kExpandBonePanelButton, panel::kCollapseBonePanelButton},
        {UiPanel::Morph, panel::kExpandMorphPanelButton, panel::kCollapseMorphPanelButton},
    };
    for (const auto& group : groups) {
        app.CameraMode() = native.CameraMode() =
            group.panel != UiPanel::Bone && group.panel != UiPanel::Morph;
        for (int id : {group.expand, group.collapse}) {
            send(WM_COMMAND, id);
            Check(app.PanelExpanded(group.panel) == (id == group.expand) &&
                      app.PanelExpanded(group.panel) == native.PanelExpanded(group.panel),
                  "panel expansion");
        }
    }
    CompareControlDrawing(fixture, editor, original);
    CompareMenuCommands(app, native, panelState.menu, original);
    ComparePanelLayout(app, editor);
    CompareBoneReadouts(app, editor);
    CompareWindowSettings(fixture, editor, original);
}

void ExerciseTransitions(Fixture& fixture, NativeEditor& editor,
                         const std::filesystem::path& path) {
    auto& app = *fixture.app;
    auto& native = *editor.app;
    const HWND window = fixture.window;
    TimelineSurface timeline(app), originalTimeline(native);
    CurveSurface curves(app), originalCurves(native);
    PlaybackPanel panelState{app, native};
    panelState.Initialize(fixture.device);
    const auto menu = panelState.menu;
    const auto originalWindow =
        editor.binary.Function<WNDPROC>(sizeof(void*) == 8 ? 0xDBBF0 : 0xC3A10);
    constexpr int commands[] = {
        MDS_CMD_PASTE_AT_DIFFERENT_FRAME,
        MDS_CMD_SELECT_ALL_BONE_FRAMES,
        MDS_CMD_LOAD_POSE,
        MDS_CMD_MULTIPLY_BONE_FRAMES,
        MDS_CMD_DELETE_EYE_FRAMES,
        MDS_CMD_SELECT_PHYSICS_BONES,
        MDS_CMD_SELECT_ALL_CAMERA_FRAMES,
        MDS_CMD_MULTIPLY_CAMERA_FRAMES,
    };
    for (int id : commands) {
        if (id != MDS_CMD_PASTE_AT_DIFFERENT_FRAME)
            Check(AppendMenuA(menu, MF_STRING, id, "Command"), "add edit command");
    }
    const auto menuState = [&] {
        std::array<UINT, std::size(commands)> state{};
        for (std::size_t i = 0; i < state.size(); ++i)
            state[i] = GetMenuState(menu, commands[i], MF_BYCOMMAND);
        return state;
    };
    fixture.LoadModelFile(path, 1, 1);
    OriginalModelScene second(editor.binary, fixture, path, 1, true);
    native.ModelSlot(1) = second.model.get();
    SendDlgItemMessageA(window, panel::kMainComboModel, CB_RESETCONTENT, 0, 0);
    for (const char* name : {"Camera", "A", "B"})
        fixture.Add(panel::kMainComboModel, name);
    fixture.Pick(panel::kMainComboModel, 1);
    for (const char* name : {"X", "Y", "Z", "Rotation", "All"})
        fixture.Add(panel::kInterpCurveCombo, name);
    fixture.Pick(panel::kInterpCurveCombo, 3);
    for (auto* side : {&app, &native}) {
        side->SetSelectedModelSlot(0);
        side->CameraMode() = 0;
        side->state.mainModelComboSelection = 1;
        side->CurrentFrame() = 7;
        side->state.lastRegisteredFrame = 48;
        side->PlaybackPhysicsMode() = 0;
        side->PlaybackStartsAtCurrentFrame() = 0;
        for (int slot : {0, 1}) {
            auto& model = *side->ModelSlot(slot);
            model.comboSelIndex = slot + 1;
            model.UndoCursor() = model.LatestUndoCursor() = mdl::kUndoHistoryDepth - 1;
            model.selectedBone = 1;
            model.boneSelection[1] = 1;
        }
    }
    const auto controls = [&] {
        std::array<bool, 300> enabled{};
        for (int i = 0; i < 300; ++i)
            enabled[i] = IsWindowEnabled(GetDlgItem(window, 400 + i)) != FALSE;
        return enabled;
    };
    int steps = 0;
    const auto command = [&](int id, HWND ctrl = nullptr) {
        ++steps;
        const auto before = controls();
        const auto menuBefore = menuState();
        const auto message = MAKEWPARAM(id, ctrl ? CBN_SELCHANGE : BN_CLICKED);
        MainWndProc(window, WM_COMMAND, message, reinterpret_cast<LPARAM>(ctrl));
        const auto actual = controls();
        const auto afterMenu = menuState();
        for (int i = 0; i < 300; ++i)
            if (actual[i] != before[i])
                EnableWindow(GetDlgItem(window, 400 + i), before[i]);
        for (std::size_t i = 0; i < menuBefore.size(); ++i)
            EnableMenuItem(menu, commands[i], menuBefore[i]);
        originalWindow(window, WM_COMMAND, message, reinterpret_cast<LPARAM>(ctrl));
        const auto expected = controls();
        for (int i = 0; i < 300; ++i) {
            if (actual[i] != expected[i]) {
                std::fprintf(stderr, "step %d command %d control %d\n", steps, id, 400 + i);
                Check(false, "editor control availability");
            }
        }
        Check(afterMenu == menuState(), "edit menu availability");
        Check(!std::memcmp(app.state.playbackEnabledSnapshot, native.state.playbackEnabledSnapshot,
                           sizeof app.state.playbackEnabledSnapshot),
              "playback controls snapshot");
        Check(app.PlaybackActive() == native.PlaybackActive() &&
                  app.PlaybackCursorSeconds() == native.PlaybackCursorSeconds() &&
                  app.PlaybackStartSeconds() == native.PlaybackStartSeconds() &&
                  app.PlaybackEndSeconds() == native.PlaybackEndSeconds() &&
                  app.SavedPlaybackPhysicsMode() == native.SavedPlaybackPhysicsMode() &&
                  app.PlaybackFrameChanged() == native.PlaybackFrameChanged() &&
                  app.PlaybackPhysicsMode() == native.PlaybackPhysicsMode() &&
                  app.PhysicsResetPending() == native.PhysicsResetPending() &&
                  app.CurrentFrame() == native.CurrentFrame(),
              "playback state");
        Check(app.CameraMode() == native.CameraMode() && app.EditMode() == native.EditMode() &&
                  app.SelectedModelSlot() == native.SelectedModelSlot(),
              "edit target");
        for (int slot : {0, 1}) {
            auto& left = *app.ModelSlot(slot);
            auto& right = *native.ModelSlot(slot);
            Check(left.UndoCursor() == right.UndoCursor() &&
                      left.LatestUndoCursor() == right.LatestUndoCursor() &&
                      left.undoDirty == right.undoDirty && left.redoDirty == right.redoDirty,
                  "model undo history");
            Check(!std::memcmp(left.bonePhysicsState, right.bonePhysicsState, left.boneCount) &&
                      !std::memcmp(left.boneTable[1].trans, right.boneTable[1].trans,
                                   3 * sizeof(float)),
                  "model pose and pending edits");
        }
    };
    SetDlgItemTextA(window, panel::kPlayStartFrameEdit, "4");
    SetDlgItemTextA(window, panel::kPlayStopFrameEdit, "0");
    EnableWindow(GetDlgItem(window, panel::kBoneReversePasteButton), FALSE);
    EnableWindow(GetDlgItem(window, panel::kPasteButton), FALSE);
    EnableWindow(GetDlgItem(window, panel::kRedoButton), FALSE);
    for (bool followCursor : {false, true}) {
        for (auto* side : {&app, &native}) {
            side->state.playbackAlwaysOnOffMode = followCursor;
            side->state.playbackReturnsToStartFrame = followCursor;
            side->PlaybackStartsAtCurrentFrame() = followCursor;
            for (int slot : {0, 1}) {
                auto& model = *side->ModelSlot(slot);
                model.boneTable[1].trans[0] = 13.0f + slot;
                model.bonePhysicsState[1] = 1;
            }
        }
        command(panel::kPlayButton);
        app.PlaybackCursorSeconds() = native.PlaybackCursorSeconds() = 0.5f;
        command(panel::kPlayButton);
    }
    const auto select = [&](int index) {
        fixture.Pick(panel::kMainComboModel, index);
        command(panel::kMainComboModel, GetDlgItem(window, panel::kMainComboModel));
        Check(index ? app.SelectedModelSlot() == index - 1 : app.CameraMode() != 0,
              "edit target selection");
    };
    select(2);
    select(1);
    command(panel::kUndoButton);
    select(2);
    select(1);
    command(panel::kRedoButton);
    select(2);
    app.ClipboardCounts().bones = native.state.reservedClipboardCounts.bones = 1;
    for (auto* side : {&app, &native}) {
        side->SelectedModel()->bonePhysicsState[1] = 1;
        side->SelectedModel()->boneTable[1].trans[0] = 27.0f;
    }
    command(panel::kPlayButton);
    app.PlaybackCursorSeconds() = native.PlaybackCursorSeconds() = 0.8f;
    command(panel::kPlayButton);
    command(panel::kUndoButton);
    select(1);
    select(2);
    command(panel::kRedoButton);
    select(0);
    for (int count : {0, 1}) {
        app.ClipboardCounts().accessories = native.state.reservedClipboardCounts.accessories =
            count;
        command(panel::kPlayButton);
        command(panel::kPlayButton);
    }
    select(1);
    app.ClipboardCounts().bones = native.state.reservedClipboardCounts.bones = 0;
    app.ClipboardCounts().accessories = native.state.reservedClipboardCounts.accessories = 0;
    native.ModelSlot(1) = nullptr;
    std::printf("%d playback and edit transitions match MMD\n", steps);
}

void ExerciseViewportHistory(MMDApp& app, NativeEditor& editor) {
    auto& port = *app.SelectedModel();
    auto& native = *editor.app->SelectedModel();
    for (auto* model : {&port, &native}) {
        model->UndoCursor() = model->LatestUndoCursor() = mdl::kUndoHistoryDepth - 1;
        model->selectedBone = 1;
        std::fill_n(model->boneSelection, model->boneCount, 0);
        for (int index : {1, 3, 4}) {
            model->boneSelection[index] = 1;
            model->bonePhysicsState[index] = index & 1;
            auto& bone = model->boneTable[index];
            bone.trans[0] = index * 1.5f;
            bone.trans[2] = index * -.25f;
            bone.rotQuat[1] = .6f;
            bone.rotQuat[3] = .8f;
        }
    }
    app.ViewportInputActive() = 1;
    app.EditMode() = ViewportEditMode::Rotate;
    app.ViewportRect() = {100, 20, 900, 700};
    app.ViewportToolCenterX() = 320;
    app.ViewportToolCenterY() = 240;
    app.MouseX() = 360;
    app.MouseY() = 240;
    app.LeftMouseButtonState() = 1;
    ConsumeFrameInput(&app);
    Check(app.InteractionDragMode() == ViewportDragMode::ViewAxisRotateZ &&
              app.ViewportToolDragOriginX() == 320 && app.ViewportToolDragOriginY() == 240,
          "rotation ring captures the projected bone center");

    using Snapshot = void(__thiscall*)(MMDAppState*);
    editor.binary.Function<Snapshot>(sizeof(void*) == 8 ? 0x26FD0 : 0x2D6E0)(&editor.app->state);
    Compare(app, *editor.app);
    const auto& undo = port.undoRings[0].slots[port.UndoCursor()];
    const auto& expected = native.undoRings[0].slots[native.UndoCursor()];
    Check(undo.operation == mdl::UndoOperation::BonePose && undo.recordCount == 3,
          "one viewport snapshot includes all selected bones");
    for (int i = 0; i < undo.recordCount; ++i) {
        const auto& a = undo.bonePose[i];
        const auto& b = expected.bonePose[i];
        Check(a.boneIndex == b.boneIndex && a.poseEdited == b.poseEdited &&
                  !std::memcmp(a.position, b.position, sizeof a.position) &&
                  !std::memcmp(a.rotation, b.rotation, sizeof a.rotation),
              "native pose order, edit flag and pre-drag transform");
    }

    // Supply the same edited poses to the two history implementations.
    for (auto* model : {&port, &native}) {
        for (int index : {1, 3, 4}) {
            auto& bone = model->boneTable[index];
            bone.trans[0] += index;
            bone.rotQuat[1] = -.6f;
            model->bonePhysicsState[index] = 1;
        }
    }
    app.LeftMouseButtonState() = 2;
    ConsumeFrameInput(&app);
    for (int id : {panel::kUndoButton, panel::kRedoButton}) {
        CommandDispatch(nullptr, id);
        editor.Dispatch(id);
        Compare(app, *editor.app);
        for (int index : {1, 3, 4}) {
            const auto& a = port.boneTable[index];
            const auto& b = native.boneTable[index];
            Check(port.bonePhysicsState[index] == native.bonePhysicsState[index] &&
                      !std::memcmp(a.trans, b.trans, sizeof a.trans) &&
                      !std::memcmp(a.rotQuat, b.rotQuat, sizeof a.rotQuat),
                  "native viewport undo and redo");
        }
    }
}

void ExerciseFrameMenu(Fixture& fixture, NativeEditor& editor) {
    auto& app = *fixture.app;
    auto& native = *editor.app;
    for (const char* name : {"X", "Y", "Z", "Rotation", "Distance", "View angle", "All"})
        fixture.Add(panel::kInterpCurveCombo, name);
    constexpr int last = mdl::kTimelineKeyCapacity - 1;
    const auto seed = [](auto* keys) {
        keys[0].selected = 0;
        keys[0].next = last;
        keys[1] = {};
        keys[1].selected = 1;
        keys[last] = keys[0];
        keys[last].frame = 9;
        keys[last].next = 0;
        keys[last].previous = 0;
    };
    for (auto* side : {&app, &native}) {
        side->SceneModified() = 0;
        side->CurrentFrame() = 0;
        seed(side->CameraKeys());
        seed(side->LightKeys());
        seed(side->ShadowKeys());
        seed(side->GravityKeys());
        for (int slot = 0; slot < mdl::kAccessorySlotCount; ++slot)
            seed(side->AccessoryKeys(slot));
    }
    const auto compareTrack = [](const auto* a, const auto* b) {
        for (int index : {0, 1, last}) {
            Check(a[index].frame == b[index].frame && a[index].selected == b[index].selected &&
                      a[index].previous == b[index].previous && a[index].next == b[index].next,
                  "global track selection and links");
        }
    };
    const auto command = [&](int id) {
        app.state.curveHandlesVisible = native.state.curveHandlesVisible = 0x7f;
        CommandDispatch(nullptr, id);
        editor.Dispatch(id);
        Compare(app, native);
        if (app.state.curveHandlesVisible != native.state.curveHandlesVisible)
            std::fprintf(stderr, "command %d interpolation handles %d vs %d\n", id,
                         app.state.curveHandlesVisible, native.state.curveHandlesVisible);
        Check(app.state.curveHandlesVisible == native.state.curveHandlesVisible,
              "interpolation panel refresh");
        compareTrack(app.CameraKeys(), native.CameraKeys());
        compareTrack(app.LightKeys(), native.LightKeys());
        compareTrack(app.ShadowKeys(), native.ShadowKeys());
        compareTrack(app.GravityKeys(), native.GravityKeys());
        for (int slot = 0; slot < mdl::kAccessorySlotCount; ++slot)
            compareTrack(app.AccessoryKeys(slot), native.AccessoryKeys(slot));
    };

    fixture.Pick(panel::kInterpCurveCombo, CB_ERR);
    command(MDS_CMD_SELECT_ALL_CAMERA_FRAMES);
    fixture.Pick(panel::kInterpCurveCombo, 3);
    for (int id : {MDS_CMD_SELECT_ALL_CAMERA_FRAMES, MDS_CMD_SELECT_ALL_LIGHT_FRAMES,
                   MDS_CMD_SELECT_ALL_SELF_SHADOW_FRAMES, MDS_CMD_SELECT_ALL_GRAVITY_FRAMES,
                   MDS_CMD_SELECT_ALL_ACCESSORY_FRAMES}) {
        for (auto* side : {&app, &native})
            std::memset(side->state.letterKeyState, 0, sizeof side->state.letterKeyState);
        command(id);
        Check(!std::memcmp(app.state.letterKeyState, native.state.letterKeyState,
                           sizeof app.state.letterKeyState),
              "select-all shortcut state");
    }
    Check(app.AccessoryKeys(254)[0].selected && !app.AccessoryKeys(254)[1].selected &&
              app.AccessoryKeys(254)[last].selected && !app.SceneModified(),
          "select all includes unused accessory tables and skips holes");

    constexpr int combo = panel::kRegisterScopeCombo;
    SendDlgItemMessageA(fixture.window, combo, CB_RESETCONTENT, 0, 0);
    for (const char* name : {"Camera", "Light", "Shadow", "Gravity", "First", "Second"})
        fixture.Add(combo, name);
    SetDlgItemTextA(fixture.window, panel::kRangeStartEdit, "9");
    SetDlgItemTextA(fixture.window, panel::kRangeStopEdit, "9");
    for (int scope = 0; scope < 4; ++scope) {
        fixture.Pick(combo, scope);
        command(panel::kSelectRangeButton);
    }
    app.AccessorySlot(17) = new mdl::AccessoryRecord{};
    native.AccessorySlot(17) = app.AccessorySlot(17);
    app.AccessorySlot(17)->order = 1;
    fixture.Pick(combo, 5);
    command(panel::kSelectRangeButton);
    delete app.AccessorySlot(17);
    app.AccessorySlot(17) = native.AccessorySlot(17) = nullptr;
    Check(!app.AccessoryKeys(17)[0].selected && app.AccessoryKeys(17)[last].selected &&
              app.AccessoryKeys(1)[0].selected,
          "accessory range uses display order");
    command(panel::kDeleteFramesButton);
    Check(app.SceneModified() && !app.AccessoryKeys(17)[last].frame && !app.CameraKeys()[0].next,
          "delete marked frames");
}

void ExerciseOutsideParent(Fixture& fixture, NativeEditor& editor) {
    auto& app = *fixture.app;
    auto& native = *editor.app;
    const auto dialog = CreateWindowA("STATIC", "", WS_CHILD, 0, 0, 1, 1, fixture.window,
                                      nullptr, nullptr, nullptr);
    Check(dialog != nullptr, "outside parent window");
    const auto child = [&](int id, const char* type, DWORD style = 0) {
        Check(CreateWindowA(type, "", WS_CHILD | style, 0, 0, 1, 1, dialog,
                            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr) !=
                  nullptr,
              "outside parent control");
    };
    for (int id : {panel::kBoneNameCombo, panel::kMorphNameCombo, panel::kGroupNameCombo})
        child(id, "COMBOBOX", CBS_DROPDOWNLIST);
    for (int id = 688; id <= 693; ++id)
        child(id, "STATIC");
    child(630, "BUTTON");
    auto& model = *app.ModelSlot(0);
    auto& reference = *native.ModelSlot(0);
    Check(model.boneOrderCount > 1, "outside parent source bone");
    const int index = model.boneOrderTable[1].boneIndex;
    for (auto* side : {&app, &native}) {
        side->CameraMode() = 0;
        side->SetSelectedModelSlot(0);
        side->CurrentFrame() = 37;
        auto& source = *side->SelectedModel();
        source.selectedBone = index;
        auto& bone = source.boneTable[index];
        auto& target = source.boneTable[1];
        D3DXMATRIX transform;
        D3DXMatrixRotationZ(&transform, .34f);
        transform._41 = 1.75f;
        d3dx::StoreMatrix(bone.matInit, transform);
        D3DXMatrixRotationX(&transform, -.72f);
        transform._42 = 2.125f;
        d3dx::StoreMatrix(target.matInit, transform);
        D3DXMatrixRotationY(&transform, .41f);
        transform._43 = -3.5f;
        d3dx::StoreMatrix(target.matExtra, transform);
    }
    auto bindings = mdl::CopyBoneBindings(reference.boneOrderTable, reference.boneOrderCount);
    native.state.reservedSelectNavRecords = bindings.data();
    OutsideParentDialog port(app);
    port.Initialize(dialog);
    const auto readouts = [dialog]() {
        std::array<std::string, 6> result;
        for (unsigned i = 0; i < result.size(); ++i) {
            char text[64]{};
            GetDlgItemTextA(dialog, 688 + i, text, sizeof text);
            result[i] = text;
        }
        return result;
    };
    for (int row : {0, 1, 2}) {
        SendDlgItemMessageA(dialog, panel::kMorphNameCombo, CB_SETCURSEL, row, 0);
        port.Command(panel::kMorphNameCombo, CBN_SELCHANGE);
        if (row == 2) {
            SendDlgItemMessageA(dialog, panel::kGroupNameCombo, CB_SETCURSEL, 1, 0);
            port.Command(panel::kGroupNameCombo, CBN_SELCHANGE);
        }
        Check(port.CurrentBinding() && port.CurrentBinding()->boneIndex == index,
              "outside parent source selection");
        bindings[1] = *port.CurrentBinding();
        const auto preview = readouts();
        for (int i = 0; i < 6; ++i)
            SetDlgItemTextA(dialog, 688 + i, "");
        using Preview = void(__thiscall*)(MMDAppState*, HWND);
        editor.binary.Function<Preview>(sizeof(void*) == 8 ? 0x9B3E0 : 0x250C0)(&native.state,
                                                                                dialog);
        Check(preview == readouts(), "outside parent preview differs from MMD");
    }
    port.Command(630, BN_CLICKED);
#if defined(_M_X64)
    editor.binary.Function<void (*)(HWND)>(0x9BD90)(dialog);
#else
    editor.binary.Function<void(__thiscall*)(MMDAppState*, HWND)>(0x3D610)(&native.state, dialog);
#endif
    const auto& a = model.boneTable[index];
    const auto& b = reference.boneTable[index];
    Check(!std::memcmp(a.trans, b.trans, sizeof a.trans) &&
              !std::memcmp(a.rotQuat, b.rotQuat, sizeof a.rotQuat),
          "outside parent translation and quaternion differ from MMD");
    port.Command(632, BN_CLICKED);
#if defined(_M_X64)
    editor.binary.Function<void (*)()>(0x9BA80)();
#else
    editor.binary.Function<void(__thiscall*)(MMDAppState*)>(0x256C0)(&native.state);
#endif
    const auto& actual = model.displayKeys[mdl::FindKeyAtOrAfter(model.displayKeys, 37, 0)];
    const auto& expected =
        reference.displayKeys[mdl::FindKeyAtOrAfter(reference.displayKeys, 37, 0)];
    Check(actual.frame == 37 && expected.frame == actual.frame &&
              actual.visible == expected.visible &&
              !std::memcmp(mdl::SelectorStates(actual), mdl::SelectorStates(expected),
                           model.boneOrderCount * sizeof(mdl::BoneReference)) &&
              !std::memcmp(mdl::IkStates(actual), mdl::IkStates(expected), model.ikChainCount),
          "outside parent registration differs from MMD");
    native.state.reservedSelectNavRecords = nullptr;
    DestroyWindow(dialog);
}

void CompareGlobalEdits(MMDApp& app, MMDApp& native) {
    Compare(app, native);
    const auto compareKeys = [](const auto* keys, const auto* reference, const char* track) {
        for (int i = 0; i < mdl::kTimelineKeyCapacity; ++i) {
            if (std::memcmp(&keys[i], &reference[i], sizeof keys[i])) {
                std::fprintf(stderr, "%s slot %d frame %u\n", track, i, keys[i].frame);
                Check(false, "global key contents");
            }
        }
    };
    compareKeys(app.CameraKeys(), native.CameraKeys(), "camera");
    compareKeys(app.LightKeys(), native.LightKeys(), "light");
    compareKeys(app.ShadowKeys(), native.ShadowKeys(), "self-shadow");
    compareKeys(app.GravityKeys(), native.GravityKeys(), "gravity");
    Check(!std::memcmp(app.state.globalTrackSelected, native.state.globalTrackSelected,
                       sizeof app.state.globalTrackSelected), "active global tracks");
    const auto equalVector = [](const float* a, const float* b) {
        return !std::memcmp(a, b, 3 * sizeof(float));
    };
    Check(equalVector(app.CameraPosition(), native.CameraPosition()) &&
              equalVector(app.CameraRotation(), native.CameraRotation()) &&
              app.CameraDistance() == native.CameraDistance() &&
              app.CameraParentModel() == native.CameraParentModel() &&
              app.CameraParentBone() == native.CameraParentBone() &&
              app.CameraFov() == native.CameraFov() &&
              app.CameraPerspective() == native.CameraPerspective(), "live camera");
    Check(equalVector(app.LightDirection(), native.state.reservedLightDirection) &&
              equalVector(app.LightColor(), native.state.reservedLightColor), "live light");
    Check(app.SelfShadowMode() == native.SelfShadowMode() &&
              app.ShadowDistance() == native.ShadowDistance(), "live self-shadow");
    Check(equalVector(app.GravityDirection(), native.GravityDirection()) &&
              app.GravityMagnitude() == native.GravityMagnitude() &&
              app.GravityNoise() == native.GravityNoise() &&
              app.GravityNoiseEnabled() == native.GravityNoiseEnabled(), "live gravity");
}

void ExerciseGlobalEdits(Fixture& fixture, NativeEditor& editor) {
    auto& app = *fixture.app;
    auto& native = *editor.app;
    auto command = [&](int id) {
        std::fprintf(stderr, "global command %d frame %d\n", id, app.CurrentFrame());
        CommandDispatch(nullptr, id);
        editor.Dispatch(id);
        if (app.CameraMode())
            CompareGlobalEdits(app, native);
        else
            Compare(app, native);
    };
    // Leave a real model edit in the history while editing the camera timeline.
    Seed(*app.SelectedModel());
    Seed(*native.SelectedModel());
    command(panel::kCopyFramesButton);
    app.CurrentFrame() = native.CurrentFrame() = 10;
    command(panel::kPasteButton);
    for (auto* side : {&app, &native}) {
        side->CameraMode() = 1;
        side->Renderer()->standardEffectAvailable = 1;
    }
    auto registerAll = [&](int frame, int value) {
        for (auto* side : {&app, &native}) {
            side->CurrentFrame() = frame;
            side->CameraDistance() = -31.0f - value;
            side->CameraPositionX() = 2.5f * value;
            side->CameraRotation()[2] = 0.125f * value;
            side->CameraFov() = 30.75f + value;
            side->CameraPerspective() = value % 2;
            side->CameraParentModel() = -1;
            side->CameraParentBone() = value;
            side->SelfShadowMode() = 1 + value % 2;
            side->GravityMagnitude() = 9.0f + value;
            side->GravityX() = 0.125f * value;
            side->GravityNoise() = 13 + value;
            side->GravityNoiseEnabled() = value % 2;
        }
        app.LightColor()[0] = value * 0.125f;
        app.LightDirection()[2] = -value * 0.125f;
        std::memcpy(native.state.reservedLightColor, app.LightColor(), 3 * sizeof(float));
        std::memcpy(native.state.reservedLightDirection, app.LightDirection(), 3 * sizeof(float));
        command(panel::kRegisterCameraButton);
        command(panel::kRegisterLightButton);
        SetDlgItemTextA(fixture.window, panel::kSelfShadowRangeEdit, value % 2 ? "0.4" : "4210");
        command(panel::kRegisterSelfShadowButton);
        GravitySettingDlgProc(fixture.window, WM_COMMAND, IDOK, 0);
        editor.RegisterGravity();
        CompareGlobalEdits(app, native);
    };
    registerAll(0, 1);
    registerAll(24, 2);
    registerAll(12, 3);
    app.CameraKeys()[2].interpolation[3][5] = native.CameraKeys()[2].interpolation[3][5] = 77;
    CheckDlgButton(fixture.window, panel::kAutoInterpolationCheckbox, BST_UNCHECKED);
    registerAll(12, 4);
    Check(app.CameraKeys()[2].interpolation[3][5] == 77, "overwrite preserves camera curves");
    CheckDlgButton(fixture.window, panel::kAutoInterpolationCheckbox, BST_CHECKED);
    registerAll(12, 5);
    Check(app.CameraKeys()[2].interpolation[3][5] != 77, "auto interpolation resets curves");
    for (auto* side : {&app, &native}) {
        side->CameraKeys()[2].interpolation[3][5] = 79;
        side->CameraKeys()[1].selected = side->CameraKeys()[2].selected = 1;
        side->LightKeys()[2].selected = side->ShadowKeys()[1].selected = 1;
        side->GravityKeys()[2].selected = 1;
    }
    command(panel::kCopyFramesButton);
    app.CurrentFrame() = native.CurrentFrame() = 24;
    command(panel::kPasteButton);
    app.SceneModified() = native.SceneModified() = 0;
    command(panel::kUndoButton);
    command(panel::kRedoButton);
    command(panel::kDeleteFramesButton);
    command(panel::kPasteButton);
    for (auto* side : {&app, &native}) {
        side->CurrentFrame() = 0;
        side->CameraKeys()[0].selected = side->LightKeys()[0].selected = 1;
        side->ShadowKeys()[0].selected = side->GravityKeys()[0].selected = 1;
    }
    command(panel::kDeleteFramesButton);
    command(panel::kPasteButton);
    app.CameraMode() = native.CameraMode() = 0;
    command(panel::kUndoButton);
    command(panel::kRedoButton);
    app.ReleaseClipboardBuffers();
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
    ExerciseFrameMenu(fixture, editor);
    ExerciseOutsideParent(fixture, editor);
    app.ReleaseClipboardBuffers();
}
} // namespace

int main(int argc, char** argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    SetWindowsHookExA(WH_CBT, ConfirmPaste, nullptr, GetCurrentThreadId());
    try {
        const bool timeline = argc == 4 && std::string(argv[3]) == "--timeline";
        const bool viewport = argc == 4 && std::string(argv[3]) == "--viewport";
        const bool curves = argc == 4 && std::string(argv[3]) == "--curves";
        const bool transitions = argc == 4 && std::string(argv[3]) == "--transitions";
        const bool messages = argc == 4 && std::string(argv[3]) == "--messages";
        const bool global = argc == 4 && std::string(argv[3]) == "--global";
        Check((argc == 3 || timeline || viewport || curves || transitions || messages || global) &&
                  std::string(argv[1]) == "--original",
              "original MMD path");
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
        if (timeline)
            ExerciseTimeline(*fixture.app, editor);
        else if (viewport)
            ExerciseViewportHistory(*fixture.app, editor);
        else if (curves)
            ExerciseCurves(fixture, editor);
        else if (transitions)
            ExerciseTransitions(fixture, editor, path);
        else if (messages)
            ExerciseMessages(fixture, editor);
        else if (global)
            ExerciseGlobalEdits(fixture, editor);
        else
            Exercise(fixture, editor);
        Check(!dialogs, "unexpected dialogs");
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
    return 0;
}
