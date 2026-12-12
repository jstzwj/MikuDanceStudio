// PMM 0002 scene loading. Saved bone and morph names are retained until all
// parent links have been reconciled, including links to models loaded later.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikudancestudio/dialog_resources.h"
#include "mikudancestudio/menu_commands.h"
#include <Windows.h>
#include <commdlg.h>
#include <commctrl.h>
#include <btBulletDynamicsCommon.h>
#include <cmath>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>
#include <cstdlib>
#include <io.h>

#include "mikudancestudio/accessory_file_filters.hpp"
#include "mikudancestudio/accessory_layout.hpp"
#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/global_key_layout.hpp"
#include "mikudancestudio/globals.hpp"
#include "mikudancestudio/mme_bridge.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/scene_ownership.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/model_file_filter.hpp"
#include "mikudancestudio/panel_controls.hpp"

// Shared PMM record readers, the Rd helper and the byte-identical halves of
// the loader string tables live here (see the header comment for the
// v1/v2 parameterization points).
#include "pmm_io_common.hpp"
#include "pmm_key_chain.hpp"
#include "pmm_playback_options.hpp"

#pragma comment(lib, "avifil32.lib")

namespace mikudancestudio {

using namespace pmm_io;

namespace {

// flt_52A1D8 (0x3C3851EC = 0.01125f) - the float the original seeds into
// A0D2C/selfShadowDistance (see the reset run below).  C++17 has no
// std::bit_cast; MSVC's __builtin_bit_cast is accepted in constant
// expressions, so the static_assert pins the literal to the original
// .rdata bit pattern.
constexpr float kSelfShadowDistanceDefault = 0.01125f;
static_assert(__builtin_bit_cast(std::uint32_t, kSelfShadowDistanceDefault) == 0x3C3851ECu,
              "flt_52A1D8 bit-exact");

struct NameMapping {
    char name[256]{};
    std::int32_t mappedIndex = -1;
    std::int32_t frameOffset = 0;
};

struct IndexMapping {
    std::int32_t mappedIndex = -1;
    std::int32_t sourceIndex = -1;
};

struct SelectorStateSnapshot {
    std::uint32_t windowStart = 0;
    std::uint32_t windowEnd = 0;
    std::int32_t linkedModel = -1;
    std::int32_t linkedBone = 0;
};

struct PmmModelLoadWorkspace {
    std::int32_t modelSlot = 0;
    bool skipped = false;
    char modelName[0x100]{};
    char sourceName[0x100]{};
    std::uint8_t boneGroupCount = 0;
    bool boneGroupsMatch = false;
    std::int32_t boneCount = 0;
    bool bonesMatch = false;
    std::int32_t morphCount = 0;
    bool morphsMatch = false;
    std::int32_t ikCount = 0;
    std::int32_t selectorCount = 0;
    std::int32_t displayOrder = 0;
    std::int32_t previousDisplayOrder = 0;
    std::unique_ptr<NameMapping[]> boneNameMap;
    std::unique_ptr<NameMapping[]> morphNameMap;
    std::unique_ptr<IndexMapping[]> ikIndexMap;
    std::unique_ptr<IndexMapping[]> selectorIndexMap;

    int mappedBone(int index) const {
        return index >= 0 && index < boneCount ? boneNameMap[index].mappedIndex : -1;
    }
};

// Porting-era traces under MIKUDANCESTUDIO_PMM_TRACE_DIR (CMake option
// MIKUDANCESTUDIO_DIAG, default OFF); the OFF stubs keep the call sites
// valid and inline away to nothing.
#ifdef MIKUDANCESTUDIO_DIAG
void LogPmmModelAttempt(const char* rawPath, const wchar_t* resolvedPath, D3DRenderer* wrap,
                        void* physics, bool loaded) {
    const char* dir = std::getenv("MIKUDANCESTUDIO_PMM_TRACE_DIR");
    if (dir == nullptr || dir[0] == '\0')
        return;
    char path[MAX_PATH];
    sprintf_s(path, "%s\\pmm_model_load.log", dir);
    FILE* stream = nullptr;
    if (fopen_s(&stream, path, "ab") != 0 || stream == nullptr)
        return;
    void* device = wrap != nullptr ? wrap->device : nullptr;
    const DWORD attrs = resolvedPath != nullptr && resolvedPath[0] != L'\0'
                            ? GetFileAttributesW(resolvedPath)
                            : INVALID_FILE_ATTRIBUTES;
    fprintf(stream,
            "raw=%s\r\nresolved=%ls\r\nattrs=0x%08lX "
            "wrap=%p device=%p physics=%p loaded=%d\r\n",
            rawPath != nullptr ? rawPath : "", resolvedPath != nullptr ? resolvedPath : L"", attrs,
            wrap, device, physics, loaded ? 1 : 0);
    fclose(stream);
}

void LogPmmModelStage(int fd, const char* stage, std::int32_t fileCount, std::int32_t modelCount,
                      const void* modelData) {
    const char* dir = std::getenv("MIKUDANCESTUDIO_PMM_TRACE_DIR");
    if (dir == nullptr || dir[0] == '\0')
        return;
    char path[MAX_PATH];
    sprintf_s(path, "%s\\pmm_model_load.log", dir);
    FILE* stream = nullptr;
    if (fopen_s(&stream, path, "ab") != 0 || stream == nullptr)
        return;
    fprintf(stream,
            "stage=%s file_pos=%ld file_count=%ld model_count=%ld "
            "model_data=%p\r\n",
            stage, fd >= 0 ? _tell(fd) : -1L, static_cast<long>(fileCount),
            static_cast<long>(modelCount), modelData);
    fclose(stream);
}

void LogPmmHeapState(int fd, const char* stage) {
    const char* dir = std::getenv("MIKUDANCESTUDIO_PMM_TRACE_DIR");
    if (dir == nullptr || dir[0] == '\0')
        return;
    char path[MAX_PATH];
    sprintf_s(path, "%s\\pmm_model_load.log", dir);
    FILE* stream = nullptr;
    if (fopen_s(&stream, path, "ab") != 0 || stream == nullptr)
        return;
    const BOOL intact = HeapValidate(GetProcessHeap(), 0, nullptr);
    fprintf(stream, "stage=heap-%s intact=%d file_pos=%ld\r\n", stage, intact != FALSE ? 1 : 0,
            _tell(fd));
    fclose(stream);
}
#else
inline void LogPmmModelAttempt(const char*, const wchar_t*, D3DRenderer*, void*, bool) {
}
inline void LogPmmModelStage(int, const char*, std::int32_t, std::int32_t, const void*) {
}
inline void LogPmmHeapState(int, const char*) {
}
#endif

const char kJpQuoted[] = "\"%s\""; // 0x52DDB8
// The Japanese dialog only expands this message for a replacement model.
const char kJpStructFmt[] = // 0x52DBB8
    "\x82\xB1\x82\xCC\x83\x82\x83\x66\x83\x8B\x82\xCC\x8D\x5C\x91\xA2"
    "\x82\xE0\x70\x6D\x6D\x95\xDB\x91\xB6\x8E\x9E\x82\xCC\x22\x25\x73"
    "\x22\x82\xCC\x82\xE0\x82\xCC\x82\xC6\x88\xD9\x82\xC8\x82\xE8"
    "\x82\xDC\x82\xB7";
const char kJpCannotOpenAcc[] = // 0x52DAE0
    "\x83\x41\x83\x4E\x83\x5A\x83\x54\x83\x8A\x83\x74\x83\x40\x83\x43"
    "\x83\x8B\x28\x25\x73\x29\x82\xAA\x8C\xA9\x82\xC2\x82\xA9\x82\xE8"
    "\x82\xDC\x82\xB9\x82\xF1\x0A\x0A\x25\x73\x82\xCC\x8F\xEA\x8F\x8A"
    "\x82\xF0\x8E\x77\x92\xE8\x82\xB5\x82\xC4\x89\xBA\x82\xB3\x82\xA2"
    "\x28\x91\xE3\x91\xD6\x89\xC2\x29";
constexpr std::size_t kGlobalKeyCapacity = mdl::kTimelineKeyCapacity;

} // namespace

namespace {

// Per-load frame shared by the LoadSceneV2 segment functions: the
// original keeps every one of these in sub_450000's single stack frame;
// the split passes them as one context (the PmmModelLoadWorkspace
// pattern extended).
struct PmmV2LoadContext {
    MMDApp* s;
    HWND main;
    HINSTANCE hInst;
    PathResolutionWorkspace* paths;
    D3DRenderer* wrap;
    mdl::ModelRecord** slots;
    mdl::AccessoryRecord** accs;
    mdl::AccessoryKey** accTracks;
    // shared scratch buffers (frame 0x218 / 0x318 / 0x380 / 0xdb8 in the
    // original stack frame)
    char text[0x100];        // name/EM_REPLACESEL scratch
    char mbPath[0x100];      // accessory/background path scratch
    wchar_t widePath[0x100]; // model path
    wchar_t wideTmp[0x100];  // accessory path
    wchar_t ofnFile[0x100];  // GetOpenFileName buffer
    wchar_t ofnTitle[0x100];
    wchar_t wndText[0x100]; // window-title sprintf target
    char lbText[0x100];     // CB_GETLBTEXT buffer
    // the four re-allocated global tracks (0x454C9A segment)
    mdl::CameraKey* cameraKeys = nullptr;
    mdl::LightKey* lightKeys = nullptr;
    mdl::SelfShadowKey* selfShadowKeys = nullptr;
    mdl::GravityKey* gravityKeys = nullptr;
    std::int32_t maxFrame = 0; // 0x458098 read, success-tail frame edit

