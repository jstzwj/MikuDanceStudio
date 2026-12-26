#include "scene_fixture.hpp"
#include "mikudancestudio/menu_commands.h"
#include "../src/app/pump_input.hpp"
#include "../src/window/window_commands.hpp"

#include <colordlg.h>
#include <algorithm>
#include <cstdlib>
#include <utility>

namespace {
struct DialogReply {
    int button;
    std::vector<const char*> edits;
    std::vector<float> initial;
    int visits = 0;
    std::wstring caption;
    std::wstring message;
    int addColorClicks = 0;
    std::vector<std::pair<int, const char*>> textFields;
};
DialogReply reply{IDCANCEL};

LRESULT CALLBACK AnswerDialog(int code, WPARAM window, LPARAM data) {
    const auto dialog = reinterpret_cast<HWND>(window);
    char name[32]{};
    if (code == HCBT_ACTIVATE && GetClassNameA(dialog, name, sizeof(name)) &&
        std::strcmp(name, "#32770") == 0) {
        ++reply.visits;
        wchar_t caption[128]{};
        wchar_t message[512]{};
        GetWindowTextW(dialog, caption, static_cast<int>(std::size(caption)));
        GetDlgItemTextW(dialog, 0xffff, message, static_cast<int>(std::size(message)));
        reply.caption = caption;
        reply.message = message;
        for (const auto& [control, value] : reply.textFields)
            SetDlgItemTextA(dialog, control, value);
        for (int i = 0; i < reply.addColorClicks; ++i)
            PostMessageW(GetDlgItem(dialog, COLOR_ADD), BM_CLICK, 0, 0);
        const int fields[] = {panel::kNumInputPosXEdit, panel::kNumInputPosYEdit,
                              panel::kNumInputPosZEdit, panel::kNumInputRotXEdit,
                              panel::kNumInputRotYEdit, panel::kNumInputRotZEdit,
                              panel::kNumInputDistEdit};
        for (size_t i = 0; i < reply.edits.size() && GetDlgItem(dialog, fields[i]); ++i) {
            char text[32]{};
            GetDlgItemTextA(dialog, fields[i], text, sizeof(text));
            reply.initial.push_back(static_cast<float>(std::atof(text)));
            SetDlgItemTextA(dialog, fields[i], reply.edits[i]);
        }
        HWND button = GetDlgItem(dialog, reply.button);
        if (!button)
            button = GetDlgItem(dialog, IDCANCEL);
        PostMessageW(button, BM_CLICK, 0, 0);
    }
    return CallNextHookEx(nullptr, code, window, data);
}

void CheckNumeric(Fixture& f, std::initializer_list<float> expected) {
    CmdViewMenu(f.app.get(), f.window, MDS_CMD_NUMERIC_INPUT);
    Check(reply.visits == 1 && reply.initial.size() == expected.size(), "numeric dialog fields");
    size_t field = 0;
    for (float value : expected)
        Near(reply.initial[field++], value, "prefilled dialog value");
}

void EdgeColorPalette(Fixture& f) {
    auto& state = f.app->state;
    state.modelOutlineColorRed = 17;
    state.modelOutlineColorGreen = 37;
    state.modelOutlineColorBlue = 59;
    reply = {IDOK};
    reply.addColorClicks = NUM_CUSTOM_COLORS;
    CommandDispatch(nullptr, MDS_CMD_EDGE_COLOR);
    Check(reply.visits == 1 && state.customColorTable[15] == RGB(17, 37, 59),
          "the edge color dialog saves the last custom color");

    state.modelOutlineColorRed = 0;
    reply = {IDOK};
    reply.addColorClicks = 1;
    CommandDispatch(nullptr, MDS_CMD_EDGE_COLOR);
    Check(reply.visits == 1 && state.customColorTable[0] == RGB(0, 37, 59) &&
              state.customColorTable[15] == RGB(17, 37, 59),
          "reopening the color dialog preserves the last color when adding a new first color");
}

void GroundShadowColor(Fixture& f) {
    auto& app = *f.app;
    app.SetProjectedShadowAmbient(1.0f);
    reply = {IDCANCEL};
    CommandDispatch(nullptr, MDS_CMD_GROUND_SHADOW_COLOR);
    const HWND dialog = app.GroundShadowColorDialog();
    Check(dialog != nullptr, "ground shadow dialog opens");

    const HWND slider = GetDlgItem(dialog, panel::kGroundShadowSlider);
    Check(SendMessageA(slider, TBM_GETPOS, 0, 0) == 100,
          "ground shadow dialog reads the renderer's current intensity");
    SendMessageA(slider, TBM_SETPOS, TRUE, 50);
    SendMessageA(dialog, WM_HSCROLL, TB_THUMBPOSITION, reinterpret_cast<LPARAM>(slider));
    auto color = app.ProjectedShadowMaterial().Ambient;
    Check(color.r == .5f && color.g == .5f && color.b == .5f && color.a == .5f,
          "ground shadow slider updates all four material channels");

    const HWND edit = GetDlgItem(dialog, panel::kGroundShadowEdit);
    SetWindowTextA(edit, "1.25");
    SendMessageA(edit, WM_KEYDOWN, VK_RETURN, 0);
    color = app.ProjectedShadowMaterial().Ambient;
    Check(color.r == 1.25f && color.g == 1.25f && color.b == 1.25f && color.a == 1.25f,
          "ground shadow text updates the material");
    SendMessageA(dialog, WM_COMMAND, IDCANCEL, 0);
}

void CameraInput(Fixture& f) {
    auto& app = *f.app;
    app.CameraMode() = 1;
    app.CameraPosition()[0] = 1.25f;
    app.CameraPosition()[1] = -2.5f;
    app.CameraPosition()[2] = 4;
    app.CameraPitch() = -1.5707963f;
    app.CameraYaw() = .7853982f;
    app.CameraRoll() = 0;
    app.CameraDistance() = -24;
    reply = {IDOK, {"4", "5", "6", "30", "-45", "60", "17"}};
    CheckNumeric(f, {1.25f, -2.5f, 4, 90, 45, 0, 24});
    Check(app.CameraPitch() == -.523599148f && app.CameraYaw() == -.785398722f &&
              app.CameraRoll() == 1.04719830f,
          "camera angles use the original confirmation scale");
    Check(app.CameraPosition()[0] == 4 && app.CameraPosition()[1] == 5 &&
              app.CameraPosition()[2] == 6 && app.CameraDistance() == -17 && app.SceneModified(),
          "camera position, distance and modified flag");
    app.SceneModified() = 0;
    reply = {IDCANCEL, {"0", "0", "0", "0", "0", "0", "0"}};
    CheckNumeric(f, {4, 5, 6, 30, -45, 60, 17});
    Check(app.CameraPosition()[0] == 4 && app.CameraDistance() == -17 && !app.SceneModified(),
          "cancel keeps camera state");
}

void BoneInput(Fixture& f) {
    auto& app = *f.app;
    auto& model = f.LoadModel(0, 1);
    app.CameraMode() = 0;
    app.EnglishUI() = 0;
    app.SetSelectedModelSlot(0);
    model.selectedBone = 1;
    model.boneSelection[1] = 1;
    auto& bone = model.boneTable[1];
    const float initial[] = {.024941698f, -.338381886f, .444259435f, .829161704f};
    std::copy_n(initial, 4, bone.rotQuat);
    const auto cursor = model.UndoCursor();
    reply = {IDOK, {"1", "-2", "3", "30", "45", "60"}};
    CheckNumeric(f, {0, 0, 0, 20, 35, -50});
    const float edited[] = {.391903728f, -.200562149f, -.360423326f, .822363138f};
    for (int i = 0; i < 4; ++i)
        Near(bone.rotQuat[i], edited[i], "bone rotation after accepting the dialog");
    Check(bone.trans[0] == 1 && bone.trans[1] == -2 && bone.trans[2] == 3 &&
              model.UndoCursor() != cursor && model.bonePhysicsState[1] && app.SceneModified(),
          "bone position, undo and edited flags");
    const float singular[] = {.5f, .5f, -.5f, .5f};
    std::copy_n(singular, 4, bone.rotQuat);
    app.SceneModified() = 0;
    const auto editedCursor = model.UndoCursor();
    reply = {IDCANCEL, {"0", "0", "0", "0", "0", "0"}};
    CheckNumeric(f, {1, -2, 3, 90, 180, 180});
    Check(std::equal(singular, singular + 4, bone.rotQuat) && model.UndoCursor() == editedCursor &&
              !app.SceneModified(),
          "cancel keeps bone pose and undo cursor");
}

void PasteBoneFrames(Fixture& f) {
    auto& app = *f.app;
    auto& model = *app.SelectedModel();
    RebuildTimelineTrackPanel(&app);
    auto& head = model.boneKeys[0];
    head.rotation[1] = 0.5f;
    head.rotation[3] = 0.8660254f;
    head.allocated = 1;
    CommandDispatch(nullptr, panel::kCopyFramesButton);
    Check(app.ClipboardCounts().bones == 1 && app.BoneClipboard()[0].frame == 0,
          "copy one bone key with a relative frame");

    app.state.currentFrame = 12;
    for (int command : {panel::kPasteButton, panel::kReversePasteButton}) {
        const int cursor = model.UndoCursor();
        CommandDispatch(nullptr, command);
        const auto& undo = model.undoRings[0].slots[model.UndoCursor()];
        Check(undo.operation == mdl::UndoOperation::BoneKeys && undo.frame == 12 &&
                  undo.recordCount > 0 && undo.bonePose && undo.keySnapshots,
              "paste captures both pose and displaced keys");
        Check(head.next != 0 && model.boneKeys[head.next].frame == 12,
              "paste inserts a key at the current frame");
        Near(model.boneKeys[head.next].rotation[1],
             command == panel::kPasteButton ? 0.5f : -0.5f, "paste rotation around Y");
        CommandDispatch(nullptr, panel::kUndoButton);
        Check(model.UndoCursor() == cursor && !head.next && app.BoneClipboard()[0].rotation[1] == 0.5f,
              "undo restores the original track and preserves the clipboard");
    }
    app.ReleaseClipboardBuffers();
}

void DeleteUnusedFrames(Fixture& f) {
    auto& app = *f.app;
    auto& model = f.LoadModel(1, 2);
    app.SetSelectedModelSlot(1);
    RegisterMorphKeyCurrent(&model, 1, 12);
    RegisterMorphKeyCurrent(&model, 1, 24);
    const auto& head = model.morphKeys[1];

    app.CameraMode() = 1;
    app.LetterKeyState(LetterKey::D) = 0;
    app.state.enterKeyState = 0;
    app.SceneModified() = 0;
    reply = {IDOK};
    CommandDispatch(nullptr, MDS_CMD_DELETE_UNUSED_FRAMES);
    Check(app.LetterKeyState(LetterKey::D) == 1, "delete unused frames sets D in camera mode");
    Check(!app.state.enterKeyState && !app.SceneModified() && !reply.visits &&
              model.morphKeys[head.next].frame == 12,
          "camera mode leaves the redundant frame in place without opening a dialog");

    app.CameraMode() = 0;
    app.LetterKeyState(LetterKey::D) = 0;
    app.EnglishUI() = 1;
    RebuildTimelineTrackPanel(&app);
    CommandDispatch(nullptr, MDS_CMD_DELETE_UNUSED_FRAMES);
    Check(app.LetterKeyState(LetterKey::D) == 1 && app.state.enterKeyState && app.SceneModified(),
          "delete unused frames sets D, Enter and the modified flag in model mode");
    Check(model.morphKeys[head.next].frame == 24 && reply.visits == 1 &&
              reply.message == L"1 point was deleted.",
          "model mode deletes the redundant frame and reports the count");
}

void DeleteMorphPanelFrames(Fixture& f) {
    auto& app = *f.app;
    const auto path = f.directory / L"expressions.pmx";
    WriteComplexModel(path);
    auto& model = f.LoadModelFile(path, 2, 3);
    Check(model.materialCount > 0 && model.materialMorphCount == model.materialCount &&
              model.materialMorphPools.base && model.materialMorphPools.additive &&
              model.materialMorphPools.multiplicative,
          "PMX allocates three morph pools with one record per material");
    app.SetSelectedModelSlot(2);
    app.CameraMode() = 0;
    RebuildTimelineTrackPanel(&app);

    const struct {
        mdl::MorphPanel panel;
        int command;
    } cases[] = {
        {mdl::MorphPanel::mouth, MDS_CMD_DELETE_MOUTH_FRAMES},
        {mdl::MorphPanel::eyebrow, MDS_CMD_DELETE_EYEBROW_FRAMES},
        {mdl::MorphPanel::eye, MDS_CMD_DELETE_EYE_FRAMES},
    };
    Check(model.morphCount == std::size(cases), "one PMX morph for each facial panel");
    auto* keys = model.morphKeys;
    for (unsigned morph = 0; morph < model.morphCount; ++morph) {
        model.morphs[morph].panel = cases[morph].panel;
        model.morphs[morph].value = 0.75f;
        for (int frame : {0, 12, 24})
            RegisterMorphKeyCurrent(&model, morph, frame);
    }

    for (unsigned morph = 0; morph < model.morphCount; ++morph) {
        const auto middle = keys[morph].next;
        const auto last = keys[middle].next;
        Check(keys[middle].frame == 12 && keys[last].frame == 24, "two registered morph keys");
        for (auto slot : {morph, middle, last})
            keys[slot].reserved[0] = 0xa5;

        reply = {IDOK};
        CommandDispatch(nullptr, cases[morph].command);
        Check(reply.visits == 1, "confirm deletion of the selected facial panel");
        for (auto slot : {morph, middle, last}) {
            const auto& key = keys[slot];
            Check(!key.frame && !key.previous && !key.next && !key.allocated &&
                      key.value == 0.0f && key.reserved[0] == 0xa5,
                  "clear the whole target chain including the last key, preserving padding");
        }
        for (unsigned other = 0; other < model.morphCount; ++other) {
            if (other == morph)
                continue;
            const auto& first = keys[keys[other].next];
            Check(first.frame == 12 && keys[first.next].frame == 24,
                  "preserve both keys on the other facial panels");
        }

        RegisterMorphKeyCurrent(&model, morph, 12);
        RegisterMorphKeyCurrent(&model, morph, 24);
        Check(keys[morph].next == middle && keys[middle].next == last &&
                  keys[middle].previous == morph && keys[last].previous == middle &&
                  keys[last].frame == 24 && !keys[last].next,
              "registration reuses both released slots and rebuilds the chain");
    }
}

void ShiftMouthFrames(Fixture& f) {
    auto& app = *f.app;
    const auto path = f.directory / L"lip-sync.pmx";
    WriteComplexModel(path, false, true, 3);
    auto& model = f.LoadModelFile(path, 3, 4);
    app.SetSelectedModelSlot(3);
    app.CameraMode() = 0;
    constexpr int mouth = 0, eye = 3;
    Check(model.morphs[mouth].type == mdl::PmxMorphType::vertex &&
              model.morphs[eye].type == mdl::PmxMorphType::uv,
          "PMX vertex and UV morphs for the lip-sync command");
    model.morphs[mouth].panel = mdl::MorphPanel::mouth;
    model.morphs[eye].panel = mdl::MorphPanel::eye;
    RebuildTimelineTrackPanel(&app);
    for (int morph : {mouth, eye}) {
        model.morphs[morph].value = 0.75f;
        for (int frame : {0, 12, 24})
            RegisterMorphKeyCurrent(&model, morph, frame);
    }
    auto* keys = model.morphKeys;
    const auto middle = keys[mouth].next;
    const auto last = keys[middle].next;
    const auto shift = [&](int button, const char* offset) {
        reply = {button};
        reply.textFields = {{panel::kShiftFramesEdit, offset}};
        CommandDispatch(nullptr, MDS_CMD_SHIFT_MOUTH_FRAMES);
        Check(reply.visits == 1, "open the mouth frame shift dialog");
        const auto& eyeKey = keys[keys[eye].next];
        Check(eyeKey.frame == 12 && keys[eyeKey.next].frame == 24,
              "leave the eye-panel UV keys at their original frames");
        Check(keys[mouth].frame == 0 && keys[mouth].value == 0.75f,
              "preserve the original frame-zero mouth pose");
    };

    shift(IDCANCEL, "5");
    Check(keys[middle].frame == 12 && keys[last].frame == 24, "cancel keeps the mouth frames");
    shift(IDOK, "5");
    Check(keys[middle].frame == 17 && keys[last].frame == 29, "shift both vertex mouth keys");
    shift(IDOK, "-17");
    Check(keys[mouth].next == last && keys[last].frame == 12 && !keys[middle].allocated &&
              !keys[middle].frame && !keys[middle].next && keys[middle].value == 0.0f,
          "drop the key shifted onto frame zero and retain its shifted successor");
    Check(keys[last].previous == middle, "the native shift keeps the surviving key's previous link");
    shift(IDOK, "-13");
    Check(!keys[mouth].next && !keys[last].frame && !keys[last].allocated,
          "release the last mouth key when it moves before frame zero");
}

void RegisterRandomBlinks(Fixture& f) {
    auto& app = *f.app;
    auto& model = f.LoadModel(4, 5);
    app.SetSelectedModelSlot(4);
    app.CameraMode() = 0;
    app.EnglishUI() = 1;
    constexpr int blink = 1;
    strcpy_s(model.morphs[blink].name, "\x82\xdc\x82\xce\x82\xbd\x82\xab"); // まばたき

    const auto registerBlinks = [&](const char* start, const char* end, unsigned seed) {
        app.state.blinkPhase = 0;
        reply = {IDOK};
        reply.textFields = {{panel::kBlinkStartEdit, start}, {panel::kBlinkEndEdit, end}};
        std::srand(seed);
        CommandDispatch(nullptr, MDS_CMD_REGISTER_BLINKING);
        Check(reply.visits == 2, "confirm the blink range and dismiss the result");
    };
    for (const char* start : {"1", "-1"}) {
        registerBlinks(start, "1", 13949);
        Check(reply.message == L"0 blinking is registerd" && !model.morphKeys[blink].next,
              "an empty unsigned frame range reports zero blinks and leaves the track empty");
    }

    const struct {
        unsigned seed;
        unsigned firstFrame;
    } cases[] = {
        {23983, 7},   // first rand() is 12821, giving an interval of 89
        {13949, 90},  // first rand() is 12822, giving an interval of 90
        {30091, 230}, // first rand() is 32767
    };
    unsigned slot = blink;
    for (const auto& sample : cases) {
        registerBlinks("0", "1", sample.seed);
        for (unsigned offset : {0u, 2u, 3u, 6u}) {
            slot = model.morphKeys[slot].next;
            const auto& key = model.morphKeys[slot];
            Check(slot && key.frame == sample.firstFrame + offset &&
                      key.value == (offset == 2 || offset == 3 ? 1.0f : 0.0f),
                  "register the four blink weights at the native frame interval");
        }
        Check(!model.morphKeys[slot].next, "register one blink for the one-frame range");
    }

    registerBlinks("2147483642", "-2147483646", 23983);
    Check(reply.message == L"2 blinking is registerd", "continue across the signed frame limit");
    for (unsigned firstFrame : {2147483649u, 2147483761u}) {
        for (unsigned offset : {0u, 2u, 3u, 6u}) {
            slot = model.morphKeys[slot].next;
            Check(slot && model.morphKeys[slot].frame == firstFrame + offset,
                  "keep all four frame numbers of each blink above the signed limit");
        }
    }
    Check(!model.morphKeys[slot].next && app.LastRegisteredFrame() == model.morphKeys[slot].frame,
          "finish the last blink and update the timeline end");
}

void DeleteLightKeys(Fixture& f) {
    auto& app = *f.app;
    app.CameraMode() = 1;
    app.CurrentFrame() = 0;
    for (unsigned frame : {0u, 12u, 24u})
        Check(RegisterLightKey(&app, {frame, {1, -0.5f, -1}, {0.25f, 0.5f, 0.75f}}),
              "register a light key");

    auto* keys = app.LightKeys();
    auto& head = keys[0];
    auto& middle = keys[head.next];
    const auto last = middle.next;
    head.selected = 0;
    keys[last].selected = 0;
    middle.reserved1[0] = 0xa5;
    CommandDispatch(nullptr, panel::kDeleteFramesButton);
    Check(head.next == last && keys[last].frame == 24 && keys[last].previous == 0,
          "deleting the middle light key reconnects its neighbours");
    Check(!middle.frame && !middle.selected && !middle.previous && !middle.next &&
              middle.reserved1[0] == 0xa5,
          "release the deleted light key without changing its padding");
    for (int i = 0; i < 3; ++i)
        Check(middle.color[i] == 0.0f && middle.direction[i] == 0.0f,
              "clear every color and direction component of the deleted light key");

    head.selected = 1;
    CommandDispatch(nullptr, panel::kDeleteFramesButton);
    Check(!head.selected && !head.next && head.direction[0] == -0.5f &&
              head.direction[1] == -1.0f && head.direction[2] == 0.5f,
          "deleting frame zero restores the default light direction");
    for (float color : head.color)
        Check(color == 0.602f, "deleting frame zero restores the default light color");
}

void DeleteSelfShadowKeys(Fixture& f) {
    auto& app = *f.app;
    app.CameraMode() = 1;
    app.CurrentFrame() = 0;
    for (std::uint8_t effectFlag : {0, 0xff}) {
        f.renderer->standardEffectAvailable = effectFlag;
        const std::uint8_t expectedMode = effectFlag != 0;
        const std::uint8_t sceneMode = effectFlag ? 0 : 2;
        app.SelfShadowMode() = sceneMode;
        auto& head = app.ShadowKeys()[0];
        head.mode = sceneMode;
        head.distance = 0.125f;
        Check(RegisterSelfShadowKey(&app, {24, 2, {}, 0.25f}) && head.next != 0,
              "register a selected self-shadow key at frame 24");
        const auto& key = app.ShadowKeys()[head.next];
        CommandDispatch(nullptr, panel::kDeleteFramesButton);
        Check(key.frame == 0 && !key.previous && !key.next && !key.selected &&
                  key.mode == expectedMode && key.distance == 0.01125f,
              "deleting a nonzero self-shadow key restores the renderer default");
        Check(!head.next && head.mode == sceneMode && head.distance == 0.125f,
              "deleting frame 24 preserves the unselected frame zero payload");

        head.selected = 1;
        CommandDispatch(nullptr, panel::kDeleteFramesButton);
        Check(!head.selected && head.mode == expectedMode && head.distance == 0.01125f &&
                  app.SelfShadowMode() == head.mode,
              "deleting frame zero restores the renderer default on the track and in the panel");
        f.Save(L"shadow-delete.pmm");
        f.renderer->standardEffectAvailable = !effectFlag;
        f.Reload(L"shadow-delete.pmm");
        const auto& saved = app.ShadowKeys()[0];
        Check(saved.mode == expectedMode && saved.distance == 0.01125f && !saved.next,
              "PMM restores the saved frame zero even on a renderer with the opposite capability");
    }
}

void RegisterTypedSelfShadowDistance(Fixture& f) {
    auto& app = *f.app;
    app.CameraMode() = 1;
    app.CurrentFrame() = 0;
    app.CameraKeys()[0].selected = app.LightKeys()[0].selected = 1;
    app.GravityKeys()[0].selected = 1;
    auto& accessory = app.AccessoryKeys(mdl::kAccessorySlotCount - 1)[mdl::kTimelineKeyCapacity - 1];
    accessory.selected = 1;
    SetDlgItemTextA(f.window, panel::kSelfShadowRangeEdit, "0.4");
    CommandDispatch(nullptr, MAKEWPARAM(panel::kRegisterSelfShadowButton, BN_CLICKED));
    constexpr float expected = 0x1.999566p-4f;
    Check(app.ShadowDistance() == expected && app.ShadowKeys()[0].distance == expected,
          "register reads the typed self-shadow distance into the scene and keyframe");
    Check(app.ShadowKeys()[0].selected && !app.CameraKeys()[0].selected &&
              !app.LightKeys()[0].selected && !app.GravityKeys()[0].selected && !accessory.selected,
          "self-shadow registration clears selection across all global and accessory tracks");

    app.SelfShadowMode() = 2;
    for (int frame : {30, 12}) {
        app.CurrentFrame() = frame;
        SetDlgItemTextA(f.window, panel::kSelfShadowRangeEdit, frame == 12 ? "9999.999" : "1250");
        CommandDispatch(nullptr, MAKEWPARAM(panel::kRegisterSelfShadowButton, BN_CLICKED));
    }
    f.Save(L"shadow-register.pmm");
    f.Reload(L"shadow-register.pmm");
    const auto* keys = app.ShadowKeys();
    Check(keys[0].distance == expected && keys[0].next == 2 &&
              keys[2].frame == 12 && keys[2].previous == 0 && keys[2].next == 1 &&
              keys[1].frame == 30 && keys[1].previous == 2 && keys[1].next == 0,
          "PMM preserves slot order and both links for out-of-order self-shadow registration");
    Check(keys[2].mode == 2 && keys[2].distance == 0x1.a36e2ep-24f && keys[1].distance == 0.0875f,
          "PMM preserves the exact range from the seven-character self-shadow input");
}

void ClearsUnloadedBackgroundPaths(Fixture& f) {
    auto& app = *f.app;
    wcscpy_s(app.AviBackgroundPath(), 256, L"stale.avi");
    wcscpy_s(app.PictureBackgroundPath(), 256, L"stale.png");
    f.Save(L"background-paths.pmm");
    Check(app.AviBackgroundPath()[0] == L'\0' && app.PictureBackgroundPath()[0] == L'\0',
          "saving clears the filenames of unloaded backgrounds");

    app.AviBackgroundEnabled() = 1;
    wcscpy_s(app.AviBackgroundPath(), 256, L"previous.avi");
    f.Reload(L"background-paths.pmm");
    Check(app.AviBackgroundEnabled() == 0 && app.AviBackgroundPath()[0] == L'\0',
          "loading resets the previous AVI background");
}

void CameraPerspective(Fixture& f) {
    for (unsigned char disabled : {0, 1}) {
        f.app->state.cameraPerspective = disabled;
        f.app->CameraKeys()[0].perspective = disabled;
        f.Save(L"perspective.pmm");
        CheckDlgButton(f.window, panel::kPerspectiveCheckbox, disabled);
        f.Reload(L"perspective.pmm");
        Check(f.app->state.cameraPerspective == disabled &&
                  IsDlgButtonChecked(f.window, panel::kPerspectiveCheckbox) == !disabled,
              "PMM perspective checkbox is checked when the stored flag is zero");
    }
}

void DeleteParentModel(Fixture& f) {
    auto& app = *f.app;
    auto& parent = *app.ModelSlot(0);
    auto& child = *app.ModelSlot(7);
    parent.comboSelIndex2 = 1;
    child.comboSelIndex2 = 0;
    auto& binding = child.boneOrderTable[0];
    binding.linkedModel = 0;
    binding.linkedBone = 3;
    binding.windowStart = 5;
    binding.windowEnd = 30;
    auto& last = mdl::SelectorStates(child.displayKeys[mdl::kDisplayKeyCapacity - 1])[0];
    last = {0, 3};
    auto& camera = app.CameraKeys()[mdl::kTimelineKeyCapacity - 1];
    camera.parentModel = 0;
    camera.parentBone = 3;
    auto& attachment = app.AccessoryKeys(3)[mdl::kTimelineKeyCapacity - 1];
    attachment.parentModel = 0;
    attachment.parentBone = 3;
    attachment.visible = 1;
    app.SetSelectedModelSlot(0);
    app.CameraMode() = 0;
    f.Pick(panel::kMainComboModel, parent.comboSelIndex);
    reply = {IDCANCEL};
    CommandDispatch(nullptr, panel::kDeleteModelButton);
    Check(reply.visits == 1 && app.ModelSlot(0) == &parent && binding.linkedModel == 0 &&
              camera.parentModel == 0 && attachment.visible,
          "cancelling deletion leaves model and parents intact");

    reply = {IDOK};
    CommandDispatch(nullptr, panel::kDeleteModelButton);
    Check(reply.visits == 1 && !app.ModelSlot(0) && app.ModelSlot(7) == &child &&
              child.comboSelIndex == 1 && child.comboSelIndex2 == 0,
          "removal preserves sparse slots and compacts the two ranks independently");
    Check(binding.linkedModel == -1 && binding.linkedBone == 0 && binding.windowStart == 5 &&
              binding.windowEnd == 30 && last.modelIndex == -1 && last.boneIndex == 0 &&
              mdl::SelectorStates(child.displayKeys[3])[0].modelIndex == 7,
          "removal clears matching live and unlinked parent records only");
    Check(app.CameraParentModel() == -1 && app.CameraParentBone() == 0 &&
              camera.parentModel == -1 && camera.parentBone == 0,
          "removal clears camera and final camera key");
    Check(app.AccessorySlot(3)->parentModel == -1 && app.AccessorySlot(3)->parentBone == 0 &&
              attachment.parentModel == -1 && attachment.parentBone == 3 && !attachment.visible,
          "removal detaches accessory and hides its last key while retaining its bone number");
    auto& replacement = f.LoadModel(0, 2);
    Check(&replacement == app.ModelSlot(0) && last.modelIndex == -1 && camera.parentModel == -1 &&
              attachment.parentModel == -1 && !attachment.visible,
          "reusing a model slot cannot revive old bindings");
}

void ModelMigration(Fixture& f) {
    const auto path = f.directory / L"complex.pmx";
    WriteComplexModel(path);
    auto& first = f.LoadModelFile(path, 0, 1);
    auto& second = f.LoadModel(7, 2);
    strcpy_s(first.boneTable[1].name, "old-hip");
    std::swap(first.boneTable[2].name, first.boneTable[3].name);
    std::swap(first.morphs[1].name, first.morphs[2].name);
    first.selectedBone = 2;
    first.morphKeys[1].value = .375f;
    Check(first.ikChainCount && first.boneOrderCount, "fixture has IK and parent selectors");
    first.displayKeys[0].next = 2;
    auto& key = first.displayKeys[2];
    key.frame = 15;
    key.allocated = 1;
    mdl::IkStates(key)[0] = 0;
    mdl::SelectorStates(key)[0] = {7, 1};
    second.displayKeys[0].next = 3;
    second.displayKeys[3].frame = 23;
    second.displayKeys[3].allocated = 1;
    mdl::SelectorStates(second.displayKeys[3])[0] = {7, 1};
    second.frameRegistrationSelection = 4;
    mdl::SelectorStates(second.displayKeys[0])[0] = {0, 1};
    f.app->CameraMode() = 1;
    f.app->CameraKeys()[0].distance = -27;
    f.app->CameraKeys()[0].parentModel = 0;
    f.app->CameraKeys()[0].parentBone = 2;
    f.app->CameraParentModel() = 0;
    f.app->CameraParentBone() = 2;
    const auto mesh = f.directory / L"parented.x";
    WriteAccessory(mesh);
    auto& accessory = AddFixtureAccessory(f, 3, mesh, "parented");
    accessory.parentModel = 0;
    accessory.parentBone = 2;
    accessory.visible = 1;
    f.app->SelectedAccessorySlot() = 3;
    f.Pick(panel::kAccessoryCombo, 0);
    RegisterAccessoryKey(f.app.get(), 24, 3);
    f.Save(L"skip.pmm");

    const auto backup = f.directory / L"stored.pmx";
    std::filesystem::rename(path, backup);
    constexpr int fit = 687, skipMissing = 688, cancelMissing = 689;
    constexpr int skipMismatch = 689, cancelMismatch = 690;
    for (int button : {skipMissing, skipMismatch}) {
        if (button == skipMismatch)
            std::filesystem::rename(backup, path);
        reply = {button == skipMissing ? cancelMissing : cancelMismatch};
        wcscpy_s(f.app->EnvFileName(), 256, (f.directory / L"skip.pmm").c_str());
        LoadSceneFile(*f.app);
        Check(reply.visits == 1 && !f.app->ModelSlot(0) && !f.app->ModelSlot(7) &&
                  f.app->CameraKeys() && f.app->CameraKeys()[0].parentModel == -1,
              "cancel migration resets the scene before loading the next model");

        reply = {button};
        f.Reload(L"skip.pmm");
        Check(reply.visits == 1 && !f.app->ModelSlot(0) && f.app->ModelSlot(7),
              "skip first model and read second model");
        Check(f.app->CameraParentModel() == -1 && f.app->CameraParentBone() == 0,
              "a skipped parent model detaches the active camera");
        const auto* object = f.app->AccessorySlot(3);
        const auto* keys = f.app->AccessoryKeys(3);
        const auto& attached = keys[keys[0].next];
        Check(object && object->parentModel == -1 && object->parentBone == 0 &&
                  attached.frame == 24 && attached.parentModel == -1 &&
                  attached.parentBone == 2 && !attached.visible,
              "skip detaches the accessory and hides its key without dropping its bone number");
        const auto& survivor = *f.app->ModelSlot(7);
        const auto& sparse = survivor.displayKeys[3];
        const auto& parent = mdl::SelectorStates(sparse)[0];
        Check(survivor.displayKeys[0].next == 3 && sparse.frame == 23 && sparse.allocated &&
                  parent.modelIndex == 7 && parent.boneIndex == 1,
              "read the surviving model's sparse display key and parent");
        Check(survivor.frameRegistrationSelection == 4, "read registration for surviving slot");
        Near(f.app->CameraKeys()[0].distance, -27, "read camera track after skipped model");
        Check(f.app->CameraKeys()[0].parentModel == -1 &&
                  mdl::SelectorStates(survivor.displayKeys[0])[0].modelIndex == -1,
              "skipping removes camera and external parent references");
    }

    reply = {fit};
    f.Reload(L"skip.pmm");
    Check(reply.visits == 1 && f.app->ModelSlot(0) && f.app->ModelSlot(7),
          "fit the saved animation to the replacement model");
    const auto& fitted = *f.app->ModelSlot(0);
    const auto* object = f.app->AccessorySlot(3);
    const auto* keys = f.app->AccessoryKeys(3);
    const auto& attached = keys[keys[0].next];
    Check(object && object->parentModel == 0 && object->parentBone == 3 &&
              attached.frame == 24 && attached.parentModel == 0 && attached.parentBone == 3 &&
              attached.visible, "fit remaps live and keyed accessory parents by bone name");
    Check(f.app->CameraParentModel() == 0 && f.app->CameraParentBone() == 3,
          "fit remaps the active camera's parent bone");
    Check(fitted.selectedBone == 3 && f.app->CameraKeys()[0].parentModel == 0 &&
              f.app->CameraKeys()[0].parentBone == 3,
          "fit remaps the selected bone and the camera by name");
    Near(fitted.morphKeys[2].value, .375f, "fit remaps morph keys by name");
    const auto& missing = mdl::SelectorStates(f.app->ModelSlot(7)->displayKeys[0])[0];
    Check(missing.modelIndex == 0 && missing.boneIndex == 0,
          "a removed parent bone falls back to the root");
    Check(fitted.displayKeys[0].next == 2 && !mdl::IkStates(fitted.displayKeys[2])[0],
          "fit preserves sparse IK switches");
}

std::wstring MessageBoxText(const wchar_t* japanese) {
    char sjis[512];
    wchar_t displayed[512];
    Check(WideCharToMultiByte(932, 0, japanese, -1, sjis, sizeof sjis, nullptr, nullptr) &&
              MultiByteToWideChar(CP_ACP, 0, sjis, -1, displayed,
                                  static_cast<int>(std::size(displayed))),
          "decode the Shift-JIS message for the current Windows code page");
    return displayed;
}

void FullKeyTracks(HWND window) {
    auto app = std::make_unique<MMDApp>();
    app->MainWindow() = window;
    mdl::AccessoryRecord accessory{};
    std::vector<mdl::AccessoryKey> accessoryKeys(mdl::kTimelineKeyCapacity);
    std::vector<mdl::SelfShadowKey> shadowKeys(mdl::kTimelineKeyCapacity);
    std::vector<mdl::CameraKey> cameraKeys(mdl::kTimelineKeyCapacity);
    app->AccessorySlot(0) = &accessory;
    app->AccessoryKeys(0) = accessoryKeys.data();
    app->ShadowKeys() = shadowKeys.data();
    app->CameraKeys() = cameraKeys.data();
    const auto fill = [](auto& keys) {
        for (unsigned i = 0; i < keys.size(); ++i) {
            keys[i].frame = 2 * i;
            keys[i].previous = i == 0 ? 0 : i - 1;
            keys[i].next = i + 1 < keys.size() ? i + 1 : 0;
        }
    };
    fill(accessoryKeys);
    fill(shadowKeys);
    fill(cameraKeys);
    const auto lastFrame = shadowKeys.back().frame;
    app->LastRegisteredFrame() = lastFrame;
    for (bool english : {false, true}) {
        app->EnglishUI() = english;
        const auto caption = english ? L"register frame" : MessageBoxText(L"ﾌﾚｰﾑ登録");
        const auto message = english
            ? L"You cannot regist over 10000point.\nPlease execute 'delete unused frame'"
            : MessageBoxText(L"登録ポイント数が10000個を越えました\nこれ以上の登録は行えません\n"
                             L"「ﾌﾚｰﾑ編集」の「不要ﾌﾚｰﾑ削除」を実行して下さい");
        std::wstring cameraMessage = message;
        cameraMessage.replace(cameraMessage.find(L"10000"), 5, std::to_wstring(mdl::kBoneKeyCapacity));
        for (int frame : {1, static_cast<int>(lastFrame + 1)}) {
            reply = {IDOK};
            RegisterCameraState(app.get(), frame);
            Check(reply.visits == 1 && reply.caption == caption && reply.message == cameraMessage,
                  "manual camera registration shows the architecture-specific bone limit");
            reply = {IDOK};
            mdl::CameraClipboardRecord camera{};
            camera.frame = frame;
            Check(!RegisterCameraKey(app.get(), camera) && reply.visits == 1 &&
                      reply.caption == caption && reply.message == message,
                  "pasting a camera key shows the actual camera capacity");
            reply = {IDOK};
            RegisterAccessoryKey(app.get(), frame, 0);
            Check(reply.visits == 1 && reply.caption == caption && reply.message == message,
                  "full accessory track shows the native localized warning");
            reply = {IDOK};
            RegisterSelfShadowState(app.get(), frame);
            Check(reply.visits == 1 && reply.caption == caption && reply.message == message,
                  "full self-shadow track shows the native localized warning");
        }
    }
    Check(app->LastRegisteredFrame() == lastFrame && accessoryKeys.back().next == 0 &&
              shadowKeys.back().next == 0 && cameraKeys.back().next == 0,
          "failed registrations preserve the timeline end");
    reply = {IDOK};
    RegisterAccessoryKey(app.get(), lastFrame, 0);
    RegisterSelfShadowState(app.get(), lastFrame);
    RegisterCameraState(app.get(), lastFrame);
    Check(reply.visits == 0 && accessoryKeys.back().selected && shadowKeys.back().selected &&
              cameraKeys.back().selected,
          "an existing key can still be overwritten on a full track");
}

void LegacyChainRecovery(Fixture& f) {
    const auto path = f.directory / L"legacy.pmd";
    WriteModel(path);
    for (auto broken : {BrokenLegacyChain::Display, BrokenLegacyChain::Bone}) {
        const bool display = broken == BrokenLegacyChain::Display;
        const wchar_t* scene = display ? L"display-link.pmm" : L"bone-link.pmm";
        WriteLegacyScene(f.directory / scene, path, broken);
        reply = {IDOK};
        f.Reload(scene);
        const wchar_t* message =
            display
                ? L"\"loop\"モデル、\"表示･IK･外親\"のフレームデータに異常が見つかりました\n\n"
                  L"異常な\"表示･IK･外親\"フレーム（フレーム番号12以降）を削除します\n"
                  L"申し訳ありませんが、loopモデルの12フレーム以降の\"表示･IK\"を再度設定し直して下さい"
                : L"\"loop\"モデル、ボーン\"child\"のフレームデータに異常が見つかりました\n\n"
                  L"異常なフレーム(フレーム番号24以降)を削除します\n"
                  L"24フレーム以降のchildのモーションを再度設定し直して下さい";
        Check(reply.visits == 1 && reply.message == MessageBoxText(message) &&
                  reply.caption ==
                      MessageBoxText(display ? L"表示･IK･外親データ異常" : L"セーブデータの異常"),
              "show the original warning with the last consistent frame and names");

        const auto checkTracks = [&] {
            const auto* model = f.app->ModelSlot(0);
            Check(model && model->displayKeys[0].next == 1 && model->displayKeys[1].frame == 12 &&
                      model->displayKeys[1].previous == 0 && model->displayKeys[1].next == 0,
                  "keep the display chain through frame 12");
            Check(model->boneKeys[1].next == 2 && model->boneKeys[2].previous == 1 &&
                      model->boneKeys[2].frame == 24 && model->boneKeys[2].next == 0 &&
                      model->boneKeys[2].position[0] == 2.5f,
                  "keep the child bone chain and its pose through frame 24");
        };
        checkTracks();
        const auto* model = f.app->ModelSlot(0);
        Check((display ? model->displayKeys[2].frame : model->boneKeys[3].frame) == 48,
              "unlink the inconsistent record without clearing its data");
        f.Save(L"recovered.pmm");
        reply = {IDOK};
        f.Reload(L"recovered.pmm");
        Check(reply.visits == 0, "the saved v2 scene reopens without a warning");
        checkTracks();
    }
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    HMODULE resources =
        argc == 2 ? LoadLibraryExW(argv[1], nullptr,
                                   LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE)
                  : nullptr;
    if (!resources)
        return 1;
    HHOOK hook = SetWindowsHookExW(WH_CBT, AnswerDialog, nullptr, GetCurrentThreadId());
    if (!hook)
        return 1;
    int result = 0;
    try {
        {
            Fixture f(true);
            Check(f.ready, "scene fixture");
            f.app->HInstance() = resources;
            EdgeColorPalette(f);
            GroundShadowColor(f);
            CameraInput(f);
            BoneInput(f);
            PasteBoneFrames(f);
            DeleteSelfShadowKeys(f);
            DeleteLightKeys(f);
            DeleteUnusedFrames(f);
            DeleteMorphPanelFrames(f);
            ShiftMouthFrames(f);
            RegisterRandomBlinks(f);
            FullKeyTracks(f.window);
        }
        Fixture f(true);
        Check(f.ready, "PMM fixture");
        f.app->HInstance() = resources;
        RegisterTypedSelfShadowDistance(f);
        ClearsUnloadedBackgroundPaths(f);
        CameraPerspective(f);
        ModelMigration(f);
        DeleteParentModel(f);
        LegacyChainRecovery(f);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        result = 1;
    }
    UnhookWindowsHookEx(hook);
    FreeLibrary(resources);
    return result;
}
