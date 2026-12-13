// PMM 0001 stores model names up front and appends newer settings in optional sections.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikudancestudio/menu_commands.h"
#include <Windows.h>
#include <commdlg.h>
#include <commctrl.h>
#include <btBulletDynamicsCommon.h>
#include <cmath>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <io.h>

#include "mikudancestudio/accessory_layout.hpp"
#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/model_file_filter.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/scene_ownership.hpp"
#include "mikudancestudio/panel_controls.hpp"

// Shared PMM record readers, the Rd helper and the byte-identical halves of
// the loader string tables live here (see the header comment for the
// v1/v2 parameterization points).
#include "pmm_io_common.hpp"

#pragma comment(lib, "avifil32.lib")

namespace mikudancestudio {

using namespace pmm_io;

namespace {

// flt_52A1D8 (0x3C3851EC = 0.01125f) - the float the original seeds into
// A0D2C/selfShadowDistance at 0x45934D.  C++17 has no std::bit_cast; MSVC's
// __builtin_bit_cast is accepted in constant expressions, so the
// static_assert pins the literal to the original .rdata bit pattern.
constexpr float kSelfShadowDistanceDefault = 0.01125f;
static_assert(__builtin_bit_cast(std::uint32_t, kSelfShadowDistanceDefault) == 0x3C3851ECu,
              "flt_52A1D8 bit-exact");

// Porting-era trace under MIKUDANCESTUDIO_PMM_TRACE_DIR (CMake option
// MIKUDANCESTUDIO_DIAG, default OFF); the OFF stub keeps the call sites
// valid and inlines away to nothing.
#ifdef MIKUDANCESTUDIO_DIAG
void LogV1Stage(const char* stage, long pos, std::int32_t a = 0, std::int32_t b = 0) {
    const char* dir = std::getenv("MIKUDANCESTUDIO_PMM_TRACE_DIR");
    if (dir == nullptr || dir[0] == '\0')
        return;
    char p[MAX_PATH];
    sprintf_s(p, "%s\\pmm_v1_load.log", dir);
    FILE* stream = nullptr;
    if (fopen_s(&stream, p, "ab") != 0 || stream == nullptr)
        return;
    fprintf(stream, "stage=%s file_pos=%ld a=%ld b=%ld\r\n", stage, pos, static_cast<long>(a),
            static_cast<long>(b));
    fclose(stream);
}
#else
inline void LogV1Stage(const char*, long, std::int32_t = 0, std::int32_t = 0) {
}
#endif

const char kJpModelFailFmt[] = "%s\x82\xCC\x83\x82\x83\x66\x83\x8B\x83t\x83@\x83\x43\x83"
                               "\x8B\x82\xAA\x8C\xA9\x82\xC2\x82\xA9\x82\xE8\x82\xDC\x82"
                               "\xB9\x82\xF1\x0A\x0A\x83\x82\x83\x66\x83\x8B\x83t\x83@\x83"
                               "\x43\x83\x8B\x82\xCC\x8F\xEA\x8F\x8A\x82\xF0\x8Ew\x92\xE8"
                               "\x82\xB5\x82\xC4\x89\xBA\x82\xB3\x82\xA2\x0A\x0A(\x83|\x83"
                               "\x8A\x83S\x83\x93\x92\xB8\x93_\x90\x94\x82\xE2\x83{\x81["
                               "\x83\x93\x8D\x5C\x91\xA2\x81\x41\x95\x5C\x8F\xEE\x82\xCC"
                               "\x8E\xED\x97\xDE\x93\x99\x91S\x82\xAD\x93\xAF\x82\xB6\x83"
                               "\x82\x83\x66\x83\x8B\x83t\x83@\x83\x43\x83\x8B\x82\xC5\x82"
                               "\xC8\x82\xA2\x82\xC6\x0A\x93\xC7\x82\xDD\x8D\x9E\x82\xDD"
                               "\x83G\x83\x89\x81[\x82\xAA\x94\xAD\x90\xB6\x82\xB5MMD\x82"
                               "\xAA\x8B\xAD\x90\xA7\x8FI\x97\xB9\x82\xB7\x82\xE9\x89\xC2"
                               "\x94\x5C\x90\xAB\x82\xAA\x82\xA0\x82\xE8\x82\xDC\x82\xB7"
                               "\x82\xCC\x82\xC5\x92\x8D\x88\xD3\x82\xB5\x82\xC4\x89\xBA"
                               "\x82\xB3\x82\xA2)"; // 0x52DE00
struct PmmV1LoadContext {
    MMDApp* s;
    HWND main;
    PathResolutionWorkspace* paths;
    D3DRenderer* wrap;
    mdl::ModelRecord** slots;
    mdl::AccessoryRecord** accs;
    char text[0x100];        // name/EM_REPLACESEL scratch
    char box[0x3E8];         // 1000-byte message-box text (0x459994)
    char mbPath[0x100];      // accessory/background path scratch
    wchar_t widePath[0x100]; // model path
    wchar_t ofnFile[0x100];  // GetOpenFileName buffer
    wchar_t ofnTitle[0x100];
    explicit PmmV1LoadContext(MMDApp* app)
        : s(app), main(reinterpret_cast<HWND>(app->Hwnd())), paths(&app->PathWorkspace()),
          wrap(app->Renderer()), slots(app->ModelSlots()), accs(app->AccessorySlots()) {}
};

// ---- 0x45916D..0x459630: dispose + scene-state reset + menu/checkbox
// reset + AVI teardown + header-field reads + UI clear run -------------
static void LoadSceneV1_DisposeAndHeader(PmmV1LoadContext& ctx, int fd) {
    auto* const s = ctx.s;
    HWND const main = ctx.main;
    char* const text = ctx.text;

    // ---- dispose models + tracks + accessories (0x45916D..0x459257) ------
    ReleaseSceneModels(*s);          // 0x45916D
    ReleaseGlobalTimelineTracks(*s); // 0x459196
    ReleaseAccessoriesAndTracks(*s); // 0x459221
    // ---- scene-state reset run (0x45922D..0x4592F5) ----------------------
    s->state.accessoryRenderSplitOrder = 0;
    s->SelectGlobalTimelineTrack(GlobalTimelineTrack::Camera);
    s->state.mainModelComboSelection = 0;
    s->state.cameraParentModel = -1;
    s->state.cameraParentBone = 0;
    s->state.cameraAttachmentBasis[14] = 0;    // 0xA0470
    s->state.cameraAttachmentBasis[13] = 0;    // 0xA046C
    s->state.cameraAttachmentBasis[12] = 0.0f; // 0xA0468
    s->state.cameraAttachmentBasis[11] = 0.0f; // 0xA0464
    s->state.cameraAttachmentBasis[9] = 0.0f;  // 0xA045C
    s->state.cameraAttachmentBasis[8] = 0.0f;  // 0xA0458
    s->state.cameraAttachmentBasis[7] = 0.0f;  // 0xA0454
    s->state.cameraAttachmentBasis[6] = 0.0f;  // 0xA0450
    s->state.cameraAttachmentBasis[4] = 0.0f;  // 0xA0448
    s->state.cameraAttachmentBasis[3] = 0.0f;  // 0xA0444
    s->state.cameraAttachmentBasis[2] = 0.0f;  // 0xA0440
    s->state.cameraAttachmentBasis[1] = 0.0f;  // 0xA043C
    s->state.cameraAttachmentBasis[15] = 1.0f; // 0xA0474
    s->state.cameraAttachmentBasis[10] = 1.0f; // 0xA0460
    s->state.cameraAttachmentBasis[5] = 1.0f;  // 0xA044C
    s->state.cameraAttachmentBasis[0] = 1.0f;  // 0xA0438
    s->state.followCameraEnabled = 0;          // 0x9ED98
    // ---- menu/checkbox reset (0x4592F6..0x45933F) ------------------------
    CheckMenuItem(GetMenu(main), MDS_CMD_TOGGLE_CAMERA_TRACKING, 0);                 // 0x459316
    SendMessageA(GetDlgItem(main, panel::kFollowCameraCheckbox), BM_SETCHECK, 0, 0); // 0x45933A

    s->state.selfShadowDistance = kSelfShadowDistanceDefault; // 0x45934D
    s->state.selfShadowMode = 0;                              // 0x45935C

    // ---- AVI teardown trio (0x459369..0x45939D) --------------------------
    if (s->AviFrameReader() != nullptr) {
        AVIStreamGetFrameClose(s->AviFrameReader());
        s->AviFrameReader() = nullptr;
    }
    if (s->AviStream() != nullptr) {
        AVIStreamRelease(s->AviStream());
        s->AviStream() = nullptr;
    }
    if (s->AviFile() != nullptr) {
        AVIFileRelease(s->AviFile());
        s->AviFile() = nullptr;
    }
    // v1 additionally clears the AVI gate dword before clearing the path.
    s->AviBackgroundEnabled() = 0;                  // 0x4593A8
    swprintf_s(s->AviBackgroundPath(), 0x100, L""); // 0x4593C7

    if (s->AviBackgroundTexture() != nullptr) { // 0x4593DC
        s->AviBackgroundTexture()->Release();
        s->AviBackgroundTexture() = nullptr;
    }

    // ---- header-field reads (0x4593F9..0x459501) -------------------------
    Rd(fd, &s->state.renderW, 4); // 0x4593F9
    Rd(fd, &s->state.renderH, 4); // 0x45940C
    {
        std::int32_t editFlag = 0;
        Rd(fd, &editFlag, 4); // 0x459420
        // v1: no A0D3C variant - the flag lands in A06C8 only when the
        // accessory column is hidden (A0D38 == 0).
        if (s->state.floatingWindow == 0)
            s->state.sidebarWidth = editFlag; // 0xA06C8
    }
    Rd(fd, &s->state.cameraFov, 4); // 0x459449
    // v1 reads SIX option bytes (0x2F8..0x2FD), one less than v2; the
    // Ghidra merge of the 5th/6th read hides one (calls 0x459455..0x4594FC).
    for (int f = 0; f < 6; ++f) {
        unsigned char b = 0;
        Rd(fd, &b, 1);                         // 0x459455..
        s->UiOptionFlag(f) = (b == 1) ? 1 : 0; // 0x2F8..2FD
    }
    strcpy_s(text, 0x100, ""); // 0x459526

    // ---- UI clear run (0x45953F..0x459630) -------------------------------
    for (int id = panel::kAccPosXEdit; id <= panel::kAccScaleEdit; ++id) { // 0x1DE..0x1E4 edits
        HWND item = GetDlgItem(main, id);
        const int len = GetWindowTextLengthA(item);
        SendMessageA(item, EM_SETSEL, 0, len);
        SendMessageA(item, EM_REPLACESEL, 0, reinterpret_cast<LPARAM>(text));
    }
    SendMessageA(GetDlgItem(main, panel::kShadowCheckbox), BM_SETCHECK, 0, 0);   // 0x4595A8
    SendMessageA(GetDlgItem(main, panel::kAddBlendCheckbox), BM_SETCHECK, 0, 0); // 0x4595C2
    SendMessageA(GetDlgItem(main, panel::kAccessoryAddBlendCheckbox), BM_SETCHECK, 0,
                 0);                                                            // 0x4595DC
    CheckMenuItem(GetMenu(main), MDS_CMD_TOGGLE_GROUND_SHADOW_TRANSPARENCY, 0); // 0x4595F3
    EnableMenuItem(GetMenu(main), MDS_CMD_MODEL_DRAW_ORDER, 1);                 // 0x45960E
    EnableMenuItem(GetMenu(main), MDS_CMD_MODEL_CALCULATION_ORDER, 1);          // 0x459629
}

// ---- 0x45964A..0x459841: 9ED9A=0, slot byte, model count, combo resets
// + the per-model 20-byte name pre-pass; returns the model count ------
static unsigned char LoadSceneV1_ModelPrePass(PmmV1LoadContext& ctx, int fd) {
    auto* const s = ctx.s;
    HWND const main = ctx.main;
    char* const text = ctx.text;

    // ---- model count / combo resets (0x45964A..0x45979E) ----------------
    s->state.projectedShadowBlendEnabled = 0; // 0x459640
    Rd(fd, &s->SelectedModelSlot(), 1);       // 0x45964A
    unsigned char modelCount = 0;
    Rd(fd, &modelCount, 1); // 0x45965B

    SendMessageA(GetDlgItem(main, panel::kMainComboModel), CB_RESETCONTENT, 0, 0); // 0x459675
    if (s->EnglishUI() == 0)
        SendMessageW(GetDlgItem(main, panel::kMainComboModel), CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(kWCamLight)); // 0x4596BA
    else
        SendMessageA(GetDlgItem(main, panel::kMainComboModel), CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>("camera/light/accessory"));
    SendMessageA(GetDlgItem(main, panel::kMainComboGround), CB_RESETCONTENT, 0, 0); // 0x4596D8
    if (s->EnglishUI() == 0)
        SendMessageW(GetDlgItem(main, panel::kMainComboGround), CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(kWGround)); // 0x45971D
    else
        SendMessageA(GetDlgItem(main, panel::kMainComboGround), CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>("ground"));
    SendMessageA(GetDlgItem(main, panel::kMainComboNormal), CB_RESETCONTENT, 0, 0); // 0x45973B
    if (s->EnglishUI() == 0)
        SendMessageW(GetDlgItem(main, panel::kMainComboNormal), CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(kWNashi)); // 0x459780
    else
        SendMessageA(GetDlgItem(main, panel::kMainComboNormal), CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(kNon));
    SendMessageA(GetDlgItem(main, panel::kBoneRegisterCombo), CB_RESETCONTENT, 0, 0); // 0x45979E

    // per-model 20-byte name pre-pass (0x4597C6..0x459841)
    for (unsigned char i = 0; i < modelCount; ++i) {
        Rd(fd, text, 0x14); // 0x4597C6
        SendMessageA(GetDlgItem(main, panel::kMainComboModel), CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(text));
        SendMessageA(GetDlgItem(main, panel::kMainComboGround), CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(text));
        SendMessageA(GetDlgItem(main, panel::kMainComboNormal), CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(text));
    }
    return modelCount;
}

// ---- 0x459861..0x45A6B4: one per-model record - allocate/init, load
// the PMD (MessageBoxA + GetOpenFileNameW retry; cancel aborts), then
// the direct-index state load.  Returns false after AbortV1Load ran.
static bool LoadSceneV1_ModelBlock(PmmV1LoadContext& ctx, int fd) {
    auto* const s = ctx.s;
    HWND const main = ctx.main;
    PathResolutionWorkspace& paths = *ctx.paths;
    D3DRenderer* const wrap = ctx.wrap;
    mdl::ModelRecord** const slots = ctx.slots;
    char* const box = ctx.box;
    char* const mbPath = ctx.mbPath;
    wchar_t* const widePath = ctx.widePath;
    wchar_t* const ofnFile = ctx.ofnFile;
    wchar_t* const ofnTitle = ctx.ofnTitle;

    unsigned char slotByte = 0;
    if (Rd(fd, &slotByte, 1) != 1 || slotByte >= kModelSlotCount || slots[slotByte])
        return false;
    slots[slotByte] = new mdl::ModelRecord{};
    ModelInitDefaults(slots[slotByte]);          // 0x4598D0

    char name20[21]{};
    Rd(fd, name20, 0x14);  // 0x4598E4
    Rd(fd, mbPath, 0x100); // 0x4598FB
    ResolveAnsiUserFile(wrap, mbPath, widePath, 0x100,
                        paths); // 0x459925

    LogV1Stage("model-resolved", _tell(fd), slotByte);
    mdl::ModelRecord* model = slots[slotByte];
    bool loaded = ModelLoadPMD( // 0x459965
        model, main, widePath, wrap,
        static_cast<int>(reinterpret_cast<std::uintptr_t>(s->state.exeDir)), 0, s->EnglishUI(),
        s->Physics(), paths);
    if (!loaded) { // 0x45998B
        sprintf_s(box, 0x3E8,
                  s->EnglishUI() != 0 ? "Cannot open the model file:%s"
                                        "\n\nPlease select the same model"
                                      : kJpModelFailFmt,
                  name20);
        MessageBoxA(main, box, s->EnglishUI() != 0 ? "open file" : kJpOpenCaption,
                    0);                                                          // 0x4599ED
        SetCurrentDirectoryW(reinterpret_cast<const wchar_t*>(s->state.exeDir)); // 0x4599FA
        swprintf_s(ofnFile, 0x100, L"");                                         // 0x459A11
        OPENFILENAMEW ofn;
        std::memset(&ofn, 0, sizeof(ofn));
        ofn.lStructSize = sizeof(ofn); // 0x459A22
        ofn.hwndOwner =
            s->state.floatingWindow ? reinterpret_cast<HWND>(s->state.floatingWindow) : main;
        ofn.lpstrFilter = kModelFileFilter;
        ofn.lpstrFile = ofnFile;
        ofn.nMaxFile = 0x100;
        ofn.Flags = OFN_FILEMUSTEXIST;
        ofn.lpstrInitialDir = (GetMenuState(GetMenu(main), MDS_CMD_TOGGLE_PREVIOUS_FOLDER, 0) & 8)
                                  ? reinterpret_cast<LPCWSTR>(s->state.dirModel)
                                  : kWUserModel;
        ofn.lpstrDefExt = L"pmd;pmx";
        ofn.nMaxFileTitle = 0x100;
        ofn.lpstrFileTitle = ofnTitle;
        ofn.lpstrTitle =
            s->EnglishUI() != 0 ? L"load model" : reinterpret_cast<LPCWSTR>(kWOpenFile);
        if (!GetOpenFileNameW(&ofn))
            return false;
        if (GetMenuState(GetMenu(main), MDS_CMD_TOGGLE_PREVIOUS_FOLDER, 0) & 8) {
            ExtractDirFromPath(ofnTitle, ofnFile);                                    // 0x459B3F
            wcscpy_s(reinterpret_cast<wchar_t*>(s->state.dirModel), 0x3E8, ofnTitle); // 0x459B51
        }
        if (!ModelLoadPMD( // 0x459B94
                model, main, ofnFile, wrap,
                static_cast<int>(reinterpret_cast<std::uintptr_t>(s->state.exeDir)), 0,
                s->EnglishUI(), s->Physics(), paths)) {
            // retry failed: box + CONTINUE (no abort)   // 0x459BCC
            MessageBoxA(main,
                        s->EnglishUI() != 0 ? "Cannot open the model file" : kJpCannotOpenModel,
                        s->EnglishUI() != 0 ? "open file" : kJpOpenCaption, 0);
        }
    }

    LogV1Stage("model-loaded", _tell(fd), loaded ? 1 : 0);
    // ---- state load (direct indices, no remap records) ----------
    mdl::ModelRecord* const record = model;
    // The two PMM display-order bytes are adjacent in the original
    // x86 allocation.  Keep that file layout while naming the
    // x64 members instead of indexing the model allocation.
    Rd(fd, &record->comboSelIndex, 1); // 0x459BEB
    record->comboSelIndex2 = record->comboSelIndex;
    s->state.mainModelComboSelection = record->comboSelIndex;
    {
        unsigned char b = 0;
        Rd(fd, &b, 1); // 0x459C2D
        model->loadComplete = (b == 1) ? 1 : 0;
    }
    Rd(fd, &record->selectedBone, sizeof(record->selectedBone));
    for (std::int32_t& selectedMorph : model->selectedMorphs)
        Rd(fd, &selectedMorph, sizeof(selectedMorph)); // 0x459CAB
    // The PMM stores one visibility byte per display group.  In the
    // original x86 object these lived at model+0x26D0/0x26D4.  Those
    // are pointer-sized fields, so using the literal offsets on x64
    // reads a different member (and previously dereferenced null).
    // Consume every serialized byte, but only apply records that the
    // model actually owns; a project may refer to an older model
    // revision with a different display-group count.
    unsigned char serializedGroupCount = 0;
    Rd(fd, &serializedGroupCount, 1); // 0x459CD7
    mdl::DisplayGroup* const displayGroups = model->displayGroups;
    const unsigned char loadedGroupCount = model->groupCount;
    for (unsigned char g = 0; g < serializedGroupCount; ++g) {
        unsigned char b = 0;
        Rd(fd, &b, 1); // 0x459D07
        if (displayGroups != nullptr && g < loadedGroupCount)
            displayGroups[g].flags = (b == 1) ? 1 : 0;
    }
    LogV1Stage("misc-done", _tell(fd), static_cast<int>(model->boneCount),
               static_cast<int>(model->morphCount));
    Rd(fd, &record->boneListPos, sizeof(record->boneListPos));
    Rd(fd, &record->maxFrame, sizeof(record->maxFrame));

    if (!ReadKeyTrack(fd, model->boneKeys, model->boneCount, mdl::kBoneKeyCapacity,
                      ReadPmmBoneKey<PmmStream::V1>) ||
        !ReadKeyTrack(fd, model->morphKeys, model->morphCount, mdl::kMorphKeyCapacity,
                      ReadPmmMorphKey))
        return false;

    const auto readDisplay = [model](int file, mdl::DisplayKey& key) {
        Rd(file, &key.frame, 4);
        Rd(file, &key.previous, 4);
        Rd(file, &key.next, 4);
        unsigned char flag = 0;
        Rd(file, &flag, 1);
        key.visible = flag == 1;
        for (std::uint32_t i = 0; i < model->ikChainCount; ++i) {
            Rd(file, &flag, 1);
            mdl::IkStates(key)[i] = flag == 1;
        }
        Rd(file, &flag, 1);
        key.allocated = flag == 1;
    };
    if (!ReadKeyTrack(fd, model->displayKeys, 1, mdl::kDisplayKeyCapacity, readDisplay))
        return false;
    LogV1Stage("physkeys-done", _tell(fd));
    // Current bone pose. The first quaternion component is read
    // twice, matching the original stream consumption order.
    {
        const std::int32_t boneCnt = static_cast<std::int32_t>(record->boneCount);
        mdl::BoneRecord* const bones = model->boneTable;
        for (std::int32_t i = 0; i < boneCnt; ++i) {
            mdl::BoneRecord& bone = bones[i];
            Rd(fd, &bone.trans[0], sizeof(bone.trans[0]));
            Rd(fd, &bone.trans[1], sizeof(bone.trans[1]));
            Rd(fd, &bone.trans[2], sizeof(bone.trans[2]));
            Rd(fd, &bone.rotQuat[0], sizeof(bone.rotQuat[0]));
            Rd(fd, &bone.rotQuat[1], sizeof(bone.rotQuat[1]));
            Rd(fd, &bone.rotQuat[2], sizeof(bone.rotQuat[2]));
            Rd(fd, &bone.rotQuat[3], sizeof(bone.rotQuat[3]));
            Rd(fd, &bone.rotQuat[0], sizeof(bone.rotQuat[0]));
            unsigned char b = 0;
            Rd(fd, &b, 1); // 0x45A4E8
            record->bonePhysicsState[i] = (b == 1) ? 1 : 0;
            Rd(fd, &b, 1); // 0x45A539
            record->boneSelection[i] = (b == 1) ? 1 : 0;
        }
    }
    // Current morph values.
    mdl::MorphRecord* const morphs = model->morphs;
    for (std::int32_t i = 0; i < static_cast<std::int32_t>(record->morphCount); ++i)
        Rd(fd, &morphs[i].value, sizeof(morphs[i].value));
    // Current IK enabled flags.
    mdl::IkChain* const ikChains = model->ikChains;
    for (std::int32_t i = 0; i < static_cast<std::int32_t>(record->ikChainCount); ++i) {
        unsigned char b = 0;
        Rd(fd, &b, 1);
        ikChains[i].enabled = (b == 1) ? 1 : 0;
    }
    LogV1Stage("state-done", _tell(fd));
    EnableMenuItem(GetMenu(main), MDS_CMD_MODEL_DRAW_ORDER, 0);        // 0x45A682
    EnableMenuItem(GetMenu(main), MDS_CMD_MODEL_CALCULATION_ORDER, 0); // 0x45A6A2
    return true;
}

// ---- 0x45A6D3..0x45AA89: register-combo 0x1B1 (5 model-mode entries
// incl. reselect, or 7 camera-mode entries) ----------------------------
static void LoadSceneV1_RegisterCombo(PmmV1LoadContext& ctx) {
    auto* const s = ctx.s;
    HWND const main = ctx.main;
    mdl::ModelRecord** const slots = ctx.slots;

    // ---- register-combo 0x1B1 (0x45A6D3..0x45AA89) -----------------------
    SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_RESETCONTENT, 0, 0); // 0x45A6D3
    if (s->CameraMode() == 0) {
        // model-edit mode: 5 entries + reselect current model
        if (s->EnglishUI() == 0) {
            SendMessageW(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(kWXMove)); // 0x45A9A3
            SendMessageW(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(kWYMove));
            SendMessageW(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(kWZMove));
            SendMessageW(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(kWRot));
            SendMessageW(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(kWAll));
        } else {
            SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>("x axis move"));
            SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>("y axis move"));
            SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>("z axis move"));
            SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>("rotation"));
            SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>("all")); // 0x52D594
        }
        SendMessageA(GetDlgItem(main, panel::kMainComboModel), CB_SETCURSEL, // 0x45AA59
                     slots[s->SelectedModelSlot()]->comboSelIndex, 0);
        PostLoadInit(slots[s->SelectedModelSlot()]); // 0x45AA6F
    } else {
        // camera mode: 7 entries (distance + view angle included)
        if (s->EnglishUI() == 0) {
            SendMessageW(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(kWXMove)); // 0x45A7FA
            SendMessageW(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(kWYMove));
            SendMessageW(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(kWZMove));
            SendMessageW(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(kWRot));
            SendMessageW(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(kWDist)); // 0x45A87E
            SendMessageW(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(kWViewAng));
            SendMessageW(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(kWAll));
        } else {
            SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>("x axis move"));
            SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>("y axis move"));
            SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>("z axis move"));
            SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>("rotation"));
            SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>("distance")); // 0x52D5A4
            SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>("view angle")); // 0x52D598
            SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>("all")); // 0x52D594
        }
        SendMessageA(GetDlgItem(main, panel::kMainComboModel), CB_SETCURSEL, 0, 0); // 0x45A8DE
    }
    SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_SETCURSEL, 3, 0); // 0x45AA86
}

