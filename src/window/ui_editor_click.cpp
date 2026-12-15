// Timeline, track list and interpolation curve mouse input.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <commctrl.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>

#include "timeline_selection.hpp"
#include "slider_position.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/timeline_selection_grid.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/panel_controls.hpp"

namespace mikudancestudio {

namespace {
void ToggleTimelineGroup(MMDApp& app, int row) {
    if (app.CameraMode() || !app.SelectedModel() || row >= kTimelineHitGridStride)
        return;
    auto& model = *app.SelectedModel();
    const auto group = static_cast<std::int8_t>(model.boneListRowType[row]);
    if (group > 0) {
        auto& expanded = model.displayGroups[group].flags;
        expanded = !expanded;
        RebuildTimelineTrackPanel(&app);
    }
}

void ClickGlobalTrackName(MMDApp& app, int row) {
    if (!app.ShiftModifierActive()) {
        for (int i = 0; i < mdl::kAccessorySlotCount; ++i)
            if (auto* accessory = app.AccessorySlot(i))
                accessory->rowSelected = 0;
        app.ClearGlobalTimelineTrackSelection();
    }
    if (row < kTimelineFixedTracks) {
        auto& selected = app.GlobalTrackSelected(static_cast<GlobalTimelineTrack>(row));
        selected = !selected;
        RebuildTimelineTrackPanel(&app);
        return;
    }
    const int track = row - kTimelineFixedTracks;
    if (track >= kTimelineHitGridStride)
        return;
    const int slot = app.state.jointLineMap[track];
    if (slot >= 0 && slot < mdl::kAccessorySlotCount && app.AccessorySlot(slot)) {
        auto& accessory = *app.AccessorySlot(slot);
        accessory.rowSelected = !accessory.rowSelected;
        if (accessory.rowSelected)
            app.SelectedAccessorySlot() = static_cast<std::uint8_t>(slot);
        RebuildTimelineTrackPanel(&app);
        if (accessory.rowSelected) {
            SendDlgItemMessageA(static_cast<HWND>(app.Hwnd()), panel::kAccessoryCombo, CB_SETCURSEL,
                                accessory.order, 0);
            SyncAccessoryEditPanel(&app);
        }
    }
    InvalidateSelectionReadouts(&app);
}

void ShowSelectedMorph(HWND window, mdl::ModelRecord& model, int index) {
    static constexpr struct {
        int combo, slider, edit;
    } controls[] = {
        {panel::kMorphCombo0, panel::kMorphSlider0, panel::kMorphEdit0},
        {panel::kMorphCombo1, panel::kMorphSlider1, panel::kMorphEdit1},
        {panel::kMorphCombo2, panel::kMorphSlider2, panel::kMorphEdit2},
        {panel::kMorphCombo3, panel::kMorphSlider3, panel::kMorphEdit3},
    };
    const auto& morph = model.morphs[index];
    const auto lane = static_cast<unsigned>(morph.panel) - 1;
    if (lane >= std::size(controls))
        return;
    model.selectedMorphs[lane] = index;
    const auto& ids = controls[lane];
    const HWND combo = GetDlgItem(window, ids.combo);
    const auto count = SendMessageA(combo, CB_GETCOUNT, 0, 0);
    for (int i = 0; i < count; ++i) {
        char name[100]{};
        const auto length = SendMessageA(combo, CB_GETLBTEXTLEN, i, 0);
        if (length < 0 || length >= static_cast<LRESULT>(sizeof name))
            continue;
        SendMessageA(combo, CB_GETLBTEXT, i, reinterpret_cast<LPARAM>(name));
        if (!std::strcmp(name, morph.name) || !std::strcmp(name, morph.nameEn))
            SendMessageA(combo, CB_SETCURSEL, i, 0);
    }
    SendDlgItemMessageA(window, ids.slider, TBM_SETPOS, TRUE,
                        SliderPositionInHundredths(morph.value));
    char value[64];
    sprintf_s(value, "%5.4f", static_cast<double>(morph.value));
    SetDlgItemTextA(window, ids.edit, value);
}

void ClickModelTrackName(MMDApp& app, mdl::ModelRecord& model, int row) {
    if (row >= kTimelineHitGridStride)
        return;
    if (!app.ShiftModifierActive()) {
        std::fill_n(model.boneSelection, model.boneCount, 0);
        for (int i = 0; i < model.facialFrameCount; ++i)
            model.displayFrames[i].selected = 0;
        model.displayKeyframesPresent = 0;
    }

    const int index = model.boneListRowRecord[row];
    if (index >= 0) {
        auto& selected = model.boneSelection[index];
        selected = !selected;
        if (selected)
            model.selectedBone = index;
        RebuildTimelineTrackPanel(&app);
    } else if (index != -999) {
        const int morph = -1 - index;
        for (int i = 0; i < model.facialFrameCount; ++i) {
            auto& face = model.displayFrames[i];
            if (face.targetIndex != morph)
                continue;
            face.selected = !face.selected;
            if (face.selected)
                ShowSelectedMorph(static_cast<HWND>(app.Hwnd()), model, morph);
            RebuildTimelineTrackPanel(&app);
            break;
        }
    }

    // Headers have no individual target. Toggle their members as a group.
    const auto group = static_cast<std::int8_t>(model.boneListRowType[row]);
    if (group == 1) {
        model.displayKeyframesPresent = !model.displayKeyframesPresent;
    } else if (group == 2) {
        for (int i = 0; i < model.facialFrameCount; ++i) {
            auto& face = model.displayFrames[i];
            face.selected = !face.selected;
        }
    } else if (group > 0) {
        for (std::uint32_t i = 0; i < model.displayBoneCount; ++i) {
            const auto& member = model.displayBones[i];
            if (member.groupIndex == group) {
                auto& selected = model.boneSelection[member.targetIndex];
                selected = !selected;
            }
        }
    }
    if (group > 0)
        RebuildTimelineTrackPanel(&app);
    InvalidateSelectionReadouts(&app);
}

void BeginInterpolationDrag(MMDApp& app, int x, int y, int bottom) {
    if (!app.state.interpCurveUniformFound || app.PlaybackActive())
        return;
    const auto& points = app.state.interpCurveControlCache;
    for (int i = 0; i < 2; ++i) {
        const int dx = x - static_cast<std::int8_t>(points[2 * i]);
        const int dy = y - bottom - static_cast<std::int8_t>(points[2 * i + 1]);
        if (dx <= 3 || dx >= 13 || dy <= -140 || dy >= -130)
            continue;
        if (auto* model = app.SelectedModel())
            SnapshotSelectedKeysForUndo(model, app.CurrentFrame());
        app.DraggedInterpolationPoint() =
            i == 0 ? InterpolationControlPoint::First : InterpolationControlPoint::Second;
        return;
    }
}
} // namespace

void HandleLButtonDown(MMDApp* app) {
    if (app->FullscreenMode())
        return;

    const HWND hwnd = static_cast<HWND>(app->Hwnd());
    RECT rc{};
    GetClientRect(hwnd, &rc);
    const int x = app->MouseX();
    const int y = app->MouseY();
    const int sidebar = app->SidebarWidth();
    if (!app->FloatingWindow() && y <= rc.bottom - 158 && x >= sidebar && x <= sidebar + 6) {
        app->SidebarResizeDragging() = 1;
        app->WindowLayoutReady() = 0;
        return;
    }
    if (y > kTimelineFirstTrackY && y < rc.bottom - 248) {
        const int row = (y - kTimelineFirstTrackY) / kTimelineTrackRowHeight;
        if (x > 4 && x < 20) {
            ToggleTimelineGroup(*app, row);
            return;
        }
        if (x > 20 && x <= 95) {
            if (app->CameraMode())
                ClickGlobalTrackName(*app, row);
            else if (auto* model = app->SelectedModel())
                ClickModelTrackName(*app, *model, row);
            return;
        }
        if (x > 95 && x < sidebar - 18) {
            BeginTimelineDrag(*app);
            return;
        }
    }
    if (x > kTimelineFirstFrameX && x < sidebar - 18 && y >= kTimelinePanelTop &&
        y < kTimelineFirstTrackY) {
        if (!app->PlaybackActive()) {
            app->CameraAttachmentTransformSuppressed() = 0;
            SeekTimelineAtX(app, x);
        }
        return;
    }

    BeginInterpolationDrag(*app, x, y, rc.bottom);
}

void HandleLButtonUp(MMDApp* app) {
    app->SidebarResizeDragging() = 0;
    app->WindowLayoutReady() = 1;
    EndTimelineDrag(*app);
    app->DraggedInterpolationPoint() = InterpolationControlPoint::None;
}

} // namespace mikudancestudio
