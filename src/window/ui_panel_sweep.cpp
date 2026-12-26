#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <algorithm>
#include <cstdint>
#include <iterator>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/timeline_selection_grid.hpp"

namespace mikudancestudio {
namespace {

constexpr int kLabelWidth = 91;
constexpr int kFirstLabelY = 17;
constexpr int kDisplayGroup = 1;
constexpr int kMorphGroup = 2;

constexpr char kJpPlus[] = "\x81\x7b";
constexpr char kJpMinus[] = "\x81\x7c";
constexpr char kJpCamera[] = "\x83\x4a\x83\x81\x83\x89";
constexpr char kJpLight[] = "\x8f\xc6\x81\x40\x96\xbe";
constexpr char kJpShadow[] = "\x83\x5a\x83\x8b\x83\x74\x89\x65";
constexpr char kJpGravity[] = "\x8f\x64\x81\x40\x97\xcd";

struct TimelineLabels {
    MMDApp& app;
    HDC panel;
    bool english;

    void Draw(const char* name, int row, bool selected, int x = 12) const {
        const auto color =
            app.ThemeColor(selected ? UiThemeColor::Accent : UiThemeColor::DisabledText);
        const int y = kFirstLabelY + row * kTimelineTrackRowHeight;
        DrawGlyph(&app, name, panel, 12, x, y, GetRValue(color), GetGValue(color), GetBValue(color),
                  1);
        if (selected)
            app.PanelRowFlags()[row] = 1;
    }

    void DrawGlobalTracks() const {
        const auto header = [&](GlobalTimelineTrack track, const char* en, const char* jp) {
            Draw(english ? en : jp, static_cast<int>(track), app.GlobalTrackSelected(track) != 0);
        };
        header(GlobalTimelineTrack::Camera, "camera", kJpCamera);
        header(GlobalTimelineTrack::Light, "light", kJpLight);
        header(GlobalTimelineTrack::SelfShadow, "s shadow", kJpShadow);
        header(GlobalTimelineTrack::Gravity, "gravity", kJpGravity);

        auto& slots = app.state.jointLineMap;
        std::fill(std::begin(slots), std::end(slots), -1);
        app.DisplayObjectListMatchCount() = 1;
        int row = 0;
        // Scroll position counts display orders. Slots sharing an order keep slot order.
        for (int order = 0; order < mdl::kAccessorySlotCount; ++order) {
            for (int slot = 0; slot < mdl::kAccessorySlotCount; ++slot) {
                const auto* accessory = app.AccessorySlot(slot);
                if (!accessory || accessory->order != order)
                    continue;
                if (order >= app.DisplayObjectListScrollPosition() &&
                    row < kTimelineHitGridStride) {
                    Draw(accessory->name, row + kTimelineFixedTracks, accessory->rowSelected != 0);
                    slots[row++] = slot;
                }
                ++app.DisplayObjectListMatchCount();
            }
        }
    }

    void MapCollapsedGroup(mdl::ModelRecord& model, int group, int row, const char* name) const {
        if (group == kDisplayGroup) {
            model.boneListSelLine = row;
            if (model.displayKeyframesPresent & 1)
                Draw(name, row, true);
        }
        bool selectedMorph = false;
        for (int i = 0; i < model.facialFrameCount; ++i) {
            const auto& face = model.displayFrames[i];
            if (face.groupIndex + 1 == group)
                model.morphTimelineRows[face.targetIndex] = -row;
            if (face.selected)
                selectedMorph = true;
        }
        if (group == kMorphGroup && selectedMorph)
            Draw(name, row, true);

        bool selectedBone = false;
        for (std::uint32_t i = 0; i < model.displayBoneCount; ++i) {
            const auto& bone = model.displayBones[i];
            if (bone.groupIndex != group)
                continue;
            model.boneTimelineRows[bone.targetIndex] = -row;
            if (model.boneSelection[bone.targetIndex])
                selectedBone = true;
        }
        if (selectedBone)
            Draw(name, row, true);
    }