    explicit PmmV2LoadContext(MMDApp* app)
        : s(app), main(reinterpret_cast<HWND>(app->Hwnd())),
          hInst(static_cast<HINSTANCE>(app->HInstance())), paths(&app->PathWorkspace()),
          wrap(app->Renderer()), slots(app->ModelSlots()), accs(app->AccessorySlots()),
          accTracks(app->AccessoryKeyTracks()) {}
};

enum class SceneReadResult { Loaded, Cancelled, AccessoryLoadFailed };

// ---- 0x450040..0x45044C: dispose + scene-state reset + menu/checkbox
// reset + AVI teardown + header-field reads + UI clear run -------------
static void LoadSceneV2_DisposeAndHeader(PmmV2LoadContext& ctx, int fd) {
    auto* const s = ctx.s;
    HWND const main = ctx.main;
    char* const text = ctx.text;
    ReleaseSceneModels(*s); // 0x450040

    // ---- scene-state reset run (0x450093..0x450121) ----------------------
    s->state.accessoryRenderSplitOrder = 0;
    s->SelectGlobalTimelineTrack(GlobalTimelineTrack::Camera);
    s->state.mainModelComboSelection = 0;
    s->state.cameraParentModel = -1;
    s->state.cameraParentBone = 0;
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

    // ---- menu/checkbox reset (0x4500C4..0x45015B) ------------------------
    CheckMenuItem(GetMenu(main), MDS_CMD_TOGGLE_CAMERA_TRACKING, 0);
    SendMessageA(GetDlgItem(main, panel::kFollowCameraCheckbox), BM_SETCHECK, 0, 0);

    s->state.selfShadowMode = 0;                              // 0x450161
    s->state.selfShadowDistance = kSelfShadowDistanceDefault; // flt_52A1D8

    // ---- AVI teardown trio (0x45016D..0x4501B5) --------------------------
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

    s->AviBackgroundEnabled() = 0;
    s->AviBackgroundPath()[0] = L'\0';

    if (s->AviBackgroundTexture() != nullptr) { // 0x4501F0
        s->AviBackgroundTexture()->Release();
        s->AviBackgroundTexture() = nullptr;
    }

    // ---- header-field reads (0x450208..0x450331) -------------------------
    Rd(fd, &s->state.renderW, 4); // A08D4
    Rd(fd, &s->state.renderH, 4); // A08D8
    {
        std::int32_t editFlag = 0;
        Rd(fd, &editFlag, 4);
        if (s->state.floatingWindow == 0)
            s->state.sidebarWidth = editFlag; // A06C8
        else
            s->state.separateWindowSidebarWidth = editFlag; // A0D3C
    }
    Rd(fd, &s->state.cameraFov, 4); // fov
    for (int f = 0; f < 7; ++f) {
        unsigned char b = 0;
        Rd(fd, &b, 1);
        s->UiOptionFlag(f) = (b == 1) ? 1 : 0; // 0x2F8..2FE
    }
    strcpy_s(text, 0x100, ""); // 0x450331

    // ---- UI clear run (0x450334..0x45044C) -------------------------------
    for (int id = panel::kAccPosXEdit; id <= panel::kAccScaleEdit; ++id) { // 0x450340
        HWND item = GetDlgItem(main, id);
        const int len = GetWindowTextLengthA(item);
        SendMessageA(GetDlgItem(main, id), EM_SETSEL, 0, len);
        SendMessageA(GetDlgItem(main, id), EM_REPLACESEL, 0, reinterpret_cast<LPARAM>(text));
    }
    SendMessageA(GetDlgItem(main, panel::kShadowCheckbox), BM_SETCHECK, 0, 0);   // 0x4503BF
    SendMessageA(GetDlgItem(main, panel::kAddBlendCheckbox), BM_SETCHECK, 0, 0); // 0x4503DD
    SendMessageA(GetDlgItem(main, panel::kAccessoryAddBlendCheckbox), BM_SETCHECK, 0,
                 0);                                                            // 0x4503FB
    CheckMenuItem(GetMenu(main), MDS_CMD_TOGGLE_GROUND_SHADOW_TRANSPARENCY, 0); // 0x450418
    EnableMenuItem(GetMenu(main), MDS_CMD_MODEL_DRAW_ORDER, 1);                 // 0x450435
    EnableMenuItem(GetMenu(main), MDS_CMD_MODEL_CALCULATION_ORDER, 1);          // 0x45044C
}

static void ReadModelDisplayKeys(int fd, const PmmModelLoadWorkspace& workspace,
                                 mdl::DisplayKey* keys) {
    const auto readKey = [&](std::int32_t index) {
        mdl::DisplayKey discarded{};
        mdl::DisplayKey& key = keys ? keys[index] : discarded;
        Rd(fd, &key.frame, 4);
        Rd(fd, &key.previous, 4);
        Rd(fd, &key.next, 4);
        std::uint8_t flag = 0;
        Rd(fd, &flag, 1);
        key.visible = flag == 1;
        for (int i = 0; i < workspace.ikCount; ++i) {
            Rd(fd, &flag, 1);
            const int mapped = keys ? workspace.ikIndexMap[i].mappedIndex : -1;
            if (mapped >= 0)
                mdl::IkStates(key)[mapped] = flag == 1;
        }
        for (int i = 0; i < workspace.selectorCount; ++i) {
            mdl::BoneReference parent{};
            Rd(fd, &parent.modelIndex, 4);
            Rd(fd, &parent.boneIndex, 4);
            const int mapped = keys ? workspace.selectorIndexMap[i].mappedIndex : -1;
            if (mapped >= 0) {
                auto* parents = mdl::SelectorStates(key);
                if (index == 0)
                    LogPmmModelStage(fd, "physics-rigid-item", i, mapped, parents);
                parents[mapped] = parent;
            }
        }
        Rd(fd, &flag, 1);
        key.allocated = flag == 1;
    };

    readKey(0);
    std::int32_t count = 0;
    Rd(fd, &count, 4);
    if (keys)
        LogPmmModelStage(fd, "sparse-physics-count", count, workspace.selectorCount, keys);
    for (std::int32_t i = 0; i < count; ++i) {
        std::int32_t index = 0;
        Rd(fd, &index, 4);
        readKey(index);
    }
}

bool ReadModelName(int fd, char (&name)[256]) {
    unsigned char length = 0;
    if (Rd(fd, &length, 1) != 1 || Rd(fd, name, length) != length)
        return false;
    name[length] = '\0';
    return true;
}

bool ReadMapping(int fd, NameMapping& entry) {
    return ReadModelName(fd, entry.name);
}

bool ReadMapping(int fd, IndexMapping& entry) {
    return Rd(fd, &entry.sourceIndex, sizeof entry.sourceIndex) == sizeof entry.sourceIndex;
}

template <class Entry>
bool ReadMappingTable(int fd, std::int32_t& count, std::unique_ptr<Entry[]>& table, bool skip) {
    if (Rd(fd, &count, sizeof count) != sizeof count || count < 0)
        return false;
    if (count == 0)
        return true;
    if (count > _filelengthi64(fd) - _telli64(fd))
        return false;
    if (!skip)
        table = std::make_unique<Entry[]>(count);
    Entry discarded;
    for (int i = 0; i < count; ++i) {
        if (!ReadMapping(fd, skip ? discarded : table[i]))
            return false;
    }
    return true;
}

bool ReadModelStructure(int fd, PmmModelLoadWorkspace& saved) {
    return Rd(fd, &saved.boneGroupCount, 1) == 1 &&
           ReadMappingTable(fd, saved.boneCount, saved.boneNameMap, saved.skipped) &&
           ReadMappingTable(fd, saved.morphCount, saved.morphNameMap, saved.skipped) &&
           ReadMappingTable(fd, saved.ikCount, saved.ikIndexMap, saved.skipped) &&
           ReadMappingTable(fd, saved.selectorCount, saved.selectorIndexMap, saved.skipped);
}

static void SkipModelState(int fd, PmmModelLoadWorkspace& workspace) {
    Rd(fd, &workspace.displayOrder, 1);
    {
        unsigned char b = 0;
        std::int32_t v = 0;
        Rd(fd, &b, 1); // 0x450AB0
        Rd(fd, &v, 4); // 0x450ABD
        for (int i = 0; i < 4; ++i)
            Rd(fd, &v, 4);
        Rd(fd, &b, 1); // 0x450AEF
        for (int i = 0; i < workspace.boneGroupCount; ++i)
            Rd(fd, &b, 1);
        Rd(fd, &v, 4); // 0x450B2F
        Rd(fd, &v, 4);
    }
    for (std::int32_t i = 0; i < workspace.boneCount; ++i) {
        DiscardPmmBoneKey(fd);
    }
    {
        std::int32_t cnt = 0;
        Rd(fd, &cnt, 4); // 0x450C6A
        for (std::int32_t i = 0; i < cnt; ++i) {
            std::int32_t discardedKeyIndex = 0;
            Rd(fd, &discardedKeyIndex, 4);
            DiscardPmmBoneKey(fd);
        }
    }
    for (std::int32_t i = 0; i < workspace.morphCount; ++i) {
        DiscardPmmMorphKey(fd);
    }
    {
        std::int32_t cnt = 0;
        Rd(fd, &cnt, 4); // 0x450E02
        for (std::int32_t i = 0; i < cnt; ++i) {
            std::int32_t discardedKeyIndex = 0;
            Rd(fd, &discardedKeyIndex, 4);
            DiscardPmmMorphKey(fd);
        }
    }
    ReadModelDisplayKeys(fd, workspace, nullptr);
    for (std::int32_t i = 0; i < workspace.boneCount; ++i) {
        std::int32_t v = 0;
        unsigned char b = 0;
        for (int k = 0; k < 7; ++k)
            Rd(fd, &v, 4);
        Rd(fd, &b, 1);
        Rd(fd, &b, 1);
        Rd(fd, &b, 1);
    }
    for (std::int32_t i = 0; i < workspace.morphCount; ++i) {
        std::int32_t v = 0;
        Rd(fd, &v, 4); // 0x45110D
    }
    for (std::int32_t i = 0; i < workspace.ikCount; ++i) {
        unsigned char b = 0;
        Rd(fd, &b, 1); // 0x45113F
    }
    for (std::int32_t i = 0; i < workspace.selectorCount; ++i) {
        std::int32_t v = 0;
        Rd(fd, &v, 4);
        Rd(fd, &v, 4);
        Rd(fd, &v, 4);
        Rd(fd, &v, 4); // 0x451168
    }
    {
        unsigned char b = 0;
        std::int32_t v = 0;
        Rd(fd, &b, 1); // 0x4511AE
        Rd(fd, &v, 4); // 0x4511BB
        Rd(fd, &b, 1); // 0x4511C8
        // x64 0x7FF7CB49A281 (LABEL_97 tail, shared by both
        // skip variants): the last byte lands in the record's
        // +588 slot (the comboSelIndex2 file position) and
        // feeds the success-tail comboSelIndex2 decrement.
        Rd(fd, &workspace.previousDisplayOrder, 1);
    }
}

// ---- 0x452A77..0x45410A: full state load into a (re)loaded model ----
static void ReadModelState(PmmV2LoadContext& ctx, int fd, mdl::ModelRecord* model,
                           PmmModelLoadWorkspace& workspace) {
    auto* const s = ctx.s;
    HWND const main = ctx.main;
    LogPmmModelStage(fd, "state-load", 0, 0, model);
    auto& boneMappings = workspace.boneNameMap;
    auto& morphMappings = workspace.morphNameMap;
    const auto& ikMappings = workspace.ikIndexMap;
    const auto& selectorMappings = workspace.selectorIndexMap;
    Rd(fd, &model->comboSelIndex,
       sizeof model->comboSelIndex); // 0x452A77
    model->comboSelIndex2 = model->comboSelIndex;
    s->state.mainModelComboSelection = model->comboSelIndex;
    {
        unsigned char b = 0;
        Rd(fd, &b, 1); // 0x452ACB
        model->loadComplete = (b == 1) ? 1 : 0;
    }
    Rd(fd, &model->selectedBone,
       sizeof model->selectedBone); // 0x452B18
    if (model->selectedBone >= 0)
        model->selectedBone = workspace.mappedBone(model->selectedBone);
    LogPmmModelStage(fd, "selected-display", model->selectedBone, workspace.boneCount,
                     workspace.boneNameMap.get());
    for (std::int32_t& selectedMorph : model->selectedMorphs) {
        std::int32_t v = 0;
        Rd(fd, &v, 4); // 0x452B6F
        if (workspace.morphsMatch != 0)
            selectedMorph = v;
    }
    {
        unsigned char b = 0;
        Rd(fd, &b, 1); // 0x452BAD
        LogPmmModelStage(fd, "bone-flags", workspace.boneGroupCount, workspace.boneGroupsMatch,
                         model->displayGroups);
        if (workspace.boneGroupsMatch != 0) {
            for (int i = 0; i < workspace.boneGroupCount; ++i) {
                Rd(fd, &b, 1); // 0x452BD9
                model->displayGroups[i].flags = (b == 1) ? 1 : 0;
            }
        } else {
            for (int i = 0; i < workspace.boneGroupCount; ++i)
                Rd(fd, &b, 1);
        }
    }
    Rd(fd, &model->boneListPos,
       sizeof model->boneListPos); // 0x452C77
    Rd(fd, &model->maxFrame,
       sizeof model->maxFrame); // 0x452C92
    LogPmmModelStage(fd, "display-keys", model->boneListPos, model->maxFrame, model->boneKeys);
    // dense display-frame keys with remap (0x452C97..0x453086)
    const std::int32_t extraDisp =
        static_cast<std::int32_t>(model->boneCount) - workspace.boneCount;
    for (std::int32_t i = 0; i < workspace.boneCount; ++i) {
        mdl::BoneKey* keys = model->boneKeys;
        NameMapping& mapping = boneMappings[i];
        LogPmmModelStage(fd, "display-key-item", i, workspace.bonesMatch, &keys[i]);
        if (workspace.bonesMatch != 0) {
            ReadPmmBoneKey<PmmStream::V2>(fd, keys[i]);
        } else {
            const std::int32_t m = mapping.mappedIndex;
            if (m < 0) {
                mdl::BoneKey discardedKey{};
                ReadPmmBoneKey<PmmStream::V2>(fd, discardedKey);
                mapping.frameOffset = static_cast<std::int32_t>(discardedKey.next);
                if (mapping.frameOffset != 0)
                    mapping.frameOffset += extraDisp;
            } else {
                ReadPmmBoneKey<PmmStream::V2>(fd, keys[m]);
                if (keys[m].next != 0)
                    keys[m].next += extraDisp;
            }
        }
        LogPmmModelStage(fd, "display-key-done", i, workspace.bonesMatch, &keys[i]);
    }
    // sparse display-frame keys (0x453087..0x453265)
    {
        std::int32_t cnt = 0;
        Rd(fd, &cnt, 4);
        for (std::int32_t i = 0; i < cnt; ++i) {
            std::int32_t frame = 0;
            Rd(fd, &frame, 4);
            frame += extraDisp;
            mdl::BoneKey* keys = model->boneKeys;
            LogPmmModelStage(fd, "sparse-display-item", i, frame, &keys[frame]);
            ReadPmmBoneKey<PmmStream::V2>(fd, keys[frame]);
            if (keys[frame].previous >= static_cast<std::uint32_t>(workspace.boneCount))
                keys[frame].previous += extraDisp;
            if (keys[frame].next != 0)
                keys[frame].next += extraDisp;
            LogPmmModelStage(fd, "sparse-display-done", i, frame, &keys[frame]);
        }
    }
    LogPmmModelStage(fd, "display-section-complete", 0, 0, model->boneKeys);
    // chain-head fixups when the table did not match
    if (workspace.bonesMatch == 0) { // 0x45326F
        mdl::BoneKey* keys = model->boneKeys;
        for (std::int32_t i = 0; i < workspace.boneCount; ++i) {
            const NameMapping& mapping = boneMappings[i];
            const std::int32_t m = mapping.mappedIndex;
            if (m < 0) {
                for (std::int32_t j = mapping.frameOffset; j != 0;) {
                    const std::int32_t next = keys[j].next;
                    // x64 0x7FF7CB49C470..0x7FF7CB49C563:
                    // the dead-key sweep also zeroes next
                    // (+8) and seeds rotation w with the
                    // 0x3F800000 literal; only then is the
                    // saved next used to advance.
                    keys[j].frame = 0;
                    keys[j].previous = 0;
                    keys[j].next = 0;
                    keys[j].allocated = 0;
                    keys[j].position[0] = keys[j].position[1] = keys[j].position[2] = 0.0f;
                    keys[j].rotation[0] = keys[j].rotation[1] = keys[j].rotation[2] = 0.0f;
                    keys[j].rotation[3] = 1.0f;
                    j = next;
                }
            } else {
                keys[keys[m].next].previous = m;
            }
        }
    }
    // dense morph keys (0x453427..0x4535B6) + sparse (0x4535C2..)
    const std::int32_t extraMorph =
        static_cast<std::int32_t>(model->morphCount) - workspace.morphCount;
    for (std::int32_t i = 0; i < workspace.morphCount; ++i) {
        mdl::MorphKey* keys = model->morphKeys;
        NameMapping& mapping = morphMappings[i];
        if (workspace.morphsMatch != 0) {
            ReadPmmMorphKey(fd, keys[i]);
        } else {
            const std::int32_t m = mapping.mappedIndex;
            if (m < 0) {
                mdl::MorphKey discardedKey{};
                ReadPmmMorphKey(fd, discardedKey);
                mapping.frameOffset = static_cast<std::int32_t>(discardedKey.next);
                if (mapping.frameOffset != 0)
                    mapping.frameOffset += extraMorph;
            } else {
                ReadPmmMorphKey(fd, keys[m]);
                if (keys[m].next != 0)
                    keys[m].next += extraMorph;
            }
        }
    }
    {
        std::int32_t cnt = 0;
        Rd(fd, &cnt, 4); // 0x4535C2
        LogPmmModelStage(fd, "sparse-morph-count", cnt, workspace.morphCount, model->morphKeys);
        for (std::int32_t i = 0; i < cnt; ++i) {
            std::int32_t frame = 0;
            Rd(fd, &frame, 4);
            frame += extraMorph;
            mdl::MorphKey* keys = model->morphKeys;
            ReadPmmMorphKey(fd, keys[frame]);
            if (keys[frame].previous >= static_cast<std::uint32_t>(workspace.morphCount))
                keys[frame].previous += extraMorph;
            if (keys[frame].next != 0)
                keys[frame].next += extraMorph;
        }
    }
    if (workspace.morphsMatch == 0) { // 0x45369C
        mdl::MorphKey* keys = model->morphKeys;
        for (std::int32_t i = 0; i < workspace.morphCount; ++i) {
            const NameMapping& mapping = morphMappings[i];
            const std::int32_t m = mapping.mappedIndex;
            if (m < 0) {
                for (std::int32_t j = mapping.frameOffset; j != 0;) {
                    const std::int32_t next = keys[j].next;
                    // x64 0x7FF7CB49C8A1..0x7FF7CB49C8E8:
                    // frame/previous/next (+0/+4/+8), the
                    // value dword (+12) and the allocated
                    // byte (+16) are all cleared.
                    keys[j].frame = 0;
                    keys[j].previous = 0;
                    keys[j].next = 0;
                    keys[j].allocated = 0;
                    keys[j].value = 0.0f;
                    j = next;
                }
            } else {
                keys[keys[m].next].previous = m;
            }
        }
    }
    LogPmmModelStage(fd, "morph-section-complete", 0, 0, model->morphKeys);
    // Display/IK/external-parent key record 0 + sparse (0x4537D6..0x453B57)
    LogPmmModelStage(fd, "physics-section", workspace.ikCount, workspace.selectorCount,
                     model->displayKeys);
    ReadModelDisplayKeys(fd, workspace, model->displayKeys);
    LogPmmModelStage(fd, "physics-section-complete", 0, 0, model->displayKeys);
    // current pose: per display frame (0x453B72..0x453E15)
    {
        LogPmmModelStage(fd, "pose-display", workspace.boneCount,
                         static_cast<std::int32_t>(model->boneCount), model->boneTable);
        for (std::int32_t i = 0; i < workspace.boneCount; ++i) {
            const std::int32_t m = boneMappings[i].mappedIndex;
            if (m < 0) {
                std::int32_t v = 0;
                unsigned char b = 0;
                for (int k = 0; k < 7; ++k)
                    Rd(fd, &v, 4);
                Rd(fd, &b, 1);
                Rd(fd, &b, 1);
                Rd(fd, &b, 1);
            } else {
                mdl::BoneRecord& bone = model->boneTable[m];
                Rd(fd, bone.trans, sizeof bone.trans);
                Rd(fd, bone.rotQuat, sizeof bone.rotQuat);
                unsigned char b = 0;
                Rd(fd, &b, 1);
                bone.physicsDisabled = (b == 1) ? 1 : 0;
                Rd(fd, &b, 1);
                model->bonePhysicsState[m] = (b == 1) ? 1 : 0;
                Rd(fd, &b, 1);
                model->boneSelection[m] = (b == 1) ? 1 : 0;
            }
        }
    }
    LogPmmModelStage(fd, "pose-display-complete", 0, 0, model->boneTable);
    // current pose: per morph (0x453E19..0x453E89)
    {
        for (std::int32_t i = 0; i < workspace.morphCount; ++i) {
            const std::int32_t m = morphMappings[i].mappedIndex;
            if (m < 0) {
                std::int32_t v = 0;
                Rd(fd, &v, 4);
            } else {
                Rd(fd, &model->morphs[m].value, sizeof(float));
            }
        }
    }
    LogPmmModelStage(fd, "pose-morph-complete", 0, 0, model->morphs);
    // current pose: per IK (0x453E8B..0x453F0F)
    {
        for (std::int32_t i = 0; i < workspace.ikCount; ++i) {
            unsigned char b = 0;
            Rd(fd, &b, 1);
            const std::int32_t m = ikMappings[i].mappedIndex;
            if (m >= 0)
                model->ikChains[m].enabled = (b == 1) ? 1 : 0;
        }
    }
    LogPmmModelStage(fd, "pose-ik-complete", 0, 0, model->ikChains);
    EnableMenuItem(GetMenu(main), MDS_CMD_MODEL_DRAW_ORDER, 0);        // 0x453F26
    EnableMenuItem(GetMenu(main), MDS_CMD_MODEL_CALCULATION_ORDER, 0); // 0x453F41
    // current pose: per rigid (0x453F47..0x454040)
    {
        LogPmmModelStage(fd, "pose-rigid", workspace.selectorCount, model->boneOrderCount,
                         model->boneOrderTable);
        for (std::int32_t i = 0; i < workspace.selectorCount; ++i) {
            SelectorStateSnapshot saved;
            Rd(fd, &saved.windowStart, 4); // 0x453F6B
            Rd(fd, &saved.windowEnd, 4);
            Rd(fd, &saved.linkedModel, 4);
            Rd(fd, &saved.linkedBone, 4);
            const std::int32_t m = selectorMappings[i].mappedIndex;
            LogPmmModelStage(fd, "pose-rigid-item", i, m, model->boneOrderTable);
            if (m >= 0) {
                mdl::BoneOrderEntry& selector = model->boneOrderTable[m];
                selector.windowStart = saved.windowStart;
                selector.windowEnd = saved.windowEnd;
                selector.linkedModel = saved.linkedModel;
                selector.linkedBone = saved.linkedBone;
            }
        }
    }
    LogPmmModelStage(fd, "pose-rigid-complete", 0, 0, model->boneOrderTable);
    {
        unsigned char b = 0;
        Rd(fd, &b, 1); // 0x45404E
        model->additiveBlend = (b == 1) ? 1 : 0;
    }
    Rd(fd, &model->edgeScale, sizeof(float));
    {
        unsigned char b = 0;
        Rd(fd, &b, 1); // 0x4540A7
        model->shadowEnabled = (b == 1) ? 1 : 0;
    }
    Rd(fd, &model->comboSelIndex2, sizeof(std::uint8_t));
    LogPmmModelStage(fd, "model-state-complete", workspace.modelSlot, 0, model);
    LogPmmHeapState(fd, "after-model-state");
}

enum class ModelProblem { MissingFile, StructureMismatch };
enum class ModelAction { Continue, Locate, Skip, Abort };
enum class MigrationChoice : INT_PTR { First = IDOK, Cancel = IDCANCEL, Second = 3, Third, Fourth };

INT_PTR CALLBACK PmmMigrationDialogProc(HWND dialog, UINT message, WPARAM command, LPARAM) {
    constexpr int prompt = 686;
    constexpr int firstButton = 687;
    constexpr MigrationChoice choices[] = {MigrationChoice::First, MigrationChoice::Second,
                                           MigrationChoice::Third, MigrationChoice::Fourth};
    if (message == WM_INITDIALOG) {
        SetWindowTextA(GetDlgItem(dialog, prompt), g_Block->state.statusText);
    } else if (message == WM_COMMAND) {
        const int id = LOWORD(command);
        if (id == IDCANCEL)
            EndDialog(dialog, IDCANCEL);
        else if (id >= firstButton && id < firstButton + _countof(choices))
            EndDialog(dialog, static_cast<INT_PTR>(choices[id - firstButton]));
    }
    return FALSE;
}

ModelAction AskModelAction(const PmmV2LoadContext& ctx, ModelProblem problem) {
    const bool missing = problem == ModelProblem::MissingFile;
    const bool english = ctx.s->EnglishUI() != 0;
    const int resource = missing
        ? (english ? MDS_DLG_PMM_MISSING_MODEL_EN : MDS_DLG_PMM_MISSING_MODEL_JP)
        : (english ? MDS_DLG_PMM_MODEL_MISMATCH_EN : MDS_DLG_PMM_MODEL_MISMATCH_JP);
    const auto choice = static_cast<MigrationChoice>(DialogBoxParamA(
        ctx.hInst, MAKEINTRESOURCEA(resource), ctx.main, PmmMigrationDialogProc, 0));
    // The mismatch dialog adds "fit to this model" before the three common actions.
    switch (choice) {
    case MigrationChoice::First:
        return missing ? ModelAction::Locate : ModelAction::Continue;
    case MigrationChoice::Second:
        return missing ? ModelAction::Skip : ModelAction::Locate;
    case MigrationChoice::Third:
        return missing ? ModelAction::Abort : ModelAction::Skip;
    case MigrationChoice::Fourth:
        return missing ? ModelAction::Continue : ModelAction::Abort;
    case MigrationChoice::Cancel:
        return ModelAction::Abort;
    }
    return ModelAction::Continue;
}

bool LocateAndLoadModel(PmmV2LoadContext& ctx, mdl::ModelRecord* model) {
    auto& app = *ctx.s;
    const auto rememberFolder = [&] {
        return (GetMenuState(GetMenu(ctx.main), MDS_CMD_TOGGLE_PREVIOUS_FOLDER, MF_BYCOMMAND) &
                MF_CHECKED) != 0;
    };
    SetCurrentDirectoryW(app.ExeDir());
    ctx.ofnFile[0] = L'\0';
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = app.state.floatingWindow ? app.FloatingWindow() : ctx.main;
    ofn.lpstrFilter = kModelFileFilter;
    ofn.lpstrFile = ctx.ofnFile;
    ofn.nMaxFile = _countof(ctx.ofnFile);
    ofn.Flags = OFN_FILEMUSTEXIST;
    ofn.lpstrInitialDir = rememberFolder() ? reinterpret_cast<LPCWSTR>(app.state.dirModel)
                                          : kWUserModel;
    ofn.lpstrDefExt = L"pmd;pmx";
    ofn.nMaxFileTitle = _countof(ctx.ofnTitle);
    ofn.lpstrFileTitle = ctx.ofnTitle;
    ofn.lpstrTitle = app.EnglishUI() ? L"load model" : reinterpret_cast<LPCWSTR>(kWOpenFile);
    if (!GetOpenFileNameW(&ofn))
        return false;
    if (rememberFolder()) {
        const auto* dir = ExtractDirFromPath(ctx.paths->projectDirectory, ctx.ofnFile);
        wcscpy_s(reinterpret_cast<wchar_t*>(app.state.dirModel), 1000, dir);
    }
    if (ModelLoadPMD(model, ctx.main, ctx.ofnFile, ctx.wrap,
                     static_cast<int>(reinterpret_cast<std::uintptr_t>(app.state.exeDir)),
                     0, app.EnglishUI(), app.Physics(), *ctx.paths))
        return true;

    if (app.EnglishUI())
        MessageBoxA(ctx.main, "Cannot open the model file", "open file", MB_OK);
    else
        MessageBoxA(ctx.main, kJpCannotOpenModel, kJpOpenCaption, MB_OK);
    return false;
}

template <class Record>
bool MatchNames(NameMapping* saved, int count, const Record* records, std::uint32_t recordCount) {
    const bool sameCount = static_cast<std::uint32_t>(count) == recordCount;
    bool identical = sameCount;
    for (int i = 0; i < count; ++i) {
        auto& entry = saved[i];
        // Keep the original index for duplicate names that are already in place.
        if (sameCount && std::strcmp(entry.name, records[i].name) == 0) {
            entry.mappedIndex = i;
            continue;
        }
        identical = false;
        entry.mappedIndex = -1;
        for (std::uint32_t j = 0; j < recordCount; ++j) {
            if (std::strcmp(entry.name, records[j].name) == 0) {
                entry.mappedIndex = static_cast<int>(j);
                break;
            }
        }
    }
    return identical;
}

template <class Record>
int FindBoneEntry(const Record* entries, std::uint32_t count, int bone, std::uint32_t first) {
    for (std::uint32_t i = first; i < count; ++i) {
        if (entries[i].boneIndex == bone)
            return static_cast<int>(i);
    }
    return -1;
}

void MatchModelStructure(PmmModelLoadWorkspace& saved, const mdl::ModelRecord& model) {
    saved.boneGroupsMatch = saved.boneGroupCount == model.groupCount;
    saved.bonesMatch = MatchNames(saved.boneNameMap.get(), saved.boneCount, model.boneTable,
                                  model.boneCount);
    saved.morphsMatch = MatchNames(saved.morphNameMap.get(), saved.morphCount, model.morphs,
                                   model.morphCount);
    for (int i = 0; i < saved.ikCount; ++i) {
        auto& entry = saved.ikIndexMap[i];
        entry.mappedIndex = FindBoneEntry(model.ikChains, model.ikChainCount,
                                          saved.mappedBone(entry.sourceIndex), 0);
    }
    for (int i = 0; i < saved.selectorCount; ++i) {
        auto& entry = saved.selectorIndexMap[i];
        entry.mappedIndex = entry.sourceIndex == -1
                                ? 0
                                : FindBoneEntry(model.boneOrderTable, model.boneOrderCount,
                                                saved.mappedBone(entry.sourceIndex), 1);
    }
}

ModelAction CheckModelStructure(PmmV2LoadContext& ctx, const PmmModelLoadWorkspace& saved,
                                bool replacement) {
    auto& app = *ctx.s;
    if (app.EnglishUI()) {
        const char* format = replacement ? "This model structure is different from pmm too. file:%s"
                                         : "Model structure is different from pmm. file:%s";
        sprintf_s(app.state.statusText, 256, format, saved.sourceName);
    } else {
        sprintf_s(app.state.statusText, 256, replacement ? kJpStructFmt : kJpQuoted,
                  saved.modelName);
    }
    if (saved.bonesMatch && saved.morphsMatch)
        return ModelAction::Continue;
    return AskModelAction(ctx, ModelProblem::StructureMismatch);
}

void ClearModelSlot(mdl::ModelRecord*& slot) {
    if (slot) {
        DeleteModel(slot, 1);
        slot = nullptr;
    }
}

void CreateModelInSlot(mdl::ModelRecord*& slot) {
    slot = new mdl::ModelRecord{};
    ModelInitDefaults(slot);
}

bool ReadSceneModel(PmmV2LoadContext& ctx, int fd, PmmModelLoadWorkspace& saved) {
    auto& app = *ctx.s;
    unsigned char slot = 0;
    if (Rd(fd, &slot, 1) != 1 || slot >= kModelSlotCount || ctx.slots[slot])
        return false;

    saved.modelSlot = slot;
    auto& model = ctx.slots[slot];
    CreateModelInSlot(model);
    if (!ReadModelName(fd, saved.modelName) || !ReadModelName(fd, saved.sourceName) ||
        Rd(fd, ctx.text, sizeof ctx.text) != sizeof ctx.text)
        return false;

    ResolveAnsiUserFile(ctx.wrap, ctx.text, ctx.widePath, _countof(ctx.widePath), *ctx.paths);
    LogPmmModelAttempt(ctx.text, ctx.widePath, ctx.wrap, app.Physics(), false);
    const bool loaded = ModelLoadPMD(
        model, ctx.main, ctx.widePath, ctx.wrap,
        static_cast<int>(reinterpret_cast<std::uintptr_t>(app.state.exeDir)), 0, app.EnglishUI(),
        app.Physics(), *ctx.paths);
    LogPmmModelAttempt(ctx.text, ctx.widePath, ctx.wrap, app.Physics(), loaded);
    LogPmmModelStage(fd, "model-loaded", 0, 0, model);
    LogPmmHeapState(fd, "after-model-load");

    if (!loaded) {
        if (app.EnglishUI())
            sprintf_s(app.state.statusText, 256, "Cannot open the model file:%s", saved.sourceName);
        else
            sprintf_s(app.state.statusText, 256, kJpQuoted, saved.modelName);
        const auto action = AskModelAction(ctx, ModelProblem::MissingFile);
        if (action == ModelAction::Abort ||
            (action == ModelAction::Locate && !LocateAndLoadModel(ctx, model)))
            return false;
        if (action == ModelAction::Skip) {
            ClearModelSlot(model);
            saved.skipped = true;
        }
    }

    if (!ReadModelStructure(fd, saved))
        return false;

    bool replacement = false;
    while (!saved.skipped) {
        MatchModelStructure(saved, *model);
        LogPmmModelStage(fd, "mapping-complete", saved.boneCount, model->boneCount, model);
        switch (CheckModelStructure(ctx, saved, replacement)) {
        case ModelAction::Continue:
            ReadModelState(ctx, fd, model, saved);
            return true;
        case ModelAction::Locate:
            ClearModelSlot(model);
            CreateModelInSlot(model);
            if (!LocateAndLoadModel(ctx, model))
                return false;
            replacement = true;
            break;
        case ModelAction::Skip:
            ClearModelSlot(model);
            saved.skipped = true;
            break;
        case ModelAction::Abort:
            return false;
        }
    }
    SkipModelState(fd, saved);
    return true;
}

// ---- 0x454127..0x454213: post-loop quirk + free/NULL the four tracks
// and the 255 accessory objects/tracks ---------------------------------
static void ReleaseSceneTracks(PmmV2LoadContext& ctx, int fd) {
    auto* const s = ctx.s;
    mdl::ModelRecord** const slots = ctx.slots;
    // ---- post-loop quirk (0x454127) --------------------------------------
    if (slots[s->SelectedModelSlot()] == nullptr && s->CameraMode() == 0)
        s->CameraMode() = 1;

    // ---- track free + null (0x45413B..0x454213) ---------------------------
    LogPmmModelStage(fd, "accessory-track-174-after-model-loop", 0, 0, s->AccessoryKeys(174));
    LogPmmHeapState(fd, "after-model-loop");
    ReleaseGlobalTimelineTracks(*s); // 0x45413B
    LogPmmModelStage(fd, "global-track-clear-complete", 0, 0, nullptr);
    ReleaseAccessoriesAndTracks(*s); // 0x4541D9
    LogPmmModelStage(fd, "track-clear-complete", 0, 0, nullptr);
    LogPmmModelStage(fd, "overlay-buffer-after-track-clear", 0, 0, s->OverlayVertices());
}

// ---- 0x454230..0x454C8A: UI combo reset run + model re-population by
// order byte + register list per edit mode ------------------------------
static void LoadSceneV2_ResetCombos(PmmV2LoadContext& ctx) {
    auto* const s = ctx.s;
    HWND const main = ctx.main;
    mdl::ModelRecord** const slots = ctx.slots;
    // ---- UI combo reset run (0x454230..0x454C8A) --------------------------
    SendMessageA(GetDlgItem(main, panel::kMainComboModel), CB_RESETCONTENT, 0, 0);
    if (s->EnglishUI() != 0)
        SendMessageA(GetDlgItem(main, panel::kMainComboModel), CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>("camera/light/accessory"));
    else
        SendMessageW(GetDlgItem(main, panel::kMainComboModel), CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(kWCamLight));
    SendMessageA(GetDlgItem(main, panel::kMainComboGround), CB_RESETCONTENT, 0, 0);
    if (s->EnglishUI() != 0)
        SendMessageA(GetDlgItem(main, panel::kMainComboGround), CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>("ground"));
    else
        SendMessageW(GetDlgItem(main, panel::kMainComboGround), CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(kWGround));
    SendMessageA(GetDlgItem(main, panel::kMainComboNormal), CB_RESETCONTENT, 0, 0);
    if (s->EnglishUI() != 0)
        SendMessageA(GetDlgItem(main, panel::kMainComboNormal), CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(kNon));
    else
        SendMessageW(GetDlgItem(main, panel::kMainComboNormal), CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(kWNashi));
    SendMessageA(GetDlgItem(main, panel::kBoneRegisterCombo), CB_RESETCONTENT, 0, 0);
    // x64 load twin sub_7FF7CB498E30: every post-read slot walk runs to 255
    // (0xFF counters at 0x7FF7CB49D33A..0x7FF7CB4A2A3A in the load tail).
    for (int j = 0; j < kModelSlotCount; ++j) { // 0x454766
        int found = 0;
        while (found < kModelSlotCount &&
               (slots[found] == nullptr || slots[found]->comboSelIndex != j))
            ++found;
        // 0x45478A..0x454897: a missing display-order value advances to
        // the next value; it does not terminate the rebuild.  PMM model IDs
        // normally start at one because combo item zero is camera mode, so
        // breaking here discarded every loaded model at the very first pass.
        if (found >= kModelSlotCount)
            continue;
        const char* name = s->EnglishUI() != 0 ? slots[found]->nameEn : slots[found]->name;
        SendMessageA(GetDlgItem(main, panel::kMainComboModel), CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(name));
        SendMessageA(GetDlgItem(main, panel::kMainComboGround), CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(name));
        SendMessageA(GetDlgItem(main, panel::kMainComboNormal), CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(name));
    }
    SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_RESETCONTENT, 0, 0); // 0x4548BB
    if (s->CameraMode() != 0) {
        if (s->EnglishUI() != 0) {
            SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>("x axis move"));
            SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>("y axis move"));
            SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>("z axis move"));
            SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>("rotation"));
            SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>("distance"));
            SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>("view angle"));
            SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>("all"));
        } else {
            SendMessageW(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(kWXMove));
            SendMessageW(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(kWYMove));
            SendMessageW(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(kWZMove));
            SendMessageW(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(kWRot));
            SendMessageW(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(kWDist));
            SendMessageW(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(kWViewAng));
            SendMessageW(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(kWAll));
        }
        SendMessageA(GetDlgItem(main, panel::kMainComboModel), CB_SETCURSEL, 0, 0);
    } else {
        if (s->EnglishUI() != 0) {
            SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>("x axis move"));
            SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>("y axis move"));
            SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>("z axis move"));
            SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>("rotation"));
            SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>("all"));
        } else {
            SendMessageW(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(kWXMove));
            SendMessageW(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(kWYMove));
            SendMessageW(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(kWZMove));
            SendMessageW(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(kWRot));
            SendMessageW(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(kWAll));
        }
        SendMessageA(GetDlgItem(main, panel::kMainComboModel), CB_SETCURSEL,
                     slots[s->SelectedModelSlot()]->comboSelIndex, 0);
        PostLoadInit(slots[s->SelectedModelSlot()]);
    }
    SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_SETCURSEL, 3, 0); // 0x454C8A
}

