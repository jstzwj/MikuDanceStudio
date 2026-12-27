// Optional local comparison with the verified MMD 9.32 executable.
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "../src/app/pump_input.hpp"

#include <commctrl.h>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <vector>

namespace {
void Check(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
} // namespace

#include "original_physics_module.hpp"
#include "d3d9_device_fixture.hpp"

namespace {
using namespace mikudancestudio;

constexpr std::size_t Rva(std::size_t x86, std::size_t x64) {
    return sizeof(void*) == 8 ? x64 : x86;
}

// Give each field a distinct representation so swapped fields are observable.
template <class Record> Record ClipboardSample() {
    Record record{};
    auto* bytes = reinterpret_cast<unsigned char*>(&record);
    for (std::size_t i = 0; i < sizeof record; ++i)
        bytes[i] = static_cast<unsigned char>(i + 1);
    return record;
}

template <class Key, class Edit>
void CompareTrack(MMDApp& app, Key*& track, const char* name, Edit edit) {
    std::vector<Key> expected(mdl::kTimelineKeyCapacity);
    for (auto& key : expected) {
        // Make incidental writes to reserved fields visible.
        std::memset(&key, 0xa5, sizeof key);
        key.frame = key.next = key.previous = 0;
        key.selected = 0;
    }
    auto actual = expected;
    app.CurrentFrame() = 20;
    app.LastRegisteredFrame() = 0;
    track = expected.data();
    auto original = std::make_unique<MMDAppState>(app.state);
    // The port keeps live lighting in RenderRuntimeState, outside the legacy image.
    std::memcpy(original->reservedLightDirection, app.LightDirection(),
                sizeof original->reservedLightDirection);
    std::memcpy(original->reservedLightColor, app.LightColor(),
                sizeof original->reservedLightColor);
    track = actual.data();

    const auto compare = [&](int frame, bool paste) {
        edit(original.get(), frame, paste);
        if (app.LastRegisteredFrame() != original->lastRegisteredFrame ||
            std::memcmp(expected.data(), actual.data(), expected.size() * sizeof(Key)) != 0) {
            std::fprintf(stderr, "%s %s at frame %d\n", name, paste ? "paste" : "register", frame);
            throw std::runtime_error("key table or last registered frame differs from MMD");
        }
    };
    for (int frame : {0, 30, 10, 20, 10, 0, 45})
        compare(frame, false);
    for (int frame : {0, 30, 10, 25, 10, 0, 60})
        compare(frame, true);
    track = nullptr;
}

template <class Key, class Record>
void CompareGlobal(const OriginalPhysicsModule& image, MMDApp& app, Key*& track, const char* name,
                   void (*registerState)(MMDApp*, int), int (*pasteKey)(MMDApp*, const Record&),
                   std::size_t registerRva, std::size_t pasteRva) {
    const auto nativeRegister = image.Function<void(__thiscall*)(MMDAppState*, int)>(registerRva);
    const auto nativePaste = image.Function<char(__thiscall*)(MMDAppState*, Record)>(pasteRva);
    CompareTrack(app, track, name, [&](MMDAppState* original, int frame, bool paste) {
        if (paste) {
            auto source = ClipboardSample<Record>();
            source.frame = static_cast<std::uint32_t>(frame - app.CurrentFrame());
            Check(nativePaste(original, source) && pasteKey(&app, source), "global paste failed");
        } else {
            nativeRegister(original, frame);
            registerState(&app, frame);
        }
    });
}

void CompareRegistrations(const OriginalPhysicsModule& image, MMDApp& app) {
    app.CameraDistance() = -32.5f;
    app.CameraFov() = 39.75f;
    app.CameraPosition()[1] = 12.0f;
    app.CameraRotation()[2] = 0.25f;
    app.CameraParentModel() = 3;
    app.CameraParentBone() = 7;
    app.LightColor()[1] = 0.625f;
    app.LightDirection()[2] = -0.5f;
    app.SelfShadowMode() = 2;
    app.ShadowDistance() = 0.03125f;
    app.GravityX() = 0.125f;
    app.GravityMagnitude() = 9.8f;
    app.GravityNoise() = 13;
    app.GravityNoiseEnabled() = 1;
    for (int state : {BST_UNCHECKED, BST_CHECKED}) {
        Check(CheckDlgButton(app.MainWindow(), panel::kAutoInterpolationCheckbox, state) != FALSE,
              "set camera interpolation checkbox");
        CompareGlobal(image, app, app.CameraKeys(), "camera", RegisterCameraState,
                      RegisterCameraKey, Rva(0x10560, 0x5ac60), Rva(0x10aa0, 0x5b460));
    }
    CompareGlobal(image, app, app.LightKeys(), "light", RegisterLightState, RegisterLightKey,
                  Rva(0x11630, 0x5c410), Rva(0x11900, 0x5c780));
    CompareGlobal(image, app, app.ShadowKeys(), "shadow", RegisterSelfShadowState,
                  RegisterSelfShadowKey, Rva(0x11df0, 0x5cd60), Rva(0x120b0, 0x5d030));
    CompareGlobal(image, app, app.GravityKeys(), "gravity", RegisterGravityKeyCurrent,
                  RegisterGravityKey, Rva(0x12b20, 0x5da60), Rva(0x12df0, 0x5ddd0));

    constexpr int slot = mdl::kAccessorySlotCount - 1;
    mdl::AccessoryRecord object{};
    object.visible = object.shadowEnabled = 1;
    object.parentModel = -1;
    object.position[2] = 5.0f;
    object.scale = 1.25f;
    object.opacity = 0.75f;
    app.AccessorySlot(slot) = &object;
    using Register = void(__thiscall*)(MMDAppState*, int, int);
    using Paste = char(__thiscall*)(MMDAppState*, mdl::AccessoryClipboardKey, int);
    const auto nativeRegister = image.Function<Register>(Rva(0x13cb0, 0x5eed0));
    const auto nativePaste = image.Function<Paste>(Rva(0x14110, 0x5f420));
    CompareTrack(
        app, app.AccessoryKeys(slot), "accessory",
        [&](MMDAppState* original, int frame, bool paste) {
            if (paste) {
                auto source = ClipboardSample<mdl::AccessoryClipboardKey>();
                source.slot = slot;
                source.frameOffset = static_cast<std::uint32_t>(frame - app.CurrentFrame());
                Check(nativePaste(original, source, 0) && PasteAccessoryKeyRecord(&app, source, 0),
                      "accessory paste failed");
            } else {
                nativeRegister(original, frame, slot);
                RegisterAccessoryKey(&app, frame, slot);
            }
        });
    app.AccessorySlot(slot) = nullptr;
}

HWND AddControl(HWND parent, int id, const char* type, DWORD style = 0) {
    const auto child = CreateWindowA(type, "", WS_CHILD | style, 0, 0, 80, 20, parent,
                                     reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                     GetModuleHandleW(nullptr), nullptr);
    Check(child != nullptr, "create panel control");
    return child;
}

struct PanelDevice : SnapshotDeviceFixture {
    PanelDevice() : SnapshotDeviceFixture(nullptr) {}
    D3DLIGHT9 light{};
    D3DMATRIX projection{};
    int lights = 0, projections = 0;