    void DrawGroupHeader(mdl::ModelRecord& model, int group, int row) const {
        const auto& frame = model.displayGroups[group];
        if (group > kDisplayGroup) {
            const char* expand = english ? "+" : kJpPlus;
            const char* collapse = english ? "-" : kJpMinus;
            const int y = kFirstLabelY + row * kTimelineTrackRowHeight;
            DrawGlyph(&app, frame.flags ? collapse : expand, panel, 12, 1, y, 0, 0, 0, 1);
        }
        const char* name = english ? frame.nameEn : frame.name;
        Draw(name, row, false);
        model.boneListRowType[row] = static_cast<std::uint8_t>(group);
        if (!frame.flags)
            MapCollapsedGroup(model, group, row, name);
    }

    void DrawModelTracks(mdl::ModelRecord& model) const {
        const auto root = model.displayRootBone;
        const auto& bone = model.boneTable[root];
        Draw(english ? bone.nameEn : bone.name, 0, model.boneSelection[root] != 0);

        std::fill_n(model.boneTimelineRows, model.boneCount, 0);
        std::fill_n(model.morphTimelineRows, model.morphCount, 0);
        std::fill_n(model.boneListRowType, kTimelineHitGridStride, 0);
        std::fill_n(model.boneListRowRecord, kTimelineHitGridStride, -999);
        model.boneListSelLine = 0;
        model.boneListRowRecord[0] = root;
        model.boneListRows = 1;

        // Row zero is pinned. Offscreen entries still count toward the scroll extent.
        int row = 1;
        const auto visible = [&] {
            return model.boneListRows > model.boneListPos && row < kTimelineHitGridStride;
        };
        for (int group = 1; group < model.groupCount; ++group) {
            if (visible())
                DrawGroupHeader(model, group, row++);
            ++model.boneListRows;
            if (!model.displayGroups[group].flags)
                continue;
            if (group == kDisplayGroup) {
                model.boneListSelLine = row - 1;
            } else if (group == kMorphGroup && model.facialFrameCount) {
                for (int i = 0; i < model.facialFrameCount; ++i) {
                    const auto& face = model.displayFrames[i];
                    if (visible()) {
                        Draw(english ? face.nameEn : face.name, row, face.selected != 0, 15);
                        model.boneListRowRecord[row] = -1 - face.targetIndex;
                        model.morphTimelineRows[face.targetIndex] = row++;
                    }
                    ++model.boneListRows;
                }
            } else {
                for (std::uint32_t i = 0; i < model.displayBoneCount; ++i) {
                    const auto& entry = model.displayBones[i];
                    if (entry.groupIndex != group)
                        continue;
                    if (visible()) {
                        Draw(english ? entry.nameEn : entry.name, row,
                             model.boneSelection[entry.targetIndex] != 0, 15);
                        model.boneListRowRecord[row] = entry.targetIndex;
                        model.boneTimelineRows[entry.targetIndex] = row++;
                    }
                    ++model.boneListRows;
                }
            }
        }
    }
};

} // namespace

void RebuildTimelineTrackPanel(MMDApp* app) {
    const auto panel = app->PanelDC();
    HDC background = CreateCompatibleDC(nullptr);
    SelectObject(background, reinterpret_cast<HGDIOBJ>(app->state.bmpPanelSpare));
    BitBlt(panel, 0, 0, kLabelWidth, app->Renderer()->screenHeight, background, 0, 0, SRCCOPY);
    DeleteDC(background);

    app->ClearPanelRowFlags();
    const TimelineLabels labels{*app, panel, app->EnglishUI() != 0};
    if (app->CameraMode())
        labels.DrawGlobalTracks();
    else if (auto* model = app->SelectedModel())
        labels.DrawModelTracks(*model);
    PanelPaint(app);
}

} // namespace mikudancestudio
