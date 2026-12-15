#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <type_traits>

#include "mikudancestudio/accessory_layout.hpp"
#include "mikudancestudio/global_key_layout.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "mikudancestudio/timeline_selection_grid.hpp"

namespace mikudancestudio {
namespace {

constexpr int kListLeft = 91;
constexpr int kIconLeft = 95;
constexpr int kGridTopY = 16;
constexpr int kIcon = 11;
constexpr int kSheetOffX = 0;
constexpr int kSheetGroupX = kIcon;
constexpr int kSheetOnX = 2 * kIcon;
constexpr int kSheetSelectedGroupX = 3 * kIcon;
constexpr int kSheetMaskX = 4 * kIcon;

void ClearHitMaps(MMDAppState& state, int columns) {
    const int cells = columns * kTimelineHitGridStride;
    std::fill_n(state.rowHitBone, cells, 0);
    std::fill_n(state.rowHitMorph, cells, 0);
    std::fill_n(state.rowHitIk, cells, 0);
    std::fill_n(state.rowHitBand0, kTimelineHitGridStride, -1);
    std::fill_n(state.rowHitBand1, kTimelineHitGridStride, -1);
    std::fill_n(state.rowHitBand2, kTimelineHitGridStride, -1);
    std::fill_n(state.rowHitBand3, kTimelineHitGridStride, -1);
    std::fill(std::begin(state.rowHitAcc), std::end(state.rowHitAcc), -1);
}

struct TimelinePanel {
    MMDApp& app;
    HDC panel;
    HDC icons;
    int scroll;
    int columns;

    template <class Key, class Draw> void DrawTrack(Key* keys, int root, Draw draw) const {
        int index = root;
        do {
            auto& key = keys[index];
            const int frame = static_cast<int>(key.frame);
            if (frame >= scroll + columns)
                break;
            if (frame >= scroll)
                draw(key, index, frame - scroll);
            index = static_cast<int>(key.next);
        } while (index);
    }

    void DrawMarker(int column, int row, int image, bool physics = false) const {
        const int x = kTimelineFrameColumnWidth * column + kIconLeft;
        const int y = kTimelineTrackRowHeight * row + 17;
        const int sheetY = physics ? kIcon : 0;
        BitBlt(panel, x, y, kIcon, kIcon, icons, kSheetMaskX, sheetY, SRCAND);
        BitBlt(panel, x, y, kIcon, kIcon, icons, image, sheetY, SRCPAINT);
    }

    template <class Key> void DrawGlobalTrack(Key* keys, int row, int* hits) const {
        if (!keys)
            return;
        DrawTrack(keys, 0, [&](const Key& key, int index, int column) {
            DrawMarker(column, row, key.selected ? kSheetOnX : kSheetOffX);
            hits[column] = index;
        });
    }

    void DrawGlobalKeys() const {
        DrawGlobalTrack(app.CameraKeys(), 0, app.state.rowHitBand0);
        DrawGlobalTrack(app.LightKeys(), 1, app.state.rowHitBand1);
        DrawGlobalTrack(app.ShadowKeys(), 2, app.state.rowHitBand2);
        DrawGlobalTrack(app.GravityKeys(), 3, app.state.rowHitBand3);
        for (int row = 0; row < kTimelineHitGridStride; ++row) {
            const int slot = app.state.jointLineMap[row];
            if (slot < 0 || slot >= mdl::kAccessorySlotCount || !app.AccessoryKeys(slot))
                break;
            DrawTrack(app.AccessoryKeys(slot), 0, [&](const auto& key, int index, int column) {
                DrawMarker(column, row + kTimelineFixedTracks,
                           key.selected ? kSheetOnX : kSheetOffX);
                app.state.rowHitAcc[TimelineCell(column, row)] = index;
            });
        }
    }

    // A negative row groups multiple keys into the same marker. Selection
    // must reach every member, including those hidden by another marker.
    void SelectGroupMember(std::uint8_t& selected, int column, int row, bool bone) const {
        if (!app.TimelineDragActive() || app.DraggingTimelineKeys())
            return;
        if (app.TimelineRangeFirstColumn() <= column && column < app.TimelineRangeLastColumn() &&
            app.TimelineRangeFirstRow() <= row && row < app.TimelineRangeLastRow()) {
            selected = !app.CtrlModifierActive() && !(bone && app.TimelineRangeApplyEnabled());
        } else if (!app.ShiftModifierActive()) {
            selected = 0;
        }
    }