// ---- 0x45C48C..0x45D278: config block head, register radios, checkbox
// bytes, wave/AVI/picture blocks, menu checks, FPS + capture-mode
// switches, physics defaults --------------------------------------------
static void LoadSceneV1_ConfigBlock(PmmV1LoadContext& ctx, int fd) {
    auto* const s = ctx.s;
    HWND const main = ctx.main;
    PathResolutionWorkspace& paths = *ctx.paths;
    D3DRenderer* const wrap = ctx.wrap;
    char* const text = ctx.text;
    char* const mbPath = ctx.mbPath;

    // ---- config block head (0x45C48C..0x45C553) ---------------------------
    Rd(fd, &s->state.currentFrame, 4);
    Rd(fd, &s->state.timelineStartFrame, 4);
    Rd(fd, &s->state.lastRegisteredFrame, 4);
    {
        HWND item = GetDlgItem(main, panel::kCurrentFrameEdit);
        SendMessageA(item, EM_SETSEL, 0, GetWindowTextLengthA(item));
        sprintf_s(text, 0x100, "%d",
                  s->state.currentFrame); // 0x45C501
        SendMessageA(item, EM_REPLACESEL, 0, reinterpret_cast<LPARAM>(text));
    }
    PostModelReload2(s);          // 0x45C52B
    RebuildTimelineTrackPanel(s); // 0x45C532
    HandleWindowSize(s);          // 0x45C539
    ApplyModelComboSelection(s);  // 0x45C540

    // register radios (0x45C553..0x45C766); v1 map: 0 -> 0x1EA, 1 -> 0x1EB,
    // 2 -> none of them checked, 3 -> 0x1ED, 4 -> 0x1EC.
    std::int32_t savedEditMode = 0;
    Rd(fd, &savedEditMode, 4); // 0x45C553
    s->EditMode() = static_cast<ViewportEditMode>(savedEditMode);
    {
        const ViewportEditMode mode = s->EditMode();
        const int check4 = mode == ViewportEditMode::Rotate ? 1 : 0;
        const int check2 = mode == ViewportEditMode::Move ? 1 : 0;
        SendMessageA(GetDlgItem(main, panel::kBoneSelectRadio), BM_SETCHECK,
                     mode == ViewportEditMode::Bone ? 1 : 0, 0);
        SendMessageA(GetDlgItem(main, panel::kBoxSelectRadio), BM_SETCHECK,
                     mode == ViewportEditMode::BoneBox ? 1 : 0, 0);
        SendMessageA(GetDlgItem(main, panel::kBoneMoveRadio), BM_SETCHECK, check2, 0);
        SendMessageA(GetDlgItem(main, panel::kBoneRotateRadio), BM_SETCHECK, check4, 0);
    }
    {
        unsigned char b = 0;
        Rd(fd, &b, 1); // 0x45C779
        s->state.cameraReferenceMode = b;
        SendMessageA(GetDlgItem(main, panel::kCameraRefModelCheckbox), BM_SETCHECK, b == 1 ? 1 : 0,
                     0);
        SendMessageA(GetDlgItem(main, panel::kCameraRefBoneCheckbox), BM_SETCHECK, b == 2 ? 1 : 0,
                     0);
        Rd(fd, &b, 1); // 0x45C821
        s->state.playbackLoopEnabled = b ? 1 : 0;
        SendMessageA(GetDlgItem(main, panel::kPlaybackLoopCheckbox), BM_SETCHECK, b ? 1 : 0, 0);
        Rd(fd, &b, 1); // 0x45C879
        s->state.playbackReturnsToStartFrame = b ? 1 : 0;
        SendMessageA(GetDlgItem(main, panel::kPlaybackReturnCheckbox), BM_SETCHECK, b ? 1 : 0, 0);
        Rd(fd, &b, 1); // 0x45C8D1
        s->state.playbackStartsAtCurrentFrame = b ? 1 : 0;
        SendMessageA(GetDlgItem(main, panel::kPlaybackFromCurrentCheckbox), BM_SETCHECK, b ? 1 : 0,
                     0);
        std::int32_t playStartFrame = 0, playStopFrame = 0;
        Rd(fd, &playStartFrame, 4); // 0x45C929
        {
            HWND item = GetDlgItem(main, panel::kPlayStartFrameEdit);
            SendMessageA(item, EM_SETSEL, 0, GetWindowTextLengthA(item));
            sprintf_s(text, 0x100, "%d", playStartFrame); // 0x45C97A
            SendMessageA(item, EM_REPLACESEL, 0, reinterpret_cast<LPARAM>(text));
        }
        Rd(fd, &playStopFrame, 4); // 0x45C9B1
        {
            HWND item = GetDlgItem(main, panel::kPlayStopFrameEdit);
            SendMessageA(item, EM_SETSEL, 0, GetWindowTextLengthA(item));
            sprintf_s(text, 0x100, "%d", playStopFrame); // 0x45CA05
            SendMessageA(item, EM_REPLACESEL, 0, reinterpret_cast<LPARAM>(text));
        }
        ClearTimelineAndCurveDCs(s); // 0x45CA2F
        Rd(fd, &b, 1);               // 0x45CA40
        s->state.waveEnabled = b ? 1 : 0;
        Rd(fd, mbPath, 0x100); // 0x45CA71
        ResolveAnsiUserFile(wrap, mbPath, reinterpret_cast<wchar_t*>(s->state.wavPath), 0x100,
                            paths); // 0x45CA9A
        if (s->state.waveEnabled != 0)
            LoadWaveFile(s); // 0x45CAAA
        std::int32_t w1 = 0, w2 = 0, w3 = 0;
        Rd(fd, &w1, 4);                                                          // 0x45CABE
        Rd(fd, &w2, 4);                                                          // 0x45CACF
        Rd(fd, &w3, 4);                                                          // 0x45CAE3
        Rd(fd, mbPath, 0x100);                                                   // 0x45CAFA
        ResolveAnsiUserFile(wrap, mbPath, s->AviBackgroundPath(), 0x100, paths); // 0x45CB23
        if (mbPath[0] != 0)
            LoadAviFile(s); // 0x45CB34

        // AVI block (0x45CB54..0x45CBFD); read-before-test on 0x91C.
        // (w1/w2/w3 -> 9E414/9E418/9E41C: the exact local-slot mapping in
        // the Ghidra output is scrambled by frame-base drift, so the v2
        // field order of the three dwords is used.)
        if (s->AviBackgroundEnabled() == 1) {
            Rd(fd, &s->AviBackgroundEnabled(), 4); // 0x45CB54
            s->AviOffsetX() = w1;
            s->AviOffsetY() = w2;
            std::memcpy(&s->AviScale(), &w3, sizeof w3);
            if (s->AviBackgroundEnabled() == 1) {
                CheckMenuItem(GetMenu(main), MDS_CMD_TOGGLE_BACKGROUND_VIDEO, 8);
                AviBgOverlayRefresh(s); // 0x45CBA6
            } else {
                CheckMenuItem(GetMenu(main), MDS_CMD_TOGGLE_BACKGROUND_VIDEO, 0);
            }
        } else {
            Rd(fd, &s->AviBackgroundEnabled(), 4); // 0x45CBD5
            s->AviBackgroundEnabled() = 0;
            CheckMenuItem(GetMenu(main), MDS_CMD_TOGGLE_BACKGROUND_VIDEO, 0);
            if (s->AviFrameReader() != nullptr) {
                AVIStreamGetFrameClose(s->AviFrameReader());
                s->AviFrameReader() = nullptr;
            }
            if (s->AviStream() != nullptr) {
                AVIStreamRelease(s->AviStream());
                s->AviStream() = nullptr;
            }
            if (s->AviFile() != nullptr) {
                AVIFileRelease(s->AviFile());
                s->AviFile() = nullptr;
            }
        }
        // picture block (0x45CC5F..0x45CD84); same local-slot caveat,
        // v2 field order p1/p2/p3 -> 9E434/9E438/9E43C.
        std::int32_t p1 = 0, p2 = 0, p3 = 0;
        Rd(fd, &p1, 4);                                                              // 0x45CC5F
        Rd(fd, &p2, 4);                                                              // 0x45CC70
        Rd(fd, &p3, 4);                                                              // 0x45CC84
        Rd(fd, mbPath, 0x100);                                                       // 0x45CC9B
        ResolveAnsiUserFile(wrap, mbPath, s->PictureBackgroundPath(), 0x100, paths); // 0x45CCC4
        s->PictureBackgroundEnabled() = 0;
        if (mbPath[0] != 0)
            LoadBackgroundPicture(s); // 0x45CCDC
        if (s->PictureBackgroundEnabled() == 0) {
            Rd(fd, &b, 1); // 0x45CCF6
            s->PictureBackgroundEnabled() = 0;
            CheckMenuItem(GetMenu(main), MDS_CMD_TOGGLE_BACKGROUND_IMAGE, 0); // 0x45CD7D
        } else {
            Rd(fd, &b, 1); // 0x45CCF6
            s->PictureOffsetX() = p1;
            s->PictureOffsetY() = p2;
            std::memcpy(&s->PictureScale(), &p3, sizeof p3);
            s->PictureBackgroundEnabled() = b ? 1 : 0;
            if (b != 0) {
                CheckMenuItem(GetMenu(main), MDS_CMD_TOGGLE_BACKGROUND_IMAGE, 8);
                PicBgOverlayRefresh(s); // 0x45CD4E
            } else {
                CheckMenuItem(GetMenu(main), MDS_CMD_TOGGLE_BACKGROUND_IMAGE, 0); // 0x45CD7D
            }
        }
    }
    // 0x31E / 0x31D / 0x918 menu checks (0x45CD95..0x45CF2C)
    {
        const HWND owner =
            s->state.floatingWindow ? reinterpret_cast<HWND>(s->state.floatingWindow) : main;
        unsigned char b = 0;
        Rd(fd, &b, 1); // 0x45CD95
        if (b != 0) {
            s->state.fpsOverlayEnabled = 1;
            CheckMenuItem(GetMenu(main), MDS_CMD_TOGGLE_INFORMATION, 8);
            SendMessageA(GetDlgItem(owner, panel::kInfoCheckbox), BM_SETCHECK, 1, 0);
        } else {
            s->state.fpsOverlayEnabled = 0;
            CheckMenuItem(GetMenu(main), MDS_CMD_TOGGLE_INFORMATION, 0);
            SendMessageA(GetDlgItem(owner, panel::kInfoCheckbox), BM_SETCHECK, 0, 0);
        }
        Rd(fd, &b, 1); // 0x45CE3F
        if (b != 0) {
            s->state.groundGridEnabled = 1;
            CheckMenuItem(GetMenu(main), MDS_CMD_TOGGLE_COORDINATE_AXIS, 8);
            SendMessageA(GetDlgItem(owner, panel::kCoordAxisCheckbox), BM_SETCHECK, 1, 0);
        } else {
            s->state.groundGridEnabled = 0;
            CheckMenuItem(GetMenu(main), MDS_CMD_TOGGLE_COORDINATE_AXIS, 0);
            SendMessageA(GetDlgItem(owner, panel::kCoordAxisCheckbox), BM_SETCHECK, 0, 0);
        }
        Rd(fd, &b, 1); // 0x45CEE9
        s->state.groundShadowEnabled = b ? 1 : 0;
        CheckMenuItem(GetMenu(main), MDS_CMD_TOGGLE_GROUND_SHADOW, b ? 8 : 0); // 0x45CF2C
    }

    LogV1Stage("config-done", _tell(fd));
    // FPS menu (0x45CF3F..0x45D02A); float compares against the 1000.0/30.0
    // double constants at 0x52BA60/0x52BA68.
    Rd(fd, &s->state.fpsLimit, 4); // 0x45CF3F
    {
        const float v = s->state.fpsLimit;
        if (v == 1000.0f) {
            CheckMenuItem(GetMenu(main), MDS_CMD_FPS_30, 0);
            CheckMenuItem(GetMenu(main), MDS_CMD_FPS_60, 0);
            CheckMenuItem(GetMenu(main), MDS_CMD_FPS_UNLIMITED, 8);
        } else if (v == 30.0f) {
            CheckMenuItem(GetMenu(main), MDS_CMD_FPS_UNLIMITED, 0);
            CheckMenuItem(GetMenu(main), MDS_CMD_FPS_60, 0);
            CheckMenuItem(GetMenu(main), MDS_CMD_FPS_30, 8);
        } else {
            CheckMenuItem(GetMenu(main), MDS_CMD_FPS_30, 0);
            CheckMenuItem(GetMenu(main), MDS_CMD_FPS_UNLIMITED, 0);
            CheckMenuItem(GetMenu(main), MDS_CMD_FPS_60, 8);
        }
    }
    // screen-capture mode (0x45D03D..0x45D1CF)
    Rd(fd, &reinterpret_cast<ScreenCaptureMode&>(s->state.captureMode), 4); // 0x45D03D
    switch (static_cast<std::int32_t>(s->state.captureMode)) {
    case 0:
        CheckMenuItem(GetMenu(main), MDS_CMD_SCREEN_CAPTURE_OFF, 8);
        CheckMenuItem(GetMenu(main), MDS_CMD_SCREEN_CAPTURE_MODE_1, 0);
        CheckMenuItem(GetMenu(main), MDS_CMD_SCREEN_CAPTURE_MODE_2, 0);
        CheckMenuItem(GetMenu(main), MDS_CMD_SCREEN_CAPTURE_MODE_3, 0);
        break;
    case 1:
        CheckMenuItem(GetMenu(main), MDS_CMD_SCREEN_CAPTURE_OFF, 0);
        CheckMenuItem(GetMenu(main), MDS_CMD_SCREEN_CAPTURE_MODE_1, 8);
        CheckMenuItem(GetMenu(main), MDS_CMD_SCREEN_CAPTURE_MODE_2, 0);
        CheckMenuItem(GetMenu(main), MDS_CMD_SCREEN_CAPTURE_MODE_3, 0);
        break;
    case 2:
        CheckMenuItem(GetMenu(main), MDS_CMD_SCREEN_CAPTURE_OFF, 0);
        CheckMenuItem(GetMenu(main), MDS_CMD_SCREEN_CAPTURE_MODE_1, 0);
        CheckMenuItem(GetMenu(main), MDS_CMD_SCREEN_CAPTURE_MODE_2, 8);
        CheckMenuItem(GetMenu(main), MDS_CMD_SCREEN_CAPTURE_MODE_3, 0);
        break;
    default:
        CheckMenuItem(GetMenu(main), MDS_CMD_SCREEN_CAPTURE_OFF, 0);
        CheckMenuItem(GetMenu(main), MDS_CMD_SCREEN_CAPTURE_MODE_1, 0);
        CheckMenuItem(GetMenu(main), MDS_CMD_SCREEN_CAPTURE_MODE_2, 0);
        CheckMenuItem(GetMenu(main), MDS_CMD_SCREEN_CAPTURE_MODE_3, 8);
        break;
    }
    // physics defaults + combos (0x45D1C8..0x45D265)
    s->state.gravityMagnitude = 9.8000002f; // 0x52A1DC
    s->state.gravityNoiseTimer = 0.0f;
    s->state.gravityX = 0.0f;
    s->state.gravityY = -1.0f; // 0x5295E8
    s->state.gravityNoiseEnabled = 0;
    s->state.gravityNoise = 10;
    s->state.gravityZ = 0.0f;
    s->state.rigidBodyDisplayEnabled = 0;
    s->state.modelOutlineColorRed = 0;
    s->state.modelOutlineColorGreen = 0;
    s->state.modelOutlineColorBlue = 0;
    SendMessageA(GetDlgItem(main, panel::kMainComboNormal), CB_SETCURSEL, 0, 0);   // 0x45D248
    SendMessageA(GetDlgItem(main, panel::kBoneRegisterCombo), CB_SETCURSEL, 0, 0); // 0x45D262

    LogV1Stage("physics-defaults-done", _tell(fd));
}