// ---- 0x454C9A..0x454DFB: track re-allocation + defaults + 255
// accessory tracks ------------------------------------------------------
static void LoadSceneV2_ReallocateTracks(PmmV2LoadContext& ctx) {
    auto* const s = ctx.s;
    D3DRenderer* const wrap = ctx.wrap;
    mdl::AccessoryRecord** const accs = ctx.accs;
    mdl::AccessoryKey** const accTracks = ctx.accTracks;
    // ---- track re-allocation (0x454C95..0x454DFB) -------------------------
    ctx.cameraKeys = s->CameraKeys() = NewZeroedTrack<mdl::CameraKey>();
    ctx.lightKeys = s->LightKeys() = NewZeroedTrack<mdl::LightKey>();
    ctx.selfShadowKeys = s->ShadowKeys() = NewZeroedTrack<mdl::SelfShadowKey>();
    ctx.gravityKeys = s->GravityKeys() = NewZeroedTrack<mdl::GravityKey>();
    ctx.selfShadowKeys[0].mode = wrap->postProcessEnabled ? 1 : 0; // 0x454D0D
    ctx.selfShadowKeys[0].distance = 0.01125f;                     // flt_52A1D8
    s->state.selfShadowMode = 1;                                   // 0x454D3B
    s->state.selfShadowEnabled = 0;
    ctx.gravityKeys[0].noise = 10;
    ctx.gravityKeys[0].acceleration = 9.8000002f;
    ctx.gravityKeys[0].direction[1] = -1.0f;
    for (std::size_t i = 0; i < kGlobalKeyCapacity; ++i) // 0x454D92
        ctx.cameraKeys[i].parentModel = -1;
    for (int i = 0; i < mdl::kAccessorySlotCount; ++i) {
        auto* const keys = NewZeroedTrack<mdl::AccessoryKey>();
        accTracks[i] = keys;
        keys[0].visible = 1;
        keys[0].parentModel = -1;
        keys[0].scale = 1.0f;
        keys[0].opacity = 1.0f;
        accs[i] = nullptr;
    }
}