    template <class Key>
    void DrawModelTrack(Key* keys, int head, int link, int* hits, bool hasRigidBody = false) const {
        if (link <= -kTimelineHitGridStride || link >= kTimelineHitGridStride)
            return;
        const bool grouped = link < 0;
        const int row = grouped ? -link : link;
        constexpr bool bone = std::is_same_v<Key, mdl::BoneKey>;
        DrawTrack(keys, head, [&](Key& key, int index, int column) {
            auto& hit = hits[TimelineCell(column, row)];
            bool physics = false;
            if constexpr (bone)
                physics = hasRigidBody && !key.physicsDisabled;
            if (!grouped) {
                if (key.allocated || hit >= 0)
                    DrawMarker(column, row, key.allocated ? kSheetOnX : kSheetOffX, physics);
                hit = index ? index : kTimelineRootHit;
                return;
            }

            SelectGroupMember(key.allocated, column, row, bone);
            if (key.allocated || (bone && hit == kTimelineSelectedGroup)) {
                DrawMarker(column, row, kSheetSelectedGroupX, physics);
                hit = kTimelineSelectedGroup;
            } else if (bone || hit >= 0) {
                DrawMarker(column, row, kSheetGroupX, physics);
                hit = kTimelineUnselectedGroup;
            }
        });
    }