// Each extension is present only when the preceding section ends with a 1.
// Older PMM files can end at any of these boundaries.
bool HasExtension(int fd) {
    unsigned char present = 0;
    return Rd(fd, &present, 1) == 1 && present == 1;
}

bool ReadLegacyCameraParents(PmmV1LoadContext& ctx, int fd) {
    auto& app = *ctx.s;
    auto* keys = app.CameraKeys();
    if (Rd(fd, &keys[0].parentModel, 4) != 4 || Rd(fd, &keys[0].parentBone, 4) != 4)
        return false;
    if (keys[0].parentBone < 0 || keys[0].parentBone >= 10000 ||
        keys[0].parentModel < 0 || keys[0].parentModel >= 1000)
        return true;

    std::int32_t count = 0;
    if (Rd(fd, &count, 4) != 4 || count < 0)
        return false;
    for (int i = 0; i < count; ++i) {
        std::uint32_t slot = 0;
        if (Rd(fd, &slot, 4) != 4 || slot >= mdl::kTimelineKeyCapacity ||
            Rd(fd, &keys[slot].parentModel, 4) != 4 || Rd(fd, &keys[slot].parentBone, 4) != 4)
            return false;
    }

    if (Rd(fd, &app.state.cameraParentModel, 4) != 4 ||
        Rd(fd, &app.state.cameraParentBone, 4) != 4)
        return false;
    const int parent = app.state.cameraParentModel;
    auto* model = parent >= 0 && parent < kModelSlotCount ? app.ModelSlot(parent) : nullptr;
    if (model)
        SendDlgItemMessageA(ctx.main, panel::kMainComboNormal, CB_SETCURSEL, model->comboSelIndex, 0);
    RefillBoneRegisterCombo(&app, model ? parent : -1);
    const int bone = app.state.cameraParentBone;
    if (!model || bone < 0 || static_cast<std::uint32_t>(bone) >= model->boneCount)
        return true;
    HWND combo = GetDlgItem(ctx.main, panel::kBoneRegisterCombo);
    const auto rows = SendMessageA(combo, CB_GETCOUNT, 0, 0);
    for (LRESULT row = 0; row < rows; ++row) {
        char name[256]{};
        SendMessageA(combo, CB_GETLBTEXT, row, reinterpret_cast<LPARAM>(name));
        if (std::strcmp(name, model->boneTable[bone].name) == 0)
            SendMessageA(combo, CB_SETCURSEL, row, 0);
    }
    return true;
}