// ---- 0x454E07..0x455286: camera track read + camera misc + frame UI --
static void LoadSceneV2_CameraTrack(PmmV2LoadContext& ctx, int fd) {
    auto* const s = ctx.s;
    HWND const main = ctx.main;
    char* const text = ctx.text;
    mdl::CameraKey* const cameraKeys = ctx.cameraKeys;
    // ---- camera track read (0x454E07..0x455286) ---------------------------
    {
        // Record shape (0x28 head + parent dwords + interpolation + tail)
        // lives in pmm_io_common.hpp ReadPmmCameraKey.
        ReadPmmCameraKey<PmmStream::V2>(fd, cameraKeys[0]);
        std::int32_t cnt = 0;
        Rd(fd, &cnt, 4); // 0x454F23
        for (std::int32_t i = 0; i < cnt; ++i) {
            std::int32_t frame = 0;
            Rd(fd, &frame, 4);
            ReadPmmCameraKey<PmmStream::V2>(fd, cameraKeys[frame]);
        }
    }
    // camera misc (0x4550F5..0x45518C)
    Rd(fd, &s->state.cameraPosition[0], 4);
    Rd(fd, &s->state.cameraPosition[1], 4);
    Rd(fd, &s->state.cameraPosition[2], 4);
    Rd(fd, &s->state.viewOffsetX, 4);
    Rd(fd, &s->state.viewOffsetY, 4);
    Rd(fd, &s->state.cameraDistance, 4);
    Rd(fd, &s->state.cameraPitch, 4);
    Rd(fd, &s->state.cameraYaw, 4);
    Rd(fd, &s->state.cameraRoll, 4);
    {
        unsigned char b = 0;
        Rd(fd, &b, 1);
        s->state.cameraPerspective = (b == 1) ? 1 : 0;
    }
    // frame UI (0x4551AD..0x455276)
    {
        const int frame = static_cast<int>(s->state.cameraFov); // 0x9E1E8
        // 0x405 = TBM_SETPOS (0x4551B0: wParam 1 = redraw, lParam frame).
        SendMessageA(GetDlgItem(main, panel::kFovSlider), TBM_SETPOS, 1, frame);
        SendMessageA(GetDlgItem(main, panel::kFovEdit), EM_SETSEL, 0,
                     GetWindowTextLengthA(GetDlgItem(main, panel::kFovEdit)));
        sprintf_s(text, 0x100, "%3d", frame);
        SendMessageA(GetDlgItem(main, panel::kFovEdit), EM_REPLACESEL, 0,
                     reinterpret_cast<LPARAM>(text));
        SendMessageA(GetDlgItem(main, panel::kPerspectiveCheckbox), BM_SETCHECK,
                     s->state.cameraPerspective != 0 ? 1 : 0, 0);
    }
}

