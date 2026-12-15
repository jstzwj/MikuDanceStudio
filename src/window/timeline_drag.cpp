#include "timeline_selection.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/timeline_selection_grid.hpp"
#include "../model/bone_edit_history.hpp"

#include <algorithm>
#include <iterator>

namespace mikudancestudio {
namespace {
using Band = TimelineSelectionBand;

void ClickKey(MMDApp& app, std::uint8_t& selected) {
    if (app.ShiftModifierActive()) {
        selected = !selected;
    } else if (selected) {
        app.DraggingTimelineKeys() = 1;
    } else {
        if (app.CameraMode())
            ClearGlobalTimelineKeySelection(app);
        else
            ClearModelTimelineKeySelection(app);
        selected = 1;
    }
}

std::uint8_t* AccessorySelection(MMDApp& app, std::size_t cell, int row) {
    const int index = app.state.rowHitAcc[cell];
    const int slot = app.state.jointLineMap[row];
    if (index < 0 || slot < 0 || slot >= mdl::kAccessorySlotCount)
        return nullptr;
    auto* keys = app.AccessoryKeys(slot);
    return keys ? &keys[index].selected : nullptr;
}

std::uint8_t* GlobalSelection(MMDApp& app, int column, int row) {
    const auto selected = [column](const auto& hits, auto* keys) -> std::uint8_t* {
        const int index = hits[column];
        return index < 0 || !keys ? nullptr : &keys[index].selected;
    };
    switch (row) {
    case 0:
        return selected(app.state.rowHitBand0, app.CameraKeys());
    case 1:
        return selected(app.state.rowHitBand1, app.LightKeys());
    case 2:
        return selected(app.state.rowHitBand2, app.ShadowKeys());
    case 3:
        return selected(app.state.rowHitBand3, app.GravityKeys());
    default:
        return AccessorySelection(app, TimelineCell(column, row - kTimelineFixedTracks),
                                  row - kTimelineFixedTracks);
    }
}

void ClickModelCell(MMDApp& app, mdl::ModelRecord& model, int column, int row) {
    const auto cell = TimelineCell(column, row);
    const int display = app.state.rowHitIk[cell];
    const int morph = app.state.rowHitMorph[cell];
    const int bone = app.state.rowHitBone[cell];
    const auto click = [&](auto* keys, int hit, bool grouped) {
        if (hit > 0 || hit == kTimelineRootHit)
            ClickKey(app, keys[hit == kTimelineRootHit ? 0 : hit].allocated);
        else if (grouped && (hit == kTimelineSelectedGroup || hit == kTimelineUnselectedGroup))
            StageModelTimelineRangeCell(app, hit, column, row, app.ShiftModifierActive());
    };
    click(model.displayKeys, display, false);
    click(model.morphKeys, morph, true);
    click(model.boneKeys, bone, true);
    if (!display && !morph && !bone && !app.ShiftModifierActive())
        ClearModelTimelineKeySelection(app);
}

// Selection bounds use the midpoint of each cell. At an exact midpoint the
// lower edge includes the preceding cell and the upper edge stays exclusive.
struct CellRange {
    int first;
    int last;
};

CellRange SelectionBounds(int lo, int hi, int origin, int pitch) {
    const int half = pitch / 2;
    lo -= origin - half;
    hi -= origin - half;
    const int first = lo / pitch - (lo % pitch <= half);
    const int last = hi / pitch + (hi % pitch > half);
    return {std::max(0, first), std::min(kTimelineHitGridStride, last)};
}

void SelectGlobalBox(MMDApp& app, CellRange columns, int top, int bottom) {
    if (!app.ShiftModifierActive()) {
        // A shrinking box clears only the keys represented in the hit maps.
        for (int column = 0; column < kTimelineHitGridStride; ++column)
            for (int row = 0; row < kTimelineFixedTracks; ++row)
                if (auto* selected = GlobalSelection(app, column, row))
                    *selected = 0;
        VisitTimelineSelectionCells(0, kTimelineHitGridStride, 0, kTimelineHitGridStride,
                                    [&](std::size_t cell, int row) {
                                        if (auto* selected = AccessorySelection(app, cell, row))
                                            *selected = 0;
                                    });
    }

    const auto mark = static_cast<std::uint8_t>(!app.CtrlModifierActive());
    // The boundary between two fixed tracks belongs to both during box selection.
    for (int row = 0; row < kTimelineFixedTracks; ++row) {
        const int y = kTimelineFirstTrackY + row * kTimelineTrackRowHeight;
        if (bottom < y || top > y + kTimelineTrackRowHeight)
            continue;
        for (int column = columns.first; column < columns.last; ++column)
            if (auto* selected = GlobalSelection(app, column, row))
                *selected = mark;
    }
    const auto rows =
        SelectionBounds(top, bottom, kTimelineFirstAccessoryY, kTimelineTrackRowHeight);
    VisitTimelineSelectionCells(columns.first, columns.last, rows.first, rows.last,
                                [&](std::size_t cell, int row) {
                                    if (auto* selected = AccessorySelection(app, cell, row))
                                        *selected = mark;
                                });
}

void SelectModelBox(MMDApp& app, mdl::ModelRecord& model, CellRange columns, CellRange rows) {
    if (!app.ShiftModifierActive()) {
        // MMD resets the display and bone roots explicitly, leaving the morph root alone.
        model.displayKeys[0].allocated = 0;
        model.boneKeys[0].allocated = 0;
        for (std::size_t cell = 0; cell < std::size(app.state.rowHitBone); ++cell) {
            if (const int hit = app.state.rowHitIk[cell]; hit > 0)
                model.displayKeys[hit].allocated = 0;
            if (const int hit = app.state.rowHitMorph[cell]; hit > 0)
                model.morphKeys[hit].allocated = 0;
            if (const int hit = app.state.rowHitBone[cell]; hit > 0)
                model.boneKeys[hit].allocated = 0;
        }
    }
    const auto mark = static_cast<std::uint8_t>(!app.CtrlModifierActive());
    const auto select = [mark](auto* keys, int hit) {
        if (hit > 0 || hit == kTimelineRootHit)
            keys[hit == kTimelineRootHit ? 0 : hit].allocated = mark;
    };
    VisitTimelineSelectionCells(columns.first, columns.last, rows.first, rows.last,
                                [&](std::size_t cell, int) {
                                    select(model.displayKeys, app.state.rowHitIk[cell]);
                                    select(model.morphKeys, app.state.rowHitMorph[cell]);
                                    select(model.boneKeys, app.state.rowHitBone[cell]);
                                });

    // Collapsed rows represent multiple keys. PanelPaint visits their members.
    app.TimelineRangeFirstColumn() = columns.first;
    app.TimelineRangeLastColumn() = columns.last;
    app.TimelineRangeFirstRow() = rows.first;
    app.TimelineRangeLastRow() = rows.last;
}

void UpdateSelectionBox(MMDApp& app) {
    const int x = app.SelectionBoxAnchorX() + kTimelinePanelLeft;
    const int y = app.SelectionBoxAnchorY() + kTimelinePanelTop;
    const int top = std::min(y, app.MouseY());
    const int bottom = std::max(y, app.MouseY());
    auto columns = SelectionBounds(std::min(x, app.MouseX()), std::max(x, app.MouseX()),
                                   kTimelineFirstFrameX, kTimelineFrameColumnWidth);
    columns.last = std::min(columns.last, app.SidebarWidth() - 22);
    if (app.CameraMode())
        SelectGlobalBox(app, columns, top, bottom);
    else if (auto* model = app.SelectedModel())
        SelectModelBox(app, *model, columns,
                       SelectionBounds(top, bottom, kTimelineFirstTrackY, kTimelineTrackRowHeight));
    else
        return;
    PanelPaint(&app);
    app.ClearTimelineRange();
}

template <class Key>
void MoveKey(Key* keys, int index, int originalFrame, int delta, std::uint32_t& lastFrame) {
    auto& key = keys[index];
    const int target = static_cast<int>(static_cast<std::uint32_t>(originalFrame) + delta);
    if (delta == 0) {
        key.frame = originalFrame;
    } else if (delta < 0) {
        const int first = static_cast<int>(keys[key.previous].frame + 1);
        if (target <= first)
            key.frame = first;
        else if (target > 0)
            key.frame = target;
    } else {
        key.frame =
            key.next ? std::min(target, static_cast<int>(keys[key.next].frame - 1)) : target;
        lastFrame = std::max(lastFrame, key.frame);
    }
}

void MoveSelectedKeys(MMDApp& app) {
    const int delta =
        (app.MouseX() - app.SelectionBoxAnchorX() - kTimelinePanelLeft) / kTimelineFrameColumnWidth;
    app.SceneModified() = 1;

    // Move the leading key first so the following key sees its updated neighbour.
    const auto moveBand = [&](Band band, auto move) {
        const auto& records = app.TimelineSelectionRecords(band);
        if (delta > 0)
            std::for_each(records.rbegin(), records.rend(), move);
        else
            std::for_each(records.begin(), records.end(), move);
    };
    const auto moveTrack = [&](Band band, auto* keys, int roots, std::uint32_t& lastFrame) {
        moveBand(band, [&](const TimelineSelectionRecord& record) {
            if (record.keyIndex < roots)
                return;
            MoveKey(keys, record.keyIndex, record.originalFrame, delta, lastFrame);
            if (delta > 0)
                app.LastRegisteredFrame() = std::max(app.LastRegisteredFrame(), lastFrame);
        });
    };
    if (app.CameraMode()) {
        auto& last = app.LastRegisteredFrame();
        moveTrack(Band::Camera, app.CameraKeys(), 1, last);
        moveTrack(Band::Light, app.LightKeys(), 1, last);
        moveTrack(Band::SelfShadow, app.ShadowKeys(), 1, last);
        moveTrack(Band::Gravity, app.GravityKeys(), 1, last);
        moveBand(Band::Accessory, [&](const TimelineSelectionRecord& record) {
            if (record.accessoryKeyIndex > 0)
                MoveKey(app.AccessoryKeys(record.accessorySlot), record.accessoryKeyIndex,
                        record.originalFrame, delta, last);
        });
        PanelPaint(&app);
        RefreshGlobalTracks(&app);
    } else if (auto* model = app.SelectedModel()) {
        moveTrack(Band::ModelDisplay, model->displayKeys, 1, model->maxFrame);
        moveTrack(Band::ModelMorph, model->morphKeys, model->morphCount, model->maxFrame);
        moveTrack(Band::ModelBone, model->boneKeys, model->boneCount, model->maxFrame);
        PanelPaint(&app);
        SeekModelFrame(*model, app.CurrentFrame(), app.PlaybackPhysicsMode());
    }
}
} // namespace

void BeginTimelineDrag(MMDApp& app) {
    if (app.PlaybackActive())
        return;
    const int column = (app.MouseX() - kTimelineFirstFrameX) / kTimelineFrameColumnWidth;
    const int row = (app.MouseY() - kTimelineFirstTrackY) / kTimelineTrackRowHeight;
    if (column < 0 || column >= kTimelineHitGridStride || row < 0 ||
        row >= kTimelineHitGridStride + (app.CameraMode() ? kTimelineFixedTracks : 0))
        return;

    app.DraggingTimelineKeys() = 0;
    if (app.CameraMode()) {
        if (auto* selected = GlobalSelection(app, column, row))
            ClickKey(app, *selected);
        else if (!app.ShiftModifierActive())
            ClearGlobalTimelineKeySelection(app);
    } else if (auto* model = app.SelectedModel()) {
        ClickModelCell(app, *model, column, row);
    } else {
        return;
    }

    app.TimelineDragActive() = 1;
    app.SelectionBoxAnchorX() = app.MouseX() - kTimelinePanelLeft;
    app.SelectionBoxAnchorY() = app.MouseY() - kTimelinePanelTop;
    if (app.DraggingTimelineKeys()) {
        app.ReleaseTimelineSelectionRecords();
        if (app.CameraMode()) {
            CollectGlobalTimelineSelection(app);
        } else {
            auto& model = *app.SelectedModel();
            const mdl::ModelKeySelection selection(model);
            SnapshotBoneKeys(model, app.CurrentFrame(), selection.bones,
                             static_cast<HWND>(app.Hwnd()));
            CollectModelTimelineSelection(app, selection);
        }
    }
    PanelPaint(&app);
    app.ClearTimelineRange();
    SelectionReeval(&app);
}

void UpdateTimelineDrag(MMDApp& app) {
    if (app.DraggingTimelineKeys())
        MoveSelectedKeys(app);
    else if (app.TimelineDragActive())
        UpdateSelectionBox(app);
}

void EndTimelineDrag(MMDApp& app) {
    if (!app.TimelineDragActive())
        return;
    app.ReleaseTimelineSelectionRecords();
    app.TimelineDragActive() = 0;
    app.DraggingTimelineKeys() = 0;
    PanelPaint(&app);
    SelectionReeval(&app);
}

} // namespace mikudancestudio