void ReadLegacyExtensions(PmmV1LoadContext& ctx, int fd) {
    auto* const s = ctx.s;
    HWND const main = ctx.main;
    auto** slots = ctx.slots;
    auto** accs = ctx.accs;
    if (Rd(fd, &s->state.accessoryRenderSplitOrder, 4) <= 0)
        return;
    Rd(fd, &s->ProjectedShadowAmbientIntensity(), 4);
    s->SetProjectedShadowAmbient(s->ProjectedShadowAmbientIntensity());
    for (int i = 0; i < kModelSlotCount; ++i) {
        if (slots[i] != nullptr) {
            unsigned char b = 0;
            Rd(fd, &b, 1);
            slots[i]->additiveBlend = (b == 1) ? 1 : 0;
        }
    }
    if (slots[s->SelectedModelSlot()] != nullptr &&
        slots[s->SelectedModelSlot()]->additiveBlend != 0 && s->CameraMode() == 0)
        SendMessageA(GetDlgItem(main, panel::kAddBlendCheckbox), BM_SETCHECK, 1,
                     0);
    for (int i = 0; i < mdl::kAccessorySlotCount; ++i) {
        if (accs[i] != nullptr) {
            unsigned char b = 0;
            Rd(fd, &b, 1);
            accs[i]->additiveBlend = (b == 1) ? 1 : 0;
        }
    }
    {
        const unsigned char cur = s->SelectedAccessorySlot();
        if (accs[cur] != nullptr && accs[cur]->additiveBlend != 0)
            SendMessageA(GetDlgItem(main, panel::kAccessoryAddBlendCheckbox), BM_SETCHECK, 1,
                         0);
    }

    float scale = 0;
    if (Rd(fd, &scale, sizeof scale) <= 0)
        return;
    for (int i = 0; i < kModelSlotCount; ++i) {
        if (slots[i])
            slots[i]->edgeScale = scale;
    }
    unsigned char blend = 0;
    Rd(fd, &blend, 1);
    s->state.projectedShadowBlendEnabled = blend == 1;
    if (blend == 1)
        CheckMenuItem(GetMenu(main), MDS_CMD_TOGGLE_GROUND_SHADOW_TRANSPARENCY, MF_CHECKED);

    if (!HasExtension(fd))
        return;
    for (int i = 0; i < kModelSlotCount; ++i) {
        if (slots[i]) {
            float individual = 0;
            Rd(fd, &individual, sizeof individual);
            slots[i]->edgeScale = individual;
        }
    }

    if (!HasExtension(fd))
        return;
    Rd(fd, &s->PlaybackPhysicsMode(), 1);
    switch (s->PlaybackPhysicsMode()) {
    case 0:
        CheckMenuItem(GetMenu(main), MDS_CMD_PHYSICS_ON_OFF, 0);
        CheckMenuItem(GetMenu(main), MDS_CMD_PHYSICS_ALWAYS, 0);
        CheckMenuItem(GetMenu(main), MDS_CMD_PHYSICS_TRACE, 0);
        CheckMenuItem(GetMenu(main), MDS_CMD_PHYSICS_DISABLED, 8);
        break;
    case 1:
        CheckMenuItem(GetMenu(main), MDS_CMD_PHYSICS_ON_OFF, 0);
        CheckMenuItem(GetMenu(main), MDS_CMD_PHYSICS_ALWAYS, 8);
        CheckMenuItem(GetMenu(main), MDS_CMD_PHYSICS_TRACE, 0);
        CheckMenuItem(GetMenu(main), MDS_CMD_PHYSICS_DISABLED, 0);
        break;
    case 2:
        CheckMenuItem(GetMenu(main), MDS_CMD_PHYSICS_ON_OFF, 8);
        CheckMenuItem(GetMenu(main), MDS_CMD_PHYSICS_ALWAYS, 0);
        CheckMenuItem(GetMenu(main), MDS_CMD_PHYSICS_TRACE, 0);
        CheckMenuItem(GetMenu(main), MDS_CMD_PHYSICS_DISABLED, 0);
        break;
    default:
        break;
    }

    Rd(fd, &s->state.gravityMagnitude, 4);
    Rd(fd, &s->state.gravityNoise, 4);
    Rd(fd, &s->state.gravityX, 4);
    Rd(fd, &s->state.gravityY, 4);
    Rd(fd, &s->state.gravityZ, 4);
    unsigned char gravityNoiseFlag = 0;
    Rd(fd, &gravityNoiseFlag, 1);
    s->state.gravityNoiseEnabled = (gravityNoiseFlag == 1) ? 1 : 0;

    if (!HasExtension(fd))
        return;
    auto* selfShadowKeys = s->ShadowKeys();
    unsigned char selfShadowMode = 0;
    Rd(fd, &selfShadowMode, 1);
    s->state.selfShadowMode = selfShadowMode;
    s->state.selfShadowEnabled = (selfShadowMode != 0) ? 1 : 0;
    Rd(fd, &s->state.selfShadowDistance,
       4);
    selfShadowKeys[0].mode =
        static_cast<unsigned char>(s->state.selfShadowMode);
    selfShadowKeys[0].distance = s->state.selfShadowDistance;
    for (int i = 0; i < kModelSlotCount; ++i) {
        if (slots[i] != nullptr) {
            unsigned char b = 0;
            Rd(fd, &b, 1);
            slots[i]->shadowEnabled = (b == 1) ? 1 : 0;
        }
    }

    if (!HasExtension(fd) || !ReadGlobalTrack(fd, selfShadowKeys, ReadPmmSelfShadowKey))
        return;
    if (!HasExtension(fd))
        return;
    Rd(fd, &s->state.modelOutlineColorRed, 4);
    Rd(fd, &s->state.modelOutlineColorGreen, 4);
    Rd(fd, &s->state.modelOutlineColorBlue, 4);
    if (s->state.modelOutlineColorRed != 0 ||
        s->state.modelOutlineColorGreen != 0 ||
        s->state.modelOutlineColorBlue != 0) {
        for (int i = 0; i < kModelSlotCount; ++i)
            if (slots[i] != nullptr)
                SetModelColor(slots[i],
                              s->state.modelOutlineColorRed,
                              s->state.modelOutlineColorGreen,
                              s->state.modelOutlineColorBlue);
    }

    if (!HasExtension(fd))
        return;
    unsigned char blackBackgroundFlag = 0;
    Rd(fd, &blackBackgroundFlag, 1);
    s->state.blackBackgroundEnabled =
        (blackBackgroundFlag != 0) ? 1 : 0;
    CheckMenuItem(GetMenu(main),
                  MDS_CMD_TOGGLE_BLACK_BACKGROUND,
                  blackBackgroundFlag ? 8 : 0);

    if (!HasExtension(fd) || !ReadLegacyCameraParents(ctx, fd) || !HasExtension(fd))
        return;
    for (float& element : s->state.cameraAttachmentBasis)
        Rd(fd, &element, sizeof element);
    unsigned char follow = 0;
    Rd(fd, &follow, 1);
    s->state.followCameraEnabled = follow == 1;
    CheckMenuItem(GetMenu(main), MDS_CMD_TOGGLE_CAMERA_TRACKING,
                  follow == 1 ? MF_CHECKED : MF_UNCHECKED);
    SendDlgItemMessageA(main, panel::kFollowCameraCheckbox, BM_SETCHECK, follow == 1, 0);
    unsigned char suppress = 0;
    Rd(fd, &suppress, 1);
    s->state.cameraAttachmentTransformSuppressed = suppress == 1;

    if (!HasExtension(fd))
        return;
    unsigned char floor = 0;
    Rd(fd, &floor, 1);
    CheckMenuItem(GetMenu(main), MDS_CMD_TOGGLE_PHYSICS_FLOOR, floor ? MF_CHECKED : MF_UNCHECKED);
    s->state.floorVisible = floor != 0;
    s->Physics()->groundBody->setDeactivationTime(floor ? 1.0f : -1.0f);

    if (!HasExtension(fd))
        return;
    for (int i = 0; i < kModelSlotCount; ++i) {
        if (slots[i])
            Rd(fd, &slots[i]->comboSelIndex2, 1);
    }
}