// ---- 0x455286..0x45593E: light track read + light misc + rgb/direction
// slider UI --------------------------------------------------------------
static void LoadSceneV2_LightTrack(PmmV2LoadContext& ctx, int fd) {
    auto* const s = ctx.s;
    HWND const main = ctx.main;
    char* const text = ctx.text;
    mdl::LightKey* const lightKeys = ctx.lightKeys;
    // ---- light track read (0x455286..0x4554D3) ----------------------------
    {
        // Record shape (37 stream bytes) lives in pmm_io_common.hpp
        // ReadPmmLightKey - byte-identical to the v1 reader.
        ReadPmmLightKey(fd, lightKeys[0]);
        std::int32_t cnt = 0;
        Rd(fd, &cnt, 4); // 0x455353
        for (std::int32_t i = 0; i < cnt; ++i) {
            std::int32_t frame = 0;
            Rd(fd, &frame, 4);
            ReadPmmLightKey(fd, lightKeys[frame]);
        }
    }
    // light misc + rgb/direction UI (0x4554D3..0x45592E)
    Rd(fd, s->LightColor() + 0, sizeof(float));
    Rd(fd, s->LightColor() + 1, sizeof(float));
    Rd(fd, s->LightColor() + 2, sizeof(float));
    Rd(fd, s->LightDirection() + 0, sizeof(float));
    Rd(fd, s->LightDirection() + 1, sizeof(float));
    Rd(fd, s->LightDirection() + 2, sizeof(float));
    {
        const int sliderIds[] = {panel::kLightColorSliderR, panel::kLightColorSliderG,
                                 panel::kLightColorSliderB, panel::kLightDirSliderX,
                                 panel::kLightDirSliderY,   panel::kLightDirSliderZ};
        const int editIds[] = {panel::kLightColorEditR, panel::kLightColorEditG,
                               panel::kLightColorEditB, panel::kLightDirEditX,
                               panel::kLightDirEditY,   panel::kLightDirEditZ};
        const float values[] = {s->LightColor()[0],     s->LightColor()[1],
                                s->LightColor()[2],     s->LightDirection()[0],
                                s->LightDirection()[1], s->LightDirection()[2]};
        for (int k = 0; k < 6; ++k) {
            const double scale = k < 3 ? 256.0 : 100.0;
            // 0x405 = TBM_SETPOS, same shape as the frame slider.
            SendMessageA(GetDlgItem(main, sliderIds[k]), TBM_SETPOS, 1,
                         static_cast<int>(values[k] * scale));
            HWND item = GetDlgItem(main, editIds[k]);
            SendMessageA(item, EM_SETSEL, 0, GetWindowTextLengthA(item));
            if (k < 3)
                sprintf_s(text, 0x100, "%3d", static_cast<int>(values[k] * 256.0));
            else
                sprintf_s(text, 0x100, "%+3.1f", values[k]);
            SendMessageA(item, EM_REPLACESEL, 0, reinterpret_cast<LPARAM>(text));
        }
    }
}

// ---- 0x45593E..0x456617: accessory-shadow name list + accessory block
// (locate-and-retry dialog; the two abort paths return false) -----------
static SceneReadResult ReadSceneAccessories(PmmV2LoadContext& ctx, int fd) {
    auto* const s = ctx.s;
    HWND const main = ctx.main;
    PathResolutionWorkspace& paths = *ctx.paths;
    D3DRenderer* const wrap = ctx.wrap;
    mdl::AccessoryRecord** const accs = ctx.accs;
    mdl::AccessoryKey** const accTracks = ctx.accTracks;
    char* const text = ctx.text;
    char* const mbPath = ctx.mbPath;
    wchar_t* const wideTmp = ctx.wideTmp;
    wchar_t* const ofnFile = ctx.ofnFile;
    wchar_t* const ofnTitle = ctx.ofnTitle;
    // ---- light-misc tail (0x45593E..0x45595E) -----------------------------
    Rd(fd, &s->SelectedAccessorySlot(), 1);
    Rd(fd, &s->DisplayObjectListScrollPosition(), 4);
    if (s->SelectedAccessorySlot() >= mdl::kAccessorySlotCount)
        return SceneReadResult::Cancelled;

    // ---- accessory block (0x455955..0x456617) ------------------------------
    SendMessageA(GetDlgItem(main, panel::kAccessoryCombo), CB_RESETCONTENT, 0, 0);
    SendMessageA(GetDlgItem(main, panel::kAttachBoneCombo), CB_RESETCONTENT, 0, 0);
    unsigned char accCount = 0;
    Rd(fd, &accCount, 1); // 0x455999
    EnableMenuItem(GetMenu(main), MDS_CMD_ACCESSORY_SETTINGS, accCount == 0 ? 1 : 0);
    LogPmmModelStage(fd, "accessory-count", accCount, 0, s->OverlayVertices());
    for (unsigned char i = 0; i < accCount; ++i) {
        Rd(fd, text, 0x64); // 0x4559EB
        SendMessageA(GetDlgItem(main, panel::kAccessoryCombo), CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(text));
    }
    char accName[0x64];
    for (unsigned char i = 0; i < accCount; ++i) {
        unsigned char accSlot = 0;
        Rd(fd, &accSlot, 1); // 0x455A3F
        if (accSlot >= mdl::kAccessorySlotCount || accs[accSlot])
            return SceneReadResult::Cancelled;
        accs[accSlot] = new mdl::AccessoryRecord{};
        InitAccessoryRecord(accs[accSlot]); // 0x4C4760
        Rd(fd, accName, 0x64);              // 0x455ABE
        Rd(fd, mbPath, 0x100);              // 0x455AD1
        ResolveAnsiUserFile(wrap, mbPath, wideTmp, 0x100, paths);
        if (!LoadAccessoryObject(s, accs[accSlot], wideTmp)) { // 0x4C5F40
            if (s->EnglishUI() != 0)
                sprintf_s(text, 0x100,
                          "Cannot open file:%s.\n\nPlease select accessory "
                          "of %s.",
                          accName, accName);
            else
                sprintf_s(text, 0x100, kJpCannotOpenAcc, accName, accName);
            MessageBoxA(main, text, s->EnglishUI() != 0 ? "open file" : kJpOpenCaption, 0);
            SetCurrentDirectoryW(reinterpret_cast<const wchar_t*>(s->state.exeDir));
            ofnFile[0] = L'\0';
            OPENFILENAMEW ofn;
            std::memset(&ofn, 0, sizeof(ofn));
            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner =
                s->state.floatingWindow ? reinterpret_cast<HWND>(s->state.floatingWindow) : main;
            ofn.lpstrFilter = s->EnglishUI() ? kMissingAccessoryFilterEn : kAccessoryFilterJp;
            ofn.lpstrFile = ofnFile;
            ofn.nMaxFile = 0x100;
            ofn.Flags = OFN_FILEMUSTEXIST;
            ofn.lpstrInitialDir =
                (GetMenuState(GetMenu(main), MDS_CMD_TOGGLE_PREVIOUS_FOLDER, 0) & 8)
                    ? reinterpret_cast<LPCWSTR>(s->state.dirAccs)
                    : kWUserAcc; // 0x7FF7CB49F294
            ofn.lpstrDefExt = L"x";
            ofn.nMaxFileTitle = 0x100;
            ofn.lpstrFileTitle = ofnTitle;
            ofn.lpstrTitle =
                s->EnglishUI() != 0 ? L"open file" : reinterpret_cast<LPCWSTR>(kWOpenFile);
            if (!GetOpenFileNameW(&ofn))
                return SceneReadResult::Cancelled;
            if (GetMenuState(GetMenu(main), MDS_CMD_TOGGLE_PREVIOUS_FOLDER, 0) & 8) {
                wchar_t* d = ExtractDirFromPath(paths.projectDirectory, ofnFile);
                wcscpy_s(reinterpret_cast<wchar_t*>(s->state.dirAccs), 0x3E8, d); // 0x7FF7CB49F33C
            }
            if (!LoadAccessoryObject(s, accs[accSlot], ofnFile))
                return SceneReadResult::AccessoryLoadFailed;
        }
        mdl::AccessoryRecord& accessory = *mdl::Accessory(accs[accSlot]);
        Rd(fd, &accessory.order, 1); // 0x455D93
        strcpy_s(accessory.name, sizeof accessory.name, accName);
        // accessory track record 0 + sparse keys (0x455DCA..0x4562E5);
        // record shape (55 stream bytes, transparency quirk included) lives
        // in pmm_io_common.hpp ReadPmmAccessoryKey - byte-identical to v1.
        auto* const accessoryKeys = reinterpret_cast<mdl::AccessoryKey*>(accTracks[accSlot]);
        ReadPmmAccessoryKey(fd, accessoryKeys[0]);
        {
            std::int32_t cnt = 0;
            Rd(fd, &cnt, 4); // 0x455FC6
            for (std::int32_t k = 0; k < cnt; ++k) {
                std::int32_t frame = 0;
                Rd(fd, &frame, 4);
                ReadPmmAccessoryKey(fd, accessoryKeys[frame]);
            }
        }
        {
            unsigned char b = 0; // 0x4562E5
            Rd(fd, &b, 1);
            accessory.visible = b & 1;
            accessory.opacity = static_cast<float>(100 - (b >> 1)) / 100.0f;
        }
        Rd(fd, &accessory.parentModel, 4);
        Rd(fd, &accessory.parentBone, 4);
        Rd(fd, &accessory.rotation[0], 4);
        Rd(fd, &accessory.rotation[1], 4);
        Rd(fd, &accessory.rotation[2], 4);
        Rd(fd, &accessory.scale, 4);
        Rd(fd, &accessory.position[0], 4);
        Rd(fd, &accessory.position[1], 4);
        Rd(fd, &accessory.position[2], 4);
        {
            unsigned char b = 0;
            Rd(fd, &b, 1);
            accessory.shadowEnabled = (b == 1) ? 1 : 0;
            Rd(fd, &b, 1);
            accessory.additiveBlend = (b == 1) ? 1 : 0;
        }
        LogPmmModelStage(fd, "accessory-record-complete", i, accSlot, s->OverlayVertices());
    }
    RestoreLoadedAccessorySelection(*s);
    return SceneReadResult::Loaded;
}