    HRESULT STDMETHODCALLTYPE SetLight(DWORD index, const D3DLIGHT9* value) override {
        Check(index == 0, "light slot");
        light = *value;
        ++lights;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE SetTransform(D3DTRANSFORMSTATETYPE type,
                                           const D3DMATRIX* value) override {
        Check(type == D3DTS_PROJECTION, "field of view transform");
        projection = *value;
        ++projections;
        return S_OK;
    }
};

void CompareCameraWheel(const OriginalPhysicsModule& image, MMDApp& app, MMDAppState& original) {
    using Readouts = std::array<std::array<char, 32>, 7>;
    const auto read = [&] {
        Readouts fields{};
        for (int i = 0; i < 7; ++i) {
            const auto edit = GetDlgItem(app.MainWindow(), panel::kReadoutPosXEdit + i);
            GetWindowTextA(edit, fields[i].data(), static_cast<int>(fields[i].size()));
            SetWindowTextA(edit, "");
        }
        return fields;
    };
    app.SelectGlobalTimelineTrack(GlobalTimelineTrack::Camera);
    app.MouseX() = app.SidebarWidth() + 10;
    app.CameraPositionX() = 0.125f;
    app.CameraPositionY() = -1.125f;
    app.CameraPitch() = 0.33f;
    app.CameraYaw() = -1.11f;
    app.CameraRoll() = 0.02f;
    for (int parent : {-1, 0}) {
        app.CameraParentModel() = parent;
        app.CameraPositionZ() = 0.125f;
        app.CameraDistance() = -45.125f;
        original = app.state;
        for (short delta : {120, -120, 1, -13, 39, 120, 240, -360, -7, 0}) {
#if defined(_M_X64)
            image.Function<void (*)(short)>(0x3F300)(delta);
#else
            image.Function<void(__thiscall*)(MMDAppState*, short)>(0x4BD70)(&original, delta);
#endif
            const auto expected = read();
            HandleMouseWheel(delta);
            Check(app.CameraPositionZ() == original.cameraPosition[2] &&
                      app.CameraDistance() == original.cameraDistance,
                  "wheel zoom differs from MMD");
            const auto actual = read();
            for (int i = 0; i < 7; ++i) {
                if (actual[i] != expected[i]) {
                    std::fprintf(stderr, "wheel %d field %d: '%s', native '%s'\n", delta, i,
                                 actual[i].data(), expected[i].data());
                    Check(false, "camera readout differs from MMD");
                }
            }
        }
    }
    app.CameraParentModel() = -1;
}

void CompareKeyboardPolling(const OriginalPhysicsModule& image) {
    struct KeyboardState {
        BYTE saved[256]{};
        KeyboardState() { Check(GetKeyboardState(saved), "save thread keyboard state"); }
        ~KeyboardState() { SetKeyboardState(saved); }
    } keyboard;
    using Poll = void(__thiscall*)(MMDAppState*);
    const auto poll = image.Function<Poll>(Rva(0x2D3A0, 0x26AD0));
    auto app = std::make_unique<MMDApp>();
    auto native = std::make_unique<MMDAppState>(app->state);
    constexpr auto start = offsetof(MMDAppState, upKeyState);
    constexpr auto end = offsetof(MMDAppState, menuKeyState) + sizeof(std::int32_t);
    int frames = 0;
    const auto sample = [&](std::initializer_list<int> keys) {
        BYTE down[256]{};
        for (int key : keys)
            down[key] = 0x80;
        // Check both sides of each poll so a change in Win32 input can be
        // distinguished from a difference in the two key state machines.
        const auto verifyInput = [&] {
            BYTE current[256]{};
            Check(GetKeyboardState(current), "read back simulated keyboard state");
            for (int i = 0; i < 256; ++i)
                Check((current[i] & 0x80) == down[i], "keyboard sample changed during polling");
        };
        app->MessageSeen() = native->messageSeen = 0;
        Check(SetKeyboardState(down), "set original input sample");
        verifyInput();
        poll(native.get());
        verifyInput();
        Check(SetKeyboardState(down), "set port input sample");
        verifyInput();
        PollFrameInput(app.get());
        verifyInput();
        ++frames;
        if (std::memcmp(&app->state.upKeyState, &native->upKeyState, end - start) ||
            app->MessageSeen() != native->messageSeen) {
            std::fprintf(stderr, "keyboard mismatch at sample %d\n", frames);
            Check(false, "key transitions differ from MMD");
        }
    };
    for (int key = 1; key < 256; ++key) {
        sample({key});
        sample({key});
        sample({});
        sample({key});
        sample({});
        sample({});
    }
    sample({VK_CONTROL, VK_SHIFT});
    sample({VK_CONTROL, VK_SHIFT, 'V', 'C'});
    sample({VK_CONTROL, 'X', VK_F9, VK_NUMPAD1, 'A'});
    sample({VK_MENU, VK_RETURN, VK_LEFT, VK_RIGHT});
    sample({});
    sample({});
    std::printf("%d keyboard samples match MMD\n", frames);
}

void CompareEditFocus(const OriginalPhysicsModule& image, MMDApp& app, MMDAppState& original) {
    const HWND window = app.MainWindow();
    const HWND red = GetDlgItem(window, panel::kLightColorEditR);
    const HWND green = GetDlgItem(window, panel::kLightColorEditG);
    const HWND slider = GetDlgItem(window, panel::kLightColorSliderG);
    const auto editProc = GetWindowLongPtrA(red, GWLP_WNDPROC);
    original.reservedOrigEditProc = reinterpret_cast<void*>(editProc);
    const auto nativeProc = image.Function<WNDPROC>(Rva(0x64170, 0x55970));
    app.SelectGlobalTimelineTrack(GlobalTimelineTrack::Light);
    std::copy_n(app.state.globalTrackSelected, 4, original.globalTrackSelected);
    const auto run = [&](bool native) {
        SetFocus(window);
        for (auto edit : {red, green}) {
            if (native)
                SetWindowLongPtrA(edit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(nativeProc));
            else
                InstallControlSubclass(&app, edit, GetDlgCtrlID(edit));
        }
        std::vector<int> trace;
        auto& state = native ? original : app.state;
        const auto record = [&] {
            trace.push_back(state.enterKeyState);
            trace.push_back(GetFocus() == window ? 0 : GetDlgCtrlID(GetFocus()));
            for (int id : {panel::kLightColorSliderR, panel::kLightColorSliderG})
                trace.push_back(
                    static_cast<int>(SendDlgItemMessageA(window, id, TBM_GETPOS, 0, 0)));
            state.enterKeyState = 0;
        };
        state.enterKeyState = 0;
        for (int id : {panel::kLightColorSliderR, panel::kLightColorSliderG})
            SendDlgItemMessageA(window, id, TBM_SETPOS, TRUE, 0);
        SetFocus(red);
        Check(GetFocus() == red, "focus the red edit");
        SetWindowTextA(red, "71");
        SetWindowTextA(green, "93");
        record();
        SetFocus(green);
        record();
        SetFocus(slider);
        record();
        SetFocus(green);
        record();
        SendMessageA(green, WM_KEYDOWN, VK_RETURN, 0);
        record();
        SetFocus(red);
        SetWindowTextA(red, "25");
        SetFocus(window);
        record();
        for (auto edit : {red, green})
            SetWindowLongPtrA(edit, GWLP_WNDPROC, editProc);
        return trace;
    };
    app.OriginalEditProc() = reinterpret_cast<WNDPROC>(editProc);
    const auto expected = run(true);
    const auto actual = run(false);
    Check(actual == expected, "edit focus transitions and Enter differ from MMD");
}

void CompareNumericEdits(const OriginalPhysicsModule& image, MMDApp& app, MMDAppState& original) {
    const HWND window = app.MainWindow();
    using Commit = void(__thiscall*)(MMDAppState*, HWND);
    const auto commit = image.Function<Commit>(Rva(0x63640, 0x542F0));
    const auto compare = [&](int id, const char* input) {
        const HWND edit = GetDlgItem(window, id);
        char expected[100]{}, actual[100]{};
        SetWindowTextA(edit, input);
        commit(&original, edit);
        GetWindowTextA(edit, expected, sizeof expected);
        SetWindowTextA(edit, input);
        CommitEditControl(&app, edit);
        GetWindowTextA(edit, actual, sizeof actual);
        if (std::strcmp(expected, actual)) {
            std::fprintf(stderr, "field %d input %s: '%s', native '%s'\n", id, input, actual,
                         expected);
            Check(false, "numeric echo differs from MMD");
        }
    };

    app.SelectGlobalTimelineTrack(GlobalTimelineTrack::Camera);
    original = app.state;
    for (int id = panel::kReadoutPosXEdit; id <= panel::kReadoutDistEdit; ++id) {
        for (const char* text : {"-12.125", "18.123456789", "0.0000005", "45.675", "bad"}) {
            compare(id, text);
            Check(!std::memcmp(app.CameraPosition(), original.cameraPosition, 3 * sizeof(float)) &&
                      app.CameraPitch() == original.cameraPitch &&
                      app.CameraYaw() == original.cameraYaw &&
                      app.CameraRoll() == original.cameraRoll &&
                      app.CameraDistance() == original.cameraDistance,
                  "camera readout commit differs from MMD");
        }
    }
    app.CameraParentModel() = 0;
    original = app.state;
    compare(panel::kReadoutPosZEdit, "-2.25");
    Check(app.CameraPositionZ() == original.cameraPosition[2],
          "parented camera Z differs from MMD");
    app.CameraParentModel() = -1;
    original = app.state;
    mdl::AccessoryRecord expected{}, actual{};
    expected.rowSelected = actual.rowSelected = 1;
    const int slot = app.SelectedAccessorySlot();
    original.accessorySlots[slot] = &expected;
    app.AccessorySlot(slot) = &actual;
    for (int id = panel::kAccPosXEdit; id <= panel::kAccOpacityEdit; ++id) {
        for (const char* text : {"-9.1876", "12.345678", "0.125", "0.145", "0.975", "bad"}) {
            compare(id, text);
            Check(!std::memcmp(&expected, &actual, sizeof actual),
                  "accessory edit differs from MMD");
        }
    }
    original.accessorySlots[slot] = nullptr;
    app.AccessorySlot(slot) = nullptr;
}

void CompareMorphControls(const OriginalPhysicsModule& image, MMDApp& app, MMDAppState& original) {
    const HWND window = app.MainWindow();
    auto model = std::make_unique<mdl::ModelRecord>();
    auto reference = std::make_unique<mdl::ModelRecord>();
    std::array<mdl::MorphRecord, 4> actual{}, expected{};
    model->morphs = actual.data();
    reference->morphs = expected.data();
    model->morphCount = reference->morphCount = 4;
    app.SelectedModel() = model.get();
    original.modelSlots[original.slotIdx] = reference.get();
    using Commit = void(__thiscall*)(MMDAppState*, HWND);
    const auto commit = image.Function<Commit>(Rva(0x63640, 0x542F0));
    for (int lane = 0; lane < 4; ++lane) {
        const HWND slider = GetDlgItem(window, panel::kMorphSlider0 + 5 * lane);
        const HWND edit = GetDlgItem(window, panel::kMorphEdit0 + 5 * lane);
        for (int index : {-1, 0, lane}) {
            model->physicsMode = reference->physicsMode = index == lane ? 2 : 0;
            model->selectedMorphs[lane] = reference->selectedMorphs[lane] = index;
            for (const char* text : {"-0.13", "0.29", "1.25", "0.3333333", "bad"}) {
                SetWindowTextA(edit, text);
                commit(&original, edit);
                const auto position = SendMessageA(slider, TBM_GETPOS, 0, 0);
                SendMessageA(slider, TBM_SETPOS, TRUE, 50);
                CommitEditControl(&app, edit);
                Check(SendMessageA(slider, TBM_GETPOS, 0, 0) == position &&
                          !std::memcmp(actual.data(), expected.data(), sizeof actual),
                      "morph edit or slider position differs from MMD");
            }
            for (int value = 0; value <= 100; ++value) {
                SendMessageA(slider, TBM_SETPOS, TRUE, value);
                SetWindowTextA(edit, "old");
#if defined(_M_X64)
                image.Function<void (*)(HWND, unsigned)>(0x3E060)(slider, TB_THUMBTRACK);
#else
                using Scroll = void(__thiscall*)(MMDAppState*, HWND, unsigned);
                image.Function<Scroll>(0x4AEE0)(&original, slider, TB_THUMBTRACK);
#endif
                char nativeText[32]{}, portText[32]{};
                GetWindowTextA(edit, nativeText, sizeof nativeText);
                SetWindowTextA(edit, "old");
                HandleHScroll(slider, TB_THUMBTRACK);
                GetWindowTextA(edit, portText, sizeof portText);
                Check(!std::strcmp(nativeText, portText) &&
                          !std::memcmp(actual.data(), expected.data(), sizeof actual),
                      "morph slider or echo differs from MMD");
            }
        }
    }
    app.SelectedModel() = nullptr;
    original.modelSlots[original.slotIdx] = nullptr;
}

void TestPanelNavigation(MMDApp& app) {
    g_Block = &app;
    const auto window = app.MainWindow();
    InstallControlSubclasses(&app, window);
    InstallControlSubclasses(&app, window);
    app.state.tabKeyState = 1;
    const auto cycle = [&](int first, int last) {
        for (bool reverse : {false, true}) {
            app.state.shiftModifierState = reverse ? 3 : 0;
            SetFocus(GetDlgItem(window, first));
            for (int step = 0; step <= last - first; ++step) {
                const auto current = GetFocus();
                const int id = GetDlgCtrlID(current);
                const int target =
                    reverse ? (id == first ? last : id - 1) : (id == last ? first : id + 1);
                SetWindowTextA(current, "0.125");
                SetDlgItemTextA(window, target, "1");
                Check(PumpPanelFocusChain(&app, current), "Tab consumed by input panel");
                Check(GetFocus() == GetDlgItem(window, target), "Tab direction and wrap");
                const auto selection = SendMessageA(GetFocus(), EM_GETSEL, 0, 0);
                Check(LOWORD(selection) == 0 &&
                          HIWORD(selection) == GetWindowTextLengthA(GetFocus()),
                      "Tab selects the destination text");
            }
        }
        SetFocus(window);
    };
    app.CameraMode() = 1;
    app.SelectGlobalTimelineTrack(GlobalTimelineTrack::Light);
    cycle(panel::kLightColorEditR, panel::kLightDirEditZ);
    mdl::AccessoryRecord accessory{};
    accessory.rowSelected = 1;
    app.AccessorySlot(0) = &accessory;
    app.SelectedAccessorySlot() = 0;
    cycle(panel::kAccPosXEdit, panel::kAccOpacityEdit);
    app.AccessorySlot(0) = nullptr;
    app.SelectGlobalTimelineTrack(GlobalTimelineTrack::Camera);
    cycle(panel::kReadoutPosXEdit, panel::kReadoutDistEdit);
    app.CameraMode() = 0;
    cycle(panel::kReadoutPosXEdit, panel::kReadoutRotZEdit);
    const auto slider = GetDlgItem(window, panel::kFovSlider);
    SetFocus(slider);
    SendMessageA(slider, WM_LBUTTONUP, 0, 0);
    Check(GetFocus() == window, "slider release returns focus to the main window");
}

void CompareSceneControls(const OriginalPhysicsModule& image, MMDApp& app) {
    PanelDevice port, native;
    auto renderer = std::make_unique<D3DRenderer>();
    renderer->aspectRatio = 1.6f;
    app.Renderer() = renderer.get();
    app.CameraMode() = 1;
    app.ResetSceneLight();
    auto original = std::make_unique<MMDAppState>(app.state);
    auto* light = reinterpret_cast<unsigned char*>(original.get()) + offsetof(MMDAppState, pad118);
    std::memcpy(light, &app.SceneLight(), sizeof(D3DLIGHT9));
    std::memcpy(original->reservedLightDirection, app.LightDirection(), 3 * sizeof(float));
    auto** block = image.Function<MMDAppState**>(Rva(0x14593C, 0x1445F8));
    auto* saved = *block;
    *block = original.get();
    g_Block = &app;
#if defined(_M_X64)
    const auto scroll = image.Function<void (*)(HWND, unsigned)>(0x3E060);
#else
    const auto scroll = image.Function<void(__thiscall*)(MMDAppState*, HWND, unsigned)>(0x4AEE0);
#endif
    using Commit = void(__thiscall*)(MMDAppState*, HWND);
    const auto commit = image.Function<Commit>(Rva(0x63640, 0x542F0));
    const auto compare = [&] {
        Check(!std::memcmp(light, &app.SceneLight(), sizeof(D3DLIGHT9)) &&
                  !std::memcmp(original->reservedLightDirection, app.LightDirection(),
                               3 * sizeof(float)),
              "light panel state differs from MMD");
        Check(port.lights == native.lights &&
                  !std::memcmp(&port.light, &native.light, sizeof port.light),
              "device light differs from MMD");
        Check(port.projections == native.projections && app.CameraFov() == original->cameraFov &&
                  !std::memcmp(&port.projection, &native.projection, sizeof port.projection),
              "camera projection differs from MMD");
    };
    for (int lane = 0; lane < 7; ++lane) {
        const bool fov = lane == 6;
        const int id = fov ? panel::kFovSlider : panel::kLightColorSliderR + lane;
        const int field = fov ? panel::kFovEdit : panel::kLightColorEditR + lane;
        const auto slider = GetDlgItem(app.MainWindow(), id);
        const auto edit = GetDlgItem(app.MainWindow(), field);
        app.SelectGlobalTimelineTrack(fov ? GlobalTimelineTrack::Camera
                                          : GlobalTimelineTrack::Light);
        std::copy_n(app.state.globalTrackSelected, 4, original->globalTrackSelected);
        const int first = fov ? 1 : lane < 3 ? 0 : -100;
        const int last = fov ? 125 : lane < 3 ? 255 : 100;
        SendMessageA(slider, TBM_SETRANGE, FALSE, MAKELPARAM(first, last));
        for (int value = first; value <= last; ++value) {
            SendMessageA(slider, TBM_SETPOS, TRUE, value);
            renderer->device = &native;
#if defined(_M_X64)
            scroll(slider, TB_THUMBTRACK);
#else
            scroll(original.get(), slider, TB_THUMBTRACK);
#endif
            char expected[32]{}, actual[32]{};
            GetWindowTextA(edit, expected, sizeof expected);
            SetWindowTextA(edit, "");
            renderer->device = &port;
            HandleHScroll(slider, TB_THUMBTRACK);
            GetWindowTextA(edit, actual, sizeof actual);
            if (std::strcmp(actual, expected) != 0) {
                std::fprintf(stderr, "slider %d at %d: '%s', native '%s'\n", id, value, actual,
                             expected);
                Check(false, "slider readout differs from MMD");
            }
            compare();
        }
        const std::array lightValues = {"0", "17", "-0.25", "0.29", "bad"};
        const std::array fovValues = {"1", "17", "35", "60", "125"};
        for (const char* text : fov ? fovValues : lightValues) {
            SetWindowTextA(edit, text);
            renderer->device = &native;
            commit(original.get(), edit);
            const auto expected = SendMessageA(slider, TBM_GETPOS, 0, 0);
            SendMessageA(slider, TBM_SETPOS, TRUE, 1);
            SetWindowTextA(edit, text);
            renderer->device = &port;
            CommitEditControl(&app, edit);
            Check(SendMessageA(slider, TBM_GETPOS, 0, 0) == expected, "scene edit slider position");
            compare();
        }
    }
    CompareCameraWheel(image, app, *original);
    CompareEditFocus(image, app, *original);
    CompareNumericEdits(image, app, *original);
    CompareMorphControls(image, app, *original);
    *block = saved;
    g_Block = nullptr;
    app.Renderer() = nullptr;
}

void CompareShadowPanel(const OriginalPhysicsModule& image, MMDApp& app) {
    const HWND window = app.MainWindow();
    const auto edit = GetDlgItem(window, panel::kSelfShadowRangeEdit);
    const auto slider = GetDlgItem(window, panel::kSelfShadowRangeSlider);
    const auto modeButtons = [&] {
        return std::array<UINT, 3>{IsDlgButtonChecked(window, panel::kEditOffCheckbox),
                                   IsDlgButtonChecked(window, panel::kEditMode1Checkbox),
                                   IsDlgButtonChecked(window, panel::kEditMode2Checkbox)};
    };

    mdl::SelfShadowKey keys[] = {{0, 0, 1, 1, {}, 0.01125f}, {10, 0, 0, 2, {}, 0.0f}};
    app.ShadowKeys() = keys;
    app.CameraMode() = 1;
    app.GlobalTrackSelected(GlobalTimelineTrack::SelfShadow) = 1;
    auto original = std::make_unique<MMDAppState>(app.state);
    using Commit = void(__thiscall*)(MMDAppState*, HWND);
    using Refresh = void(__thiscall*)(MMDAppState*);
    const auto commit = image.Function<Commit>(Rva(0x63640, 0x542f0));
    const auto refresh = image.Function<Refresh>(Rva(0x11b90, 0x5caf0));
    const auto position = [&] { return SendMessageA(slider, TBM_GETPOS, 0, 0); };
    for (const char* text : {"0", "0.4", "1.8", "8875", "9999.999", "10000", "-0.4", "bad"}) {
        SetWindowTextA(edit, text);
        commit(original.get(), edit);
        const auto expected = position();
        SendMessageA(slider, TBM_SETPOS, TRUE, 123);
        SetWindowTextA(edit, text);
        CommitSelfShadowRange(app, window);
        Check(app.ShadowDistance() == original->selfShadowDistance && position() == expected,
              "self-shadow input differs from MMD");
    }
    for (float distance : {0.050005f, std::nextafter(0.050005f, 1.0f), 0.060005f, 0.0f}) {
        keys[1].distance = distance;
        keys[1].mode = distance == 0 ? 0 : 2;
        for (int frame : {0, 9, 10, 11}) {
            original->currentFrame = app.CurrentFrame() = frame;
            refresh(original.get());
            const auto expected = position();
            const auto buttons = modeButtons();
            char nativeText[32]{}, portText[32]{};
            GetWindowTextA(edit, nativeText, sizeof nativeText);
            SetWindowTextA(edit, "");
            for (int id :
                 {panel::kEditOffCheckbox, panel::kEditMode1Checkbox, panel::kEditMode2Checkbox})
                CheckDlgButton(window, id, BST_UNCHECKED);
            SendMessageA(slider, TBM_SETPOS, TRUE, 123);
            RefreshSelfShadowPanel(&app);
            GetWindowTextA(edit, portText, sizeof portText);
            Check(app.ShadowDistance() == original->selfShadowDistance &&
                      app.SelfShadowMode() == original->selfShadowMode && position() == expected &&
                      std::strcmp(nativeText, portText) == 0 && modeButtons() == buttons,
                  "self-shadow frame refresh differs from MMD");
        }
    }
    app.ShadowKeys() = nullptr;
}

void CompareEnvironmentTracks(const OriginalPhysicsModule& image, HWND window) {
    auto port = std::make_unique<MMDApp>();
    auto& app = *port;
    app.state = {};
    app.MainWindow() = window;
    app.CameraMode() = 1;
    app.ResetSceneLight();
    app.SceneLight().Ambient.a = .375f;
    app.GravitySettingDialog() = window;
    auto renderer = std::make_unique<D3DRenderer>();
    app.Renderer() = renderer.get();
    PanelDevice actualDevice, expectedDevice;

    mdl::LightKey lights[2]{};
    mdl::GravityKey gravity[2]{};
    mdl::SelfShadowKey shadows[2]{};
    app.LightKeys() = lights;
    app.GravityKeys() = gravity;
    app.ShadowKeys() = shadows;
    lights[0].next = gravity[0].next = shadows[0].next = 1;
    lights[1].frame = gravity[1].frame = shadows[1].frame = 6;
    lights[0].direction[0] = .29f;
    lights[0].direction[1] = -.25f;
    lights[1].direction[1] = .75f;
    lights[1].color[0] = .8125f;
    lights[1].color[2] = .1f;
    gravity[0].direction[0] = .125f;
    gravity[1].direction[0] = -.875f;
    gravity[0].acceleration = 9.8f;
    gravity[1].acceleration = 1.5f;
    gravity[0].noise = 9;
    gravity[1].noise = 3;
    gravity[1].noiseEnabled = 1;
    shadows[0].mode = 1;
    shadows[1].mode = 2;
    shadows[0].distance = .01125f;
    shadows[1].distance = .05375f;
    app.LightTrackActive() = app.GravityTrackActive() = app.ShadowTrackActive() = 1;
    auto native = std::make_unique<MMDAppState>(app.state);
    auto* bytes = reinterpret_cast<unsigned char*>(native.get());
    std::memcpy(bytes + offsetof(MMDAppState, pad118), &app.SceneLight(), sizeof(D3DLIGHT9));
    std::memcpy(bytes + Rva(0xA0CCC, 0xA1D58), &window, sizeof window);

    using Seek = void(__thiscall*)(MMDAppState*);
    const auto light = image.Function<Seek>(Rva(0x11070, 0x5BA90));
    const auto gravityAt = image.Function<Seek>(Rva(0x12330, 0x5D320));
    using Advance = void(__thiscall*)(MMDAppState*, int);
    const auto advance = image.Function<Advance>(Rva(0x175A0, 0x69A20));
    const auto compare = [&] {
        Check(actualDevice.lights == expectedDevice.lights &&
                  !std::memcmp(&actualDevice.light, &expectedDevice.light, sizeof(D3DLIGHT9)),
              "timeline device light differs from MMD");
        Check(!std::memcmp(app.LightDirection(), native->reservedLightDirection, 3 * sizeof(float)),
              "timeline light direction differs from MMD");
        Check(app.GravityNoiseEnabled() == native->gravityNoiseEnabled &&
                  app.state.gravityNoise == native->gravityNoise,
              "gravity noise differs from MMD");
        Check(app.GravityMagnitude() == native->gravityMagnitude &&
                  app.GravityX() == native->gravityX && app.GravityY() == native->gravityY &&
                  app.GravityZ() == native->gravityZ,
              "gravity vector differs from MMD");
    };
    const auto controls = [&] {
        std::array<std::array<char, 32>, 11> text{};
        for (int i = 0; i < 11; ++i) {
            const int id = i < 6 ? panel::kLightColorEditR + i : panel::kGravityAccelEdit + i - 6;
            GetDlgItemTextA(window, id, text[i].data(), 32);
        }
        return text;
    };
    for (int frame : {0, 5, 6, 7, 1, 0}) {
        app.CurrentFrame() = native->currentFrame = frame;
        renderer->device = &expectedDevice;
        light(native.get());
        gravityAt(native.get());
        const auto expectedText = controls();
        const auto expectedX =
            SendDlgItemMessageA(window, panel::kLightDirSliderX, TBM_GETPOS, 0, 0);
        renderer->device = &actualDevice;
        RefreshLightPanel(&app);
        ApplyGravityTrack(&app);
        compare();
        Check(controls() == expectedText, "timeline light or gravity text differs from MMD");
        Check(SendDlgItemMessageA(window, panel::kLightDirSliderX, TBM_GETPOS, 0, 0) == expectedX,
              "timeline light slider differs from MMD");
    }
    for (int tick = 0; tick <= 28; ++tick) {
        app.PlaybackCursorSeconds() = native->playbackCursorSeconds = tick / 120.0f;
        renderer->device = &expectedDevice;
        advance(native.get(), 0);
        renderer->device = &actualDevice;
        PlaybackPoseAdvance(&app, 0);
        compare();
        Check(app.SelfShadowMode() == native->selfShadowMode &&
                  app.ShadowDistance() == native->selfShadowDistance,
              "shadow playback differs from MMD");
    }
}

void CompareAccessorySeek(const OriginalPhysicsModule& image, MMDApp& app) {
    constexpr int slot = 3;
    mdl::AccessoryKey keys[2]{};
    keys[0].next = 1;
    keys[0].visible = 1;
    keys[0].scale = 0.2f;
    keys[0].opacity = 0.95f;
    keys[1].frame = 24;
    keys[1].position[1] = 25.0f;
    keys[1].scale = 1.1f;
    keys[1].opacity = 0.125f;
    mdl::AccessoryRecord expected{}, actual{};
    app.AccessoryKeys(slot) = keys;
    app.AccessorySlot(slot) = &actual;
    auto original = std::make_unique<MMDAppState>(app.state);
    original->accessorySlots[slot] = &expected;
    using Seek = void(__thiscall*)(MMDAppState*, int);
    const auto seek = image.Function<Seek>(Rva(0x13120, 0x5e150));
    for (int frame = 0; frame <= 25; ++frame) {
        original->currentFrame = app.CurrentFrame() = frame;
        seek(original.get(), slot);
        ApplyAccessoryTrack(&app, slot);
        Check(std::memcmp(&expected, &actual, sizeof actual) == 0,
              "accessory seek differs from MMD");
    }
    app.AccessoryKeys(slot) = nullptr;
    app.AccessorySlot(slot) = nullptr;
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    using namespace mikudancestudio;
    const bool tracks = argc == 4 && std::wcscmp(argv[3], L"--tracks") == 0;
    const bool keyboard = argc == 4 && std::wcscmp(argv[3], L"--keyboard") == 0;
    if ((argc != 3 && !tracks && !keyboard) || std::wcscmp(argv[1], L"--original") != 0) {
        std::fprintf(stderr, "usage: global_key_reference_test --original <MikuMikuDance.exe> "
                             "[--tracks|--keyboard]\n");
        return 1;
    }
    try {
        OriginalPhysicsModule image(std::filesystem::absolute(argv[2]));
        auto app = std::make_unique<MMDApp>();
        app->MainWindow() =
            CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, nullptr, nullptr);
        Check(app->MainWindow() != nullptr, "create panel");
        InitCommonControls();
        if (!tracks)
            CompareKeyboardPolling(image);
        if (keyboard) {
            DestroyWindow(app->MainWindow());
            return 0;
        }
        AddControl(app->MainWindow(), panel::kAutoInterpolationCheckbox, "BUTTON", BS_CHECKBOX);
        CompareRegistrations(image, *app);
        for (int lane = 0; lane < 6; ++lane) {
            AddControl(app->MainWindow(), panel::kLightColorSliderR + lane, TRACKBAR_CLASSA);
            AddControl(app->MainWindow(), panel::kLightColorEditR + lane, "EDIT");
        }
        AddControl(app->MainWindow(), panel::kFovSlider, TRACKBAR_CLASSA);
        AddControl(app->MainWindow(), panel::kFovEdit, "EDIT");
        for (int lane = 0; lane < 4; ++lane) {
            AddControl(app->MainWindow(), panel::kMorphSlider0 + 5 * lane, TRACKBAR_CLASSA);
            AddControl(app->MainWindow(), panel::kMorphEdit0 + 5 * lane, "EDIT");
        }
        for (int id = panel::kAccPosXEdit; id <= panel::kAccOpacityEdit; ++id)
            AddControl(app->MainWindow(), id, "EDIT");
        for (int id = panel::kReadoutPosXEdit; id <= panel::kReadoutDistEdit; ++id)
            AddControl(app->MainWindow(), id, "EDIT");
        AddControl(app->MainWindow(), panel::kSelfShadowRangeEdit, "EDIT");
        const auto slider =
            AddControl(app->MainWindow(), panel::kSelfShadowRangeSlider, TRACKBAR_CLASSA);
        SendMessageA(slider, TBM_SETRANGE, FALSE, MAKELPARAM(0, 9999));
        for (int id :
             {panel::kEditOffCheckbox, panel::kEditMode1Checkbox, panel::kEditMode2Checkbox})
            AddControl(app->MainWindow(), id, "BUTTON", BS_RADIOBUTTON);
        for (int id = panel::kGravityAccelEdit; id <= panel::kGravityNoiseEdit; ++id)
            AddControl(app->MainWindow(), id, "EDIT");
        for (int id = panel::kGravityDirXSlider; id <= panel::kGravityDirZSlider; ++id)
            AddControl(app->MainWindow(), id, TRACKBAR_CLASSA);
        AddControl(app->MainWindow(), panel::kGravityNoiseCheckbox, "BUTTON", BS_AUTOCHECKBOX);
        const auto compare = [&] {
            CompareEnvironmentTracks(image, app->MainWindow());
            CompareShadowPanel(image, *app);
            CompareAccessorySeek(image, *app);
            CompareSceneControls(image, *app);
        };
#if defined(_M_IX86)
        const auto saved = _controlfp(0, 0);
        for (auto precision : {_PC_53, _PC_24}) {
            _controlfp(precision, _MCW_PC);
            compare();
        }
        _controlfp(saved, _MCW_PC);
#else
        compare();
#endif
        TestPanelNavigation(*app);
        DestroyWindow(app->MainWindow());
        g_Block = nullptr;
        std::puts("Key tables, timeline, light, camera and self-shadow controls match MMD 9.32");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
