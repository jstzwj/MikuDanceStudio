// Timeline selection setter. Selecting a new global or accessory track clears
// all accessory row selections and refreshes the panel. Selecting an already
// active track is a no-op. Reference: MMD 9.32 x64, RVA 0x9F4F0.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <cstdint>
#include <cstdio>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"

namespace mikudancestudio {
namespace {

void ClearAccessoryRowSelection(MMDApp* app) {
    for (int slot = 0; slot < 255; ++slot) {
        if (auto* accessory = app->AccessorySlots()[slot])
            accessory->rowSelected = 0;
    }
}

// --- sub_4C2680 (CloseDataFile) field offsets -------------------------------
// Offsets inside the 0x25C-byte stream/read context object (reached as
// app+0xCC (audioContext); e.g. Timer100 0x429770 does
// "mov ecx, [esi+0CCh]; call sub_4C2680").
constexpr std::size_t kStreamBufOffset = 0x14;    // read buffer offset (dword)
constexpr std::size_t kStreamFilePtr = 0x2C;      // FILE* stream
constexpr std::size_t kStreamAsyncActive = 0x234; // async-read active (dword)
constexpr std::size_t kStreamFileHandle = 0x244;  // file HANDLE
constexpr std::size_t kStreamCompletion = 0x248;  // 0 idle / 1 stop / 2 done

// ===========================================================================
// VA 0x00440AC0 - original: sub_440AC0
// ===========================================================================
// Original IDs are -1..-4 for global tracks and 0..254 for accessory slots.
// Keep the original selection and notification sequence behind typed callers.
void SelectTimelineTrackById(int area) {
    MMDApp* app = g_Block;

    // ---- area == -1: activate track 0 ------------------------------------
    if (area == -1) { // 0x00440AC8 cmp ebx, -1
        if (app->GlobalTrackSelected(GlobalTimelineTrack::Camera) == 0) {
            app->SelectGlobalTimelineTrack(GlobalTimelineTrack::Camera);
            ClearAccessoryRowSelection(app);
            RebuildTimelineTrackPanel(app); // 0x00440B48 call sub_42F1E0
        }
        return;
    }

    // ---- area == -2: activate track 1 ------------------------------------
    if (area == -2) { // 0x00440B53 cmp ebx, -2
        if (app->GlobalTrackSelected(GlobalTimelineTrack::Light) == 0) {
            app->SelectGlobalTimelineTrack(GlobalTimelineTrack::Light);
            ClearAccessoryRowSelection(app);
            RebuildTimelineTrackPanel(app); // 0x00440BD8 call sub_42F1E0
        }
        return;
    }

    // ---- area == -3: activate track 2 ------------------------------------
    if (area == -3) { // 0x00440BE3 cmp ebx, -3
        if (app->GlobalTrackSelected(GlobalTimelineTrack::SelfShadow) == 0) {
            app->SelectGlobalTimelineTrack(GlobalTimelineTrack::SelfShadow);
            ClearAccessoryRowSelection(app);
            RebuildTimelineTrackPanel(app); // 0x00440C68 call sub_42F1E0
        }
        return;
    }

    // ---- area == -4: activate track 3 ------------------------------------
    if (area == -4) { // 0x00440C73 cmp ebx, -4
        if (app->GlobalTrackSelected(GlobalTimelineTrack::Gravity) == 0) {
            app->SelectGlobalTimelineTrack(GlobalTimelineTrack::Gravity);
            ClearAccessoryRowSelection(app);
            RebuildTimelineTrackPanel(app); // 0x00440CF8 call sub_42F1E0
        }
        return;
    }

    auto* accessory = app->AccessorySlots()[area];
    if (accessory != nullptr && accessory->rowSelected == 0) {
        app->ClearGlobalTimelineTrackSelection();
        ClearAccessoryRowSelection(app);
        app->AccessorySlots()[area]->rowSelected = 1;
        RebuildTimelineTrackPanel(app);
    }
}

} // namespace

void SelectTimelineTrack(GlobalTimelineTrack track) {
    SelectTimelineTrackById(-1 - static_cast<int>(track));
}

void SelectAccessoryTimelineTrack(int slot) {
    SelectTimelineTrackById(slot);
}

} // namespace mikudancestudio