static void RestoreSceneTimeline(PmmV2LoadContext& ctx, int fd) {
    auto* const s = ctx.s;
    HWND const main = ctx.main;
    char* const text = ctx.text;
    // ---- config block head (0x456617..0x4566CB) ---------------------------
    Rd(fd, &s->state.currentFrame, 4);
    Rd(fd, &s->state.timelineStartFrame, 4);
    Rd(fd, &s->state.lastRegisteredFrame, 4);
    {
        HWND item = GetDlgItem(main, panel::kCurrentFrameEdit);
        SendMessageA(item, EM_SETSEL, 0, GetWindowTextLengthA(item));
        sprintf_s(text, 0x100, "%d", s->state.currentFrame);
        SendMessageA(item, EM_REPLACESEL, 0, reinterpret_cast<LPARAM>(text));
    }
    PostModelReload2(s);          // 0x40D940
    RebuildTimelineTrackPanel(s); // 0x42F1E0
    HandleWindowSize(s);          // 0x443300
    ApplyModelComboSelection(s);

    // register radios (0x4566DA..0x456924)
    std::int32_t savedEditMode = 0;
    Rd(fd, &savedEditMode, 4); // 0x4566DA
    s->EditMode() = static_cast<ViewportEditMode>(savedEditMode);
    {
        const ViewportEditMode mode = s->EditMode();
        switch (mode) {
        case ViewportEditMode::Bone:
            SendMessageA(GetDlgItem(main, panel::kBoneSelectRadio), BM_SETCHECK, 1, 0);
            SendMessageA(GetDlgItem(main, panel::kBoxSelectRadio), BM_SETCHECK, 0, 0);
            SendMessageA(GetDlgItem(main, panel::kBoneMoveRadio), BM_SETCHECK, 0, 0);
            SendMessageA(GetDlgItem(main, panel::kBoneRotateRadio), BM_SETCHECK, 0, 0);
            break;
        case ViewportEditMode::BoneBox:
            SendMessageA(GetDlgItem(main, panel::kBoneSelectRadio), BM_SETCHECK, 0, 0);
            SendMessageA(GetDlgItem(main, panel::kBoxSelectRadio), BM_SETCHECK, 1, 0);
            SendMessageA(GetDlgItem(main, panel::kBoneMoveRadio), BM_SETCHECK, 0, 0);
            SendMessageA(GetDlgItem(main, panel::kBoneRotateRadio), BM_SETCHECK, 0, 0);
            break;
        case ViewportEditMode::None:
            // 0x4567C3..0x45682C: case 2 unchecks ALL four radios.
            SendMessageA(GetDlgItem(main, panel::kBoneSelectRadio), BM_SETCHECK, 0, 0);
            SendMessageA(GetDlgItem(main, panel::kBoxSelectRadio), BM_SETCHECK, 0, 0);
            SendMessageA(GetDlgItem(main, panel::kBoneMoveRadio), BM_SETCHECK, 0, 0);
            SendMessageA(GetDlgItem(main, panel::kBoneRotateRadio), BM_SETCHECK, 0, 0);
            break;
        case ViewportEditMode::Rotate:
            // 0x456862..0x45674D: case 3 checks 0x1ED (493) only.
            SendMessageA(GetDlgItem(main, panel::kBoneSelectRadio), BM_SETCHECK, 0, 0);
            SendMessageA(GetDlgItem(main, panel::kBoxSelectRadio), BM_SETCHECK, 0, 0);
            SendMessageA(GetDlgItem(main, panel::kBoneMoveRadio), BM_SETCHECK, 0, 0);
            SendMessageA(GetDlgItem(main, panel::kBoneRotateRadio), BM_SETCHECK, 1, 0);
            break;
        case ViewportEditMode::Move:
            SendMessageA(GetDlgItem(main, panel::kBoneSelectRadio), BM_SETCHECK, 0, 0);
            SendMessageA(GetDlgItem(main, panel::kBoxSelectRadio), BM_SETCHECK, 0, 0);
            SendMessageA(GetDlgItem(main, panel::kBoneMoveRadio), BM_SETCHECK, 1, 0);
            SendMessageA(GetDlgItem(main, panel::kBoneRotateRadio), BM_SETCHECK, 0, 0);
            break;
        default:
            break; // 0x4568B1: straight to LABEL_668
        }
    }
}