    void DrawModelKeys(mdl::ModelRecord& model) const {
        const int displayRow = model.boneListSelLine;
        if (displayRow > 0 && displayRow < kTimelineHitGridStride) {
            DrawTrack(model.displayKeys, 0, [&](const auto& key, int index, int column) {
                DrawMarker(column, displayRow, key.allocated ? kSheetOnX : kSheetOffX);
                app.state.rowHitIk[TimelineCell(column, displayRow)] =
                    index ? index : kTimelineRootHit;
            });
        }
        for (std::uint32_t i = 0; i < model.morphCount; ++i) {
            const int link = model.morphTimelineRows[i];
            if (link)
                DrawModelTrack(model.morphKeys, i, link, app.state.rowHitMorph);
        }
        for (std::uint32_t i = 0; i < model.boneCount; ++i) {
            const int link = model.boneTimelineRows[i];
            if (link || i == model.displayRootBone)
                DrawModelTrack(model.boneKeys, i, link, app.state.rowHitBone,
                               model.boneTable[i].hasRigidBody != 0);
        }
    }
};

} // namespace

void PanelPaint(MMDApp* app) {
    const std::int32_t sidebar = app->SidebarWidth();
    const int listW = app->Renderer()->screenWidth;
    const int listH = app->Renderer()->screenHeight;
    HDC panel = app->PanelDC();
    const int scroll = app->state.timelineStartFrame;

    // Restore the clean background before drawing the ruler and keys.
    HDC dc = CreateCompatibleDC(nullptr);
    SelectObject(dc, reinterpret_cast<HGDIOBJ>(app->state.bmpPanelSpare));
    BitBlt(panel, kListLeft, 0, sidebar, listH, dc, kListLeft, 0, SRCCOPY);
    DeleteDC(dc);

    const auto drawRows = [&](int first, UiThemeColor theme) {
        const auto color = app->ThemeColor(theme);
        const HPEN pen = CreatePen(PS_SOLID, 1, color);
        const HBRUSH brush = CreateSolidBrush(color);
        const auto oldPen = SelectObject(panel, pen);
        const auto oldBrush = SelectObject(panel, brush);
        for (int row = first; row < kTimelineHitGridStride; row += 2) {
            if (app->PanelRowFlags()[row]) {
                const int y = kGridTopY + row * kTimelineTrackRowHeight;
                Rectangle(panel, kListLeft, y, listW, y + kTimelineTrackRowHeight - 1);
            }
        }
        SelectObject(panel, oldPen);
        SelectObject(panel, oldBrush);
        DeleteObject(pen);
        DeleteObject(brush);
    };
    drawRows(1, UiThemeColor::PanelHeader);
    drawRows(0, UiThemeColor::PanelBody);

    const int columns =
        std::min(kTimelineHitGridStride, (sidebar - 84) / kTimelineFrameColumnWidth);
    if (columns < 0)
        return;
    for (int column = 0; column < columns; ++column) {
        const int x = kTimelineFirstFrameX + column * kTimelineFrameColumnWidth;
        const int frame = scroll + column;
        const bool current = frame == app->CurrentFrame();
        const bool major = static_cast<std::uint32_t>(frame) % 5 == 0;
        if (current || major) {
            char label[16];
            sprintf_s(label, "%-4d", frame);
            const auto color =
                app->ThemeColor(current ? UiThemeColor::SelectionText : UiThemeColor::DisabledText);
            DrawGlyph(app, label, panel, 12, x - 3, 3, GetRValue(color), GetGValue(color),
                      GetBValue(color), 1);
        }
        const auto lineColor = current ? UiThemeColor::SelectionText
                               : major ? UiThemeColor::SelectionFill
                                       : UiThemeColor::SelectionBorder;
        HPEN line = CreatePen(PS_SOLID, 1, app->ThemeColor(lineColor));
        const auto oldPen = SelectObject(panel, line);
        MoveToEx(panel, x, kGridTopY, nullptr);
        LineTo(panel, x, listH);
        SelectObject(panel, oldPen);
        DeleteObject(line);
    }

    ClearHitMaps(app->state, columns);
    HDC icons = CreateCompatibleDC(nullptr);
    SelectObject(icons, reinterpret_cast<HGDIOBJ>(app->state.bmpRes101));

    const TimelinePanel timeline{*app, panel, icons, scroll, columns};
    auto lastFrame = app->LastRegisteredFrame();
    if (app->CameraMode()) {
        timeline.DrawGlobalKeys();
    } else if (auto* model = app->SelectedModel()) {
        timeline.DrawModelKeys(*model);
        lastFrame = std::max(lastFrame, model->maxFrame);
    }

    const auto pos = static_cast<std::uint32_t>(scroll);
    SCROLLINFO scrollInfo{};
    scrollInfo.cbSize = sizeof(scrollInfo);
    scrollInfo.fMask = SIF_ALL;
    scrollInfo.nMin = 0;
    const auto nMax = std::max({pos + static_cast<std::uint32_t>(columns), lastFrame + 20u,
                                static_cast<std::uint32_t>(app->CurrentFrame()) +
                                    static_cast<std::uint32_t>(columns / 2)});
    scrollInfo.nMax = static_cast<int>(nMax) - 1;
    scrollInfo.nPage = static_cast<DWORD>(columns);
    scrollInfo.nPos = static_cast<int>(pos);
    app->state.timelineScrollNPage = static_cast<std::int32_t>(scrollInfo.nPage);
    app->state.timelineScrollNPos = scrollInfo.nPos;
    SetScrollInfo(GetDlgItem(static_cast<HWND>(app->Hwnd()), panel::kTimelineHScroll), SB_CTL,
                  &scrollInfo, TRUE);

    RECT rc{};
    GetClientRect(static_cast<HWND>(app->Hwnd()), &rc);
    if (app->TimelineDragActive() != 0 && app->DraggingTimelineKeys() == 0) {
        HPEN box = CreatePen(PS_SOLID, 1, 0x969696);
        const auto oldPen = SelectObject(panel, box);
        int x2 = app->MouseX() - kTimelinePanelLeft;
        int y2 = app->MouseY() - kTimelinePanelTop;
        if (x2 < kListLeft)
            x2 = kListLeft;
        if (y2 < 17)
            y2 = 17;
        if (x2 > sidebar - 28)
            x2 = sidebar - 28;
        if (y2 > rc.bottom - 396)
            y2 = rc.bottom - 396;
        const int ax = app->SelectionBoxAnchorX();
        const int ay = app->SelectionBoxAnchorY();
        MoveToEx(panel, ax, ay, nullptr);
        LineTo(panel, ax, y2);
        LineTo(panel, x2, y2);
        LineTo(panel, x2, ay);
        LineTo(panel, ax, ay);
        SelectObject(panel, oldPen);
        DeleteObject(box);
    }
    DeleteDC(icons);
    PostViewRefresh(app);
    rc.bottom -= 248;
    rc.left = kTimelinePanelLeft;
    rc.top = kTimelinePanelTop;
    rc.right = sidebar - 19;
    InvalidateRect(static_cast<HWND>(app->Hwnd()), &rc, FALSE);
}

} // namespace mikudancestudio