SceneReadResult ReadLegacyScene(PmmV1LoadContext& ctx, int fd) {
    LoadSceneV1_DisposeAndHeader(ctx, fd);
    const unsigned char modelCount = LoadSceneV1_ModelPrePass(ctx, fd);
    if (ctx.s->SelectedModelSlot() >= kModelSlotCount)
        return SceneReadResult::Cancelled;
    for (int i = 0; i < modelCount; ++i) {
        if (!LoadSceneV1_ModelBlock(ctx, fd))
            return SceneReadResult::Cancelled;
    }
    if (!ctx.s->CameraMode() && !ctx.s->ModelSlot(ctx.s->SelectedModelSlot()))
        return SceneReadResult::Cancelled;

    LoadSceneV1_RegisterCombo(ctx);
    const auto result = ReadSceneTracks(*ctx.s, fd, PmmStream::V1);
    if (result != SceneReadResult::Loaded)
        return result;
    LoadSceneV1_ConfigBlock(ctx, fd);
    ReadLegacyExtensions(ctx, fd);
    return SceneReadResult::Loaded;
}

} // namespace

void LoadSceneV1(MMDApp* app, int fd) {
    PmmV1LoadContext ctx(app);
    const auto result = ReadLegacyScene(ctx, fd);
    _close(fd);
    if (result != SceneReadResult::Loaded) {
        ResetFailedScene(*app, result);
        return;
    }
    RestoreSceneEnvironment(*app);
    RepairKeyChains(*app);
    RestoreEditorControls(*app, nullptr);
    RefreshLoadedScene(*app, PmmStream::V1);
}

} // namespace mikudancestudio