static void RestoreSceneMedia(PmmV2LoadContext& ctx, int fd, unsigned char& b) {
    auto* const s = ctx.s;
    HWND const main = ctx.main;
    PathResolutionWorkspace& paths = *ctx.paths;
    D3DRenderer* const wrap = ctx.wrap;
    char* const mbPath = ctx.mbPath;
    ClearTimelineAndCurveDCs(s); // 0x456C09
    Rd(fd, &b, 1);               // 0x456C16
    s->state.waveEnabled = b ? 1 : 0;
    Rd(fd, mbPath, 0x100); // 0x456C43
    ResolveAnsiUserFile(wrap, mbPath, reinterpret_cast<wchar_t*>(s->state.wavPath), 0x100, paths);
    if (s->state.waveEnabled != 0)
        LoadWaveFile(s); // 0x418500 (app-taking; path at +0xD0)
    std::int32_t w1 = 0, w2 = 0, w3 = 0;
    Rd(fd, &w1, 4); // 0x456C8C
    Rd(fd, &w2, 4);
    Rd(fd, &w3, 4);
    Rd(fd, mbPath, 0x100); // 0x456CBF
    ResolveAnsiUserFile(wrap, mbPath, s->AviBackgroundPath(), 0x100, paths);
    if (mbPath[0] != 0)
        LoadAviFile(s); // 0x433250 (app-taking; path at +0x9E1EC)
    // AVI block (0x456D0D..0x456E25)
    if (s->AviBackgroundEnabled() == 1) {
        Rd(fd, &s->AviBackgroundEnabled(), 4);
        s->AviOffsetX() = w1;
        s->AviOffsetY() = w2;
        std::memcpy(&s->AviScale(), &w3, sizeof w3);
        if (s->AviBackgroundEnabled() == 1) {
            CheckMenuItem(GetMenu(main), MDS_CMD_TOGGLE_BACKGROUND_VIDEO, 8);
            AviBgOverlayRefresh(s);
        } else {
            CheckMenuItem(GetMenu(main), MDS_CMD_TOGGLE_BACKGROUND_VIDEO, 0);
        }
    } else {
        Rd(fd, &s->AviBackgroundEnabled(), 4);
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
    std::int32_t p1 = 0, p2 = 0, p3 = 0;
    Rd(fd, &p1, 4); // 0x456E25
    Rd(fd, &p2, 4);
    Rd(fd, &p3, 4);
    Rd(fd, mbPath, 0x100); // 0x456E58
    ResolveAnsiUserFile(wrap, mbPath, s->PictureBackgroundPath(), 0x100, paths);
    s->PictureBackgroundEnabled() = 0;
    if (mbPath[0] != 0)
        LoadBackgroundPicture(s); // 0x4337A0
    if (s->PictureBackgroundEnabled() != 0) {
        Rd(fd, &b, 1); // 0x456EAF
        s->PictureBackgroundEnabled() = b ? 1 : 0;
        s->PictureOffsetX() = p1;
        s->PictureOffsetY() = p2;
        std::memcpy(&s->PictureScale(), &p3, sizeof p3);
        if (s->PictureBackgroundEnabled() != 0) {
            CheckMenuItem(GetMenu(main), MDS_CMD_TOGGLE_BACKGROUND_IMAGE, 8);
            PicBgOverlayRefresh(s);
        } else {
            CheckMenuItem(GetMenu(main), MDS_CMD_TOGGLE_BACKGROUND_IMAGE, 0);
        }
    } else {
        Rd(fd, &b, 1); // 0x456F29
        s->PictureBackgroundEnabled() = 0;
        CheckMenuItem(GetMenu(main), MDS_CMD_TOGGLE_BACKGROUND_IMAGE, 0);
    }
}

static void RestoreSceneDisplay(PmmV2LoadContext& ctx, int fd, unsigned char& b) {
    auto* const s = ctx.s;
    HWND const main = ctx.main;
    const HWND owner =
        s->state.floatingWindow ? reinterpret_cast<HWND>(s->state.floatingWindow) : main;
    Rd(fd, &b, 1); // 0x456F53
    if (b != 0) {
        s->FpsOverlayEnabled() = 1;
        CheckMenuItem(GetMenu(main), MDS_CMD_TOGGLE_INFORMATION, 8);
        SendMessageA(GetDlgItem(owner, panel::kInfoCheckbox), BM_SETCHECK, 1, 0);
    } else {
        s->FpsOverlayEnabled() = 0;
        CheckMenuItem(GetMenu(main), MDS_CMD_TOGGLE_INFORMATION, 0);
        SendMessageA(GetDlgItem(owner, panel::kInfoCheckbox), BM_SETCHECK, 0, 0);
    }
    Rd(fd, &b, 1); // 0x456FEC
    if (b != 0) {
        s->GroundGridEnabled() = 1;
        CheckMenuItem(GetMenu(main), MDS_CMD_TOGGLE_COORDINATE_AXIS, 8);
        SendMessageA(GetDlgItem(owner, panel::kCoordAxisCheckbox), BM_SETCHECK, 1, 0);
    } else {
        s->GroundGridEnabled() = 0;
        CheckMenuItem(GetMenu(main), MDS_CMD_TOGGLE_COORDINATE_AXIS, 0);
        SendMessageA(GetDlgItem(owner, panel::kCoordAxisCheckbox), BM_SETCHECK, 0, 0);
    }
    Rd(fd, &b, 1);                            // 0x45707D
    s->state.groundShadowEnabled = b ? 1 : 0; // 0x918
    CheckMenuItem(GetMenu(main), MDS_CMD_TOGGLE_GROUND_SHADOW, b ? 8 : 0);
    Rd(fd, &s->state.fpsLimit, 4); // 0x4570CF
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
    std::int32_t sm = 0;
    Rd(fd, &sm, 4); // 0x4571CF
    // The original reads the four bytes directly into app+0x9EB84.
    // Keeping the value only in a local makes the menu look correct but
    // leaves the renderer in mode 0, so accessories using screen.bmp see
    // a null screen texture instead of the previous-frame capture.
    s->state.captureMode = static_cast<std::uint32_t>(sm);
    switch (sm) {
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
}

static void RestoreScenePhysics(PmmV2LoadContext& ctx, int fd, unsigned char& b) {
    auto* const s = ctx.s;
    HWND const main = ctx.main;
    mdl::ModelRecord** const slots = ctx.slots;
    mdl::AccessoryRecord** const accs = ctx.accs;
    // physics defaults + combos (0x45736C..0x4573FE)
    s->state.gravityNoiseEnabled = 0;
    s->state.gravityNoise = 10;
    s->state.gravityMagnitude = 9.8000002f;
    s->state.rigidBodyDisplayEnabled = 0;
    s->state.gravityX = 0.0f;
    s->state.gravityY = -1.0f;
    s->state.gravityZ = 0.0f;
    s->state.modelOutlineColorRed = 0;
    s->state.modelOutlineColorGreen = 0;
    s->state.modelOutlineColorBlue = 0;
    SendMessageA(GetDlgItem(main, panel::kMainComboNormal), CB_SETCURSEL, 0, 0);
    SendMessageA(GetDlgItem(main, panel::kBoneRegisterCombo), CB_SETCURSEL, 0, 0);
    // 0xA0B20 + shadow distance copies (0x45740E..0x457443)
    Rd(fd, &s->state.accessoryRenderSplitOrder, 4);
    Rd(fd, &s->ProjectedShadowAmbientIntensity(), 4);
    s->SetProjectedShadowAmbientRgb(s->ProjectedShadowAmbientIntensity());
    {
        mdl::ModelRecord* m = slots[s->SelectedModelSlot()];
        if (m != nullptr && s->CameraMode() == 0 && m->additiveBlend != 0)
            SendMessageA(GetDlgItem(main, panel::kAddBlendCheckbox), BM_SETCHECK, 1, 0);
    }
    {
        const unsigned char cur = s->SelectedAccessorySlot();
        if (accs[cur] != nullptr && mdl::Accessory(accs[cur])->additiveBlend != 0)
            SendMessageA(GetDlgItem(main, panel::kAccessoryAddBlendCheckbox), BM_SETCHECK, 1, 0);
    }
    Rd(fd, &b, 1); // 0x4574DF
    if (b == 1) {
        s->state.projectedShadowBlendEnabled = 1;
        CheckMenuItem(GetMenu(main), MDS_CMD_TOGGLE_GROUND_SHADOW_TRANSPARENCY, 8);
    } else {
        s->state.projectedShadowBlendEnabled = 0;
    }
    unsigned char pmode = 0;
    Rd(fd, &pmode, 1); // 0x457523
    // 0x457523 targets app+0xA0CC4 itself.  The upper bytes are already
    // zero in the original/default state; assign the complete dword here
    // so a previously loaded scene cannot leak stale physics mode bits.
    s->PlaybackPhysicsMode() = pmode;
    switch (pmode) {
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
        CheckMenuItem(GetMenu(main), MDS_CMD_PHYSICS_ON_OFF, 0);
        CheckMenuItem(GetMenu(main), MDS_CMD_PHYSICS_ALWAYS, 0);
        CheckMenuItem(GetMenu(main), MDS_CMD_PHYSICS_TRACE, 8);
        CheckMenuItem(GetMenu(main), MDS_CMD_PHYSICS_DISABLED, 0);
        break;
    }
    // x64 twin: 255-slot walk (0xFF counter at 0x7FF7CB4A1131).
    for (int i = 0; i < kModelSlotCount; ++i) // 0x4576C7
        if (slots[i] != nullptr)
            ApplyModelBonePhysicsMode(slots[i], s->PlaybackPhysicsMode());
    // physics reads (0x457713..0x45776E)
    Rd(fd, &s->state.gravityMagnitude, 4);
    Rd(fd, &s->state.gravityNoise, 4);
    Rd(fd, &s->state.gravityX, 4);
    Rd(fd, &s->state.gravityY, 4);
    Rd(fd, &s->state.gravityZ, 4);
    Rd(fd, &b, 1); // 0x45775C
#ifdef MIKUDANCESTUDIO_DIAG
    if (std::getenv("MIKUDANCESTUDIO_TRACE_NOISE_OFF") != nullptr)
        std::fprintf(stderr, "noise byte file offset=%ld value=%d\n", static_cast<long>(_tell(fd)),
                     static_cast<int>(b));
#endif
    s->state.gravityNoiseEnabled = (b == 1) ? 1 : 0;
}

// Keep file reads interleaved with UI/media effects: messages may observe
// state from earlier stages. The two byte temporaries also retain their old
// values on short reads, exactly as in the original configuration block.
static void RestoreSceneConfiguration(PmmV2LoadContext& ctx, int fd) {
    RestoreSceneTimeline(ctx, fd);
    unsigned char playbackByte = 0;
    RestorePmmPlaybackOptions(ctx.s, ctx.main, fd, ctx.text, playbackByte);
    RestoreSceneMedia(ctx, fd, playbackByte);
    unsigned char displayByte = 0;
    RestoreSceneDisplay(ctx, fd, displayByte);
    RestoreScenePhysics(ctx, fd, displayByte);
}

static void ReadPhysicsTracks(PmmV2LoadContext& ctx, int fd, unsigned char modelCount) {
    auto* const s = ctx.s;
    HWND const main = ctx.main;
    mdl::ModelRecord** const slots = ctx.slots;
    char* const lbText = ctx.lbText;
    mdl::GravityKey* const gravityKeys = ctx.gravityKeys;
    mdl::SelfShadowKey* const selfShadowKeys = ctx.selfShadowKeys;
    // gravity/physics track read (0x45777C..0x4579FA).  This is the
    // 36-byte app+0x380 table; using the 24-byte app+0x37C
    // self-shadow table) cross-contaminates both tracks and overruns its
    // record shape.
    {
        LogPmmModelStage(fd, "selection-track", 0, 0, gravityKeys);
        // Record shape (34 stream bytes) lives in pmm_io_common.hpp
        // ReadPmmGravityKey (v2-only track).
        ReadPmmGravityKey(fd, gravityKeys[0]);
        std::int32_t cnt = 0;
        Rd(fd, &cnt, 4); // 0x457861
        LogPmmModelStage(fd, "selection-count", cnt, 0, gravityKeys);
        for (std::int32_t i = 0; i < cnt; ++i) {
            std::int32_t frame = 0;
            Rd(fd, &frame, 4);
            LogPmmModelStage(fd, "selection-frame", i, frame, &gravityKeys[frame]);
            ReadPmmGravityKey(fd, gravityKeys[frame]);
        }
    }
    {
        unsigned char b = 0; // 0x4579FA
        Rd(fd, &b, 1);
        s->state.selfShadowMode = b;
        s->state.selfShadowEnabled = (b != 0) ? 1 : 0;
    }
    Rd(fd, &s->state.selfShadowDistance, 4); // 0x457A22
    selfShadowKeys[0].mode = static_cast<unsigned char>(s->state.selfShadowMode);
    selfShadowKeys[0].distance = s->state.selfShadowDistance;
    // self-shadow track read (0x457A4F..0x457BDE), 24-byte app+0x37C;
    // record shape lives in pmm_io_common.hpp ReadPmmSelfShadowKey.
    {
        ReadPmmSelfShadowKey(fd, selfShadowKeys[0]);
        std::int32_t cnt = 0;
        Rd(fd, &cnt, 4); // 0x457AD4
        for (std::int32_t i = 0; i < cnt; ++i) {
            std::int32_t frame = 0;
            Rd(fd, &frame, 4);
            ReadPmmSelfShadowKey(fd, selfShadowKeys[frame]);
        }
    }
    // model color sweep (0x457BEE..0x457C76)
    Rd(fd, &s->state.modelOutlineColorRed, 4);
    Rd(fd, &s->state.modelOutlineColorGreen, 4);
    Rd(fd, &s->state.modelOutlineColorBlue, 4);
    if (s->state.modelOutlineColorRed != 0 || s->state.modelOutlineColorGreen != 0 ||
        s->state.modelOutlineColorBlue != 0) {
        // x64 twin: 255-slot color sweep (0xFF counter at 0x7FF7CB4A1792).
        for (int i = 0; i < kModelSlotCount; ++i)
            if (slots[i] != nullptr)
                SetModelColor(slots[i], s->state.modelOutlineColorRed,
                              s->state.modelOutlineColorGreen, s->state.modelOutlineColorBlue);
    }
    {
        unsigned char b = 0;
        Rd(fd, &b, 1); // 0x457C80
        s->state.blackBackgroundEnabled = b ? 1 : 0;
        CheckMenuItem(GetMenu(main), MDS_CMD_TOGGLE_BLACK_BACKGROUND, b ? 8 : 0);
    }
    Rd(fd, &s->state.cameraParentModel, 4); // 0x457CD2
    Rd(fd, &s->state.cameraParentBone, 4);
    if (s->state.cameraParentModel >= 0) {
        SendMessageA(GetDlgItem(main, panel::kMainComboNormal), CB_SETCURSEL,
                     slots[s->state.cameraParentModel]->comboSelIndex, 0);
    }
    RefillBoneRegisterCombo(s, s->state.cameraParentModel); // 0x457D27
    if (s->state.cameraParentModel >= 0) {
        const LRESULT n =
            SendMessageA(GetDlgItem(main, panel::kBoneRegisterCombo), CB_GETCOUNT, 0, 0);
        mdl::ModelRecord* m = slots[s->state.cameraParentModel];
        for (LRESULT i = 0; i < n; ++i) {
            SendMessageA(GetDlgItem(main, panel::kBoneRegisterCombo), CB_GETLBTEXT,
                         static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(lbText));
            const mdl::BoneRecord& bone = m->boneTable[s->state.cameraParentBone];
            if (strcmp(lbText, bone.name) == 0)
                SendMessageA(GetDlgItem(main, panel::kBoneRegisterCombo), CB_SETCURSEL,
                             static_cast<WPARAM>(i), 0);
        }
    }
    // 16 config dwords (0x457E79..0x457F60)
    Rd(fd, &s->state.cameraAttachmentBasis, 4); // 0xA0438
    for (int i = 0; i < 15; ++i)
        Rd(fd, &s->state.cameraAttachmentBasis[1 + i], 4); // 0xA043C..
    {
        unsigned char b = 0;
        Rd(fd, &b, 1); // 0x457F6D
        if (b == 1) {
            s->state.followCameraEnabled = 1; // 0x9ED98
            CheckMenuItem(GetMenu(main), MDS_CMD_TOGGLE_CAMERA_TRACKING, 8);
            SendMessageA(GetDlgItem(main, panel::kFollowCameraCheckbox), BM_SETCHECK, 1, 0);
        } else {
            s->state.followCameraEnabled = 0;
            CheckMenuItem(GetMenu(main), MDS_CMD_TOGGLE_CAMERA_TRACKING, 0);
            SendMessageA(GetDlgItem(main, panel::kFollowCameraCheckbox), BM_SETCHECK, 0, 0);
        }
        Rd(fd, &b, 1); // 0x457FFD
        s->state.cameraAttachmentTransformSuppressed = (b == 1) ? 1 : 0;
        Rd(fd, &b, 1); // 0x458018
        btRigidBody* const groundBody = s->Physics()->groundBody;
        if (b == 1) {
            CheckMenuItem(GetMenu(main), MDS_CMD_TOGGLE_PHYSICS_FLOOR, 8);
            s->state.floorVisible = 1;
            groundBody->setDeactivationTime(1.0f);
        } else {
            CheckMenuItem(GetMenu(main), MDS_CMD_TOGGLE_PHYSICS_FLOOR, 0);
            s->state.floorVisible = 0;
            groundBody->setDeactivationTime(-1.0f);
        }
    }
    {
        unsigned char b = 0;
        Rd(fd, &ctx.maxFrame, 4);      // 0x458098
        const int got = Rd(fd, &b, 1); // 0x4580A5
        if (got > 0 && b == 1) {
            for (unsigned char i = 0; i < modelCount; ++i) {
                unsigned char mslot = 0;
                Rd(fd, &mslot, 1); // 0x4580DB
                std::int32_t selection = 0;
                if (Rd(fd, &selection, sizeof selection) == sizeof selection &&
                    mslot < kModelSlotCount && slots[mslot])
                    slots[mslot]->frameRegistrationSelection = selection;
            }
        }
    }
}

static void RestoreSceneEnvironment(PmmV2LoadContext& ctx) {
    auto* const s = ctx.s;
    HWND const main = ctx.main;
    D3DRenderer* const wrap = ctx.wrap;
    mdl::ModelRecord** const slots = ctx.slots;
    wchar_t* const wndText = ctx.wndText;
    if (wrap->postProcessEnabled != 0) {
        RefreshSelfShadowPanel(s); // 0x45813E
    } else {
        s->state.selfShadowEnabled = 0;
        s->state.selfShadowMode = 0;
    }
    CheckMenuItem(GetMenu(main), MDS_CMD_TOGGLE_SELF_SHADOW,
                  s->state.selfShadowEnabled != 0 ? 8 : 0);
    {
        mdl::ModelRecord* m = slots[s->SelectedModelSlot()];
        if (m != nullptr && s->CameraMode() == 0 && m->shadowEnabled != 0)
            SendMessageA(GetDlgItem(main, panel::kShadowCheckbox), BM_SETCHECK, 1, 0);
    }
    { // light direction into the physics scene (0x4581D1..0x4582B6)
        float dir[3] = {s->state.gravityX, s->state.gravityY, s->state.gravityZ};
        // Preserve the imported runtime's normalization rounding.
        d3dx::Api::vec3Normalize(dir, dir);
        const float mag = s->state.gravityMagnitude;
        const float v[4] = {dir[0] * mag * 10.0f, dir[1] * mag * 10.0f, dir[2] * mag * 10.0f, 0.0f};
        PhysicsScene* const physics = s->Physics();
        if (physics != nullptr && physics->world != nullptr) {
            physics->world->setGravity(btVector3(v[0], v[1], v[2]));
        }
    }
    swprintf_s(wndText, 0x100, kAppTitleFormat,
               reinterpret_cast<const wchar_t*>(s->state.envFileName));
    SetWindowTextW(main, wndText);

    // Embedded MMEffect: notify successful scene loading (automatic EMM loading).
    mme::NotifyPmmLoaded(s);
}

static void RestoreModelReferences(PmmV2LoadContext& ctx,
                                   const std::vector<PmmModelLoadWorkspace>& models) {
    auto* const s = ctx.s;
    HWND const main = ctx.main;
    auto** const slots = ctx.slots;
    auto** const accs = ctx.accs;
    auto** const accTracks = ctx.accTracks;
    char* const lbText = ctx.lbText;
    auto* const cameraKeys = ctx.cameraKeys;
    for (const auto& workspace : models) {
        if (!workspace.skipped) {
            if (workspace.bonesMatch != 0)
                continue; // table matched: identity map
            const auto remapBoneIndex = [&](std::int32_t sourceIndex) {
                const auto mapped = workspace.mappedBone(sourceIndex);
                return mapped < 0 ? 0 : mapped;
            };
            // Remap external-parent bone indices through the name translation table.
            for (int mi = 0; mi < kModelSlotCount; ++mi) {
                mdl::ModelRecord* m = slots[mi];
                if (m == nullptr)
                    continue;
                mdl::BoneOrderEntry* const selectors = m->boneOrderTable;
                for (std::uint32_t r = 0; r < m->boneOrderCount; ++r) {
                    mdl::BoneOrderEntry& selector = selectors[r];
                    if (selector.linkedModel == workspace.modelSlot) {
                        selector.linkedBone = remapBoneIndex(selector.linkedBone);
                    }
                }
                mdl::DisplayKey* const displayKeys = m->displayKeys;
                for (std::size_t keyIndex = 0; keyIndex < mdl::kDisplayKeyCapacity; ++keyIndex) {
                    mdl::BoneReference* const references =
                        mdl::SelectorStates(displayKeys[keyIndex]);
                    for (std::uint32_t k = 0; k < m->boneOrderCount; ++k) {
                        mdl::BoneReference& reference = references[k];
                        if (reference.modelIndex == workspace.modelSlot) {
                            reference.boneIndex = remapBoneIndex(reference.boneIndex);
                        }
                    }
                }
            }
            if (s->state.cameraParentModel == workspace.modelSlot) {
                mdl::ModelRecord* m = slots[workspace.modelSlot];
                s->state.cameraParentBone = remapBoneIndex(s->state.cameraParentBone);
                const LRESULT n =
                    SendMessageA(GetDlgItem(main, panel::kBoneRegisterCombo), CB_GETCOUNT, 0, 0);
                for (LRESULT k = 0; k < n; ++k) {
                    SendMessageA(GetDlgItem(main, panel::kBoneRegisterCombo), CB_GETLBTEXT,
                                 static_cast<WPARAM>(k), reinterpret_cast<LPARAM>(lbText));
                    const mdl::BoneRecord& bone = m->boneTable[s->state.cameraParentBone];
                    if (strcmp(lbText, bone.name) == 0)
                        SendMessageA(GetDlgItem(main, panel::kBoneRegisterCombo), CB_SETCURSEL,
                                     static_cast<WPARAM>(k), 0);
                }
            }
            for (std::size_t keyIndex = 0; keyIndex < kGlobalKeyCapacity; ++keyIndex) {
                mdl::CameraKey& key = cameraKeys[keyIndex];
                if (key.parentModel == workspace.modelSlot) {
                    key.parentBone = remapBoneIndex(key.parentBone);
                }
            }
            for (int ai = 0; ai < 255; ++ai) {
                if (accs[ai] == nullptr)
                    continue;
                mdl::AccessoryRecord& accessory = *mdl::Accessory(accs[ai]);
                if (accessory.parentModel == workspace.modelSlot) {
                    accessory.parentBone = remapBoneIndex(accessory.parentBone);
                }
                auto* const keys = reinterpret_cast<mdl::AccessoryKey*>(accTracks[ai]);
                for (std::size_t i = 0; i < kGlobalKeyCapacity; ++i) {
                    if (keys[i].parentModel == workspace.modelSlot) {
                        keys[i].parentBone = remapBoneIndex(keys[i].parentBone);
                    }
                }
            }
        } else {
            // skipped model: gray menus + reference removal sweep
            EnableMenuItem(GetMenu(main), MDS_CMD_MODEL_DRAW_ORDER, 1); // 0x45833E
            EnableMenuItem(GetMenu(main), MDS_CMD_MODEL_CALCULATION_ORDER, 1);
            for (int mi = 0; mi < kModelSlotCount; ++mi) {
                mdl::ModelRecord* m = slots[mi];
                if (m == nullptr)
                    continue;
                EnableMenuItem(GetMenu(main), MDS_CMD_MODEL_DRAW_ORDER, 0);
                EnableMenuItem(GetMenu(main), MDS_CMD_MODEL_CALCULATION_ORDER, 0);
                if (m->comboSelIndex > workspace.displayOrder)
                    m->comboSelIndex -= 1;
                if (m->comboSelIndex2 > workspace.previousDisplayOrder)
                    m->comboSelIndex2 -= 1;
                mdl::BoneOrderEntry* const selectors = m->boneOrderTable;
                for (std::uint32_t r = 0; r < m->boneOrderCount; ++r) {
                    mdl::BoneOrderEntry& selector = selectors[r];
                    if (selector.linkedModel == workspace.modelSlot) {
                        selector.linkedModel = -1;
                        selector.linkedBone = 0;
                    }
                }
                mdl::DisplayKey* const displayKeys = m->displayKeys;
                for (std::size_t keyIndex = 0; keyIndex < mdl::kDisplayKeyCapacity; ++keyIndex) {
                    mdl::BoneReference* const references =
                        mdl::SelectorStates(displayKeys[keyIndex]);
                    for (std::uint32_t k = 0; k < m->boneOrderCount; ++k) {
                        mdl::BoneReference& reference = references[k];
                        if (reference.modelIndex == workspace.modelSlot) {
                            reference.modelIndex = -1;
                            reference.boneIndex = 0;
                        }
                    }
                }
            }
            if (s->state.cameraParentModel == workspace.modelSlot) {
                s->state.cameraParentModel = -1;
                s->state.cameraParentBone = 0;
                SendMessageA(GetDlgItem(main, panel::kMainComboNormal), CB_SETCURSEL, 0, 0);
                SendMessageA(GetDlgItem(main, panel::kBoneRegisterCombo), CB_RESETCONTENT, 0, 0);
            }
            for (std::size_t keyIndex = 0; keyIndex < kGlobalKeyCapacity; ++keyIndex) {
                mdl::CameraKey& key = cameraKeys[keyIndex];
                if (key.parentModel == workspace.modelSlot) {
                    key.parentModel = -1;
                    key.parentBone = 0;
                }
            }
            for (int ai = 0; ai < 255; ++ai) {
                if (accs[ai] == nullptr)
                    continue;
                mdl::AccessoryRecord& accessory = *mdl::Accessory(accs[ai]);
                if (accessory.parentModel == workspace.modelSlot) {
                    accessory.parentModel = -1;
                    accessory.parentBone = 0;
                }
                auto* const keys = reinterpret_cast<mdl::AccessoryKey*>(accTracks[ai]);
                for (std::size_t i = 0; i < kGlobalKeyCapacity; ++i) {
                    if (keys[i].parentModel == workspace.modelSlot) {
                        keys[i].parentModel = -1;
                        keys[i].visible = 0;
                    }
                }
            }
        }
    }
}

static void RepairKeyChains(PmmV2LoadContext& ctx) {
    HWND const main = ctx.main;
    auto** const slots = ctx.slots;
    for (int mi = 0; mi < kModelSlotCount; ++mi) {
        mdl::ModelRecord* m = slots[mi];
        if (m == nullptr)
            continue;
        mdl::DisplayKey* keys = m->displayKeys;
        keys[0].previous = 0;
        std::int32_t cur = static_cast<std::int32_t>(keys[0].next);
        if (cur != 0) {
            std::int32_t prev = 0;
            bool done = false;
            while (static_cast<std::int32_t>(keys[cur].previous) == prev) {
                prev = cur;
                cur = static_cast<std::int32_t>(keys[cur].next);
                if (cur == 0) {
                    done = true;
                    break;
                }
            }
            if (!done) {
                WarnBrokenDisplayKeyChain(main, m->name, keys[prev].frame);
                keys[prev].next = 0;
            }
        }
    }
    for (int mi = 0; mi < kModelSlotCount; ++mi) {
        mdl::ModelRecord* m = slots[mi];
        if (m == nullptr)
            continue;
        if (m->boneCount == 0)
            continue;
        mdl::BoneKey* keys = m->boneKeys;
        for (std::uint32_t b = 0; b < m->boneCount; ++b) {
            keys[b].previous = 0;
            std::int32_t cur = static_cast<std::int32_t>(keys[b].next);
            if (cur == 0)
                continue;
            // 0x458B80 reloads EAX from the bone-loop index before advancing
            // to the next root, so a root's first sparse key points to b.
            std::int32_t prev = b;
            bool done = false;
            while (static_cast<std::int32_t>(keys[cur].previous) == prev) {
                prev = cur;
                cur = static_cast<std::int32_t>(keys[cur].next);
                if (cur == 0) {
                    done = true;
                    break;
                }
            }
            if (!done) {
                LogPmmModelStage(-1, "display-chain-error", b, cur,
                                 reinterpret_cast<void*>(static_cast<std::uintptr_t>(prev)));
                LogPmmModelStage(
                    -1, "display-chain-links", keys[cur].previous, keys[cur].next,
                    reinterpret_cast<void*>(static_cast<std::uintptr_t>(keys[cur].frame)));
                WarnBrokenBoneKeyChain(main, m->name, m->boneTable[b].name, keys[prev].frame);
                keys[prev].next = 0;
            }
        }
    }
}

static void RestoreEditorControls(PmmV2LoadContext& ctx) {
    auto* const s = ctx.s;
    HWND const main = ctx.main;
    auto** const slots = ctx.slots;
    char* const text = ctx.text;
    char* const lbText = ctx.lbText;
    {
        const LRESULT sel =
            SendMessageA(GetDlgItem(main, panel::kMainComboModel), CB_GETCURSEL, 0, 0);
        SendMessageA(GetDlgItem(main, panel::kRegisterScopeCombo), CB_RESETCONTENT, 0, 0);
        if (sel == 0) {
            if (s->EnglishUI() != 0) {
                SendMessageA(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             reinterpret_cast<LPARAM>("camera"));
                SendMessageA(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             reinterpret_cast<LPARAM>("light"));
                SendMessageA(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             reinterpret_cast<LPARAM>("s shadow"));
                SendMessageA(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             reinterpret_cast<LPARAM>("gravity"));
            } else {
                SendMessageW(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             reinterpret_cast<LPARAM>(kWCamera));
                SendMessageW(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             reinterpret_cast<LPARAM>(kWLight));
                SendMessageW(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             reinterpret_cast<LPARAM>(kWSelfSh));
                SendMessageW(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             reinterpret_cast<LPARAM>(kWGravity));
            }
            const LRESULT n =
                SendMessageA(GetDlgItem(main, panel::kAccessoryCombo), CB_GETCOUNT, 0, 0);
            for (LRESULT i = 0; i < n; ++i) {
                SendMessageA(GetDlgItem(main, panel::kAccessoryCombo), CB_GETLBTEXT,
                             static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(lbText));
                SendMessageA(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             reinterpret_cast<LPARAM>(lbText));
            }
            SendMessageA(GetDlgItem(main, panel::kRegisterScopeCombo), CB_SETCURSEL, 0, 0);
        } else {
            int found = 0;
            while (found < kModelSlotCount &&
                   (slots[found] == nullptr ||
                    slots[found]->comboSelIndex != static_cast<unsigned char>(sel)))
                ++found;
            if (found < kModelSlotCount) {
                s->SetSelectedModelSlot(static_cast<unsigned char>(found));
                PostLoadInit(slots[found]); // 0x49C850
            }
        }
    }
    // child window refresh + frame edit (0x458DF7..0x458E86)
    if (s->state.floatingWindow != 0) {
        RefreshSeparateWindowViewport(s); // 0x4290F0
        InvalidateRect(reinterpret_cast<HWND>(s->state.floatingWindow), nullptr, FALSE);
    }
    {
        sprintf_s(text, 0x100, "%d", ctx.maxFrame);
        SetWindowTextA(GetDlgItem(s->state.floatingWindow
                                      ? reinterpret_cast<HWND>(s->state.floatingWindow)
                                      : main,
                                  panel::kGotoFrameEdit),
                       text);
    }
    if (s->CameraMode() != 0) {
        RefreshLightPanel(s); // 0x411070
        PanelPaint(s);        // 0x414610
    }
}

static void RefreshLoadedScene(MMDApp* s) {
    HWND const main = s->MainWindow();
    InvalidateRect(main, nullptr, FALSE); // 0x458F36
    RelayoutSidebarControls(s);           // 0x442EB0
    s->PhysicsResetPending() = 1;         // 0x458F43
    s->state.windowLayoutReady = 1;       // 0x458F4C

    s->ApplyTimelineLightState();
    TraceSceneLightState(s, "pmm-load-tail");
    PostViewRefresh(s); // 0x40D130
}

SceneReadResult ReadScene(PmmV2LoadContext& ctx, int fd,
                          std::vector<PmmModelLoadWorkspace>& models) {
    auto& app = *ctx.s;
    LoadSceneV2_DisposeAndHeader(ctx, fd);
    app.state.projectedShadowBlendEnabled = 0;
    unsigned char modelCount = 0;
    if (Rd(fd, &app.SelectedModelSlot(), 1) != 1 || Rd(fd, &modelCount, 1) != 1 ||
        app.SelectedModelSlot() >= kModelSlotCount)
        return SceneReadResult::Cancelled;

    models.resize(modelCount);
    for (auto& model : models) {
        if (!ReadSceneModel(ctx, fd, model))
            return SceneReadResult::Cancelled;
    }

    ReleaseSceneTracks(ctx, fd);
    LoadSceneV2_ResetCombos(ctx);
    LoadSceneV2_ReallocateTracks(ctx);
    LoadSceneV2_CameraTrack(ctx, fd);
    LoadSceneV2_LightTrack(ctx, fd);
    const auto result = ReadSceneAccessories(ctx, fd);
    if (result != SceneReadResult::Loaded)
        return result;
    RestoreSceneConfiguration(ctx, fd);
    ReadPhysicsTracks(ctx, fd, modelCount);
    return SceneReadResult::Loaded;
}

} // namespace

void LoadSceneV2(MMDApp* app, int fd) {
    PmmV2LoadContext ctx(app);
    SceneReadResult result;
    {
        std::vector<PmmModelLoadWorkspace> models;
        result = ReadScene(ctx, fd, models);
        _close(fd);
        if (result == SceneReadResult::Loaded) {
            RestoreSceneEnvironment(ctx);
            RestoreModelReferences(ctx, models);
            RepairKeyChains(ctx);
            RestoreEditorControls(ctx);
        }
    }
    if (result == SceneReadResult::Loaded) {
        RefreshLoadedScene(app);
        return;
    }

    ResetAppState(app);
    // Cancelling the accessory picker also relayouts the window. A failed replacement does not.
    if (result != SceneReadResult::AccessoryLoadFailed)
        HandleWindowSize(app);
}

} // namespace mikudancestudio
