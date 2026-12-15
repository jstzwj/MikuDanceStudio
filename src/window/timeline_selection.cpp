#include "timeline_selection.hpp"
#include "frame_key_selection.hpp"
#include "../model/selected_keys.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/timeline_selection_grid.hpp"

#include <cstdlib>

namespace mikudancestudio {

void ClearModelTimelineKeySelection(MMDApp& app) {
    if (auto* model = app.SelectedModel())
        mdl::ClearModelKeySelection(*model);
}

void StageModelTimelineRangeCell(MMDApp& app, std::int32_t type, std::int32_t column,
                                 std::int32_t row, bool shiftActive) {
    if (type == kTimelineSelectedGroup) {
        if (shiftActive) {
            app.SetTimelineRangeCell(column, row);
            app.TimelineRangeApplyEnabled() = 1;
        } else {
            app.DraggingTimelineKeys() = 1;
        }
    } else if (type == kTimelineUnselectedGroup) {
        app.SetTimelineRangeCell(column, row);
        if (!shiftActive)
            ClearModelTimelineKeySelection(app);
    }
}

namespace {
using Band = TimelineSelectionBand;

template <class Slots, class MakeRecord>
std::vector<TimelineSelectionRecord> DragRecords(const Slots& slots, MakeRecord makeRecord) {
    std::vector<TimelineSelectionRecord> records;
    records.reserve(slots.size());
    for (const auto& slot : slots)
        records.push_back(makeRecord(slot));
    // Match the CRT's permutation of equal frames across tracks.
    if (records.size() > 1) {
        std::qsort(records.data(), records.size(), sizeof(TimelineSelectionRecord),
                   [](const void* a, const void* b) {
                       const auto left =
                           static_cast<const TimelineSelectionRecord*>(a)->originalFrame;
                       const auto right =
                           static_cast<const TimelineSelectionRecord*>(b)->originalFrame;
                       return (left > right) - (left < right);
                   });
    }
    return records;
}

template <class Key>
void FillSelectionRecords(MMDApp& app, const Key* keys, Band band, const mdl::KeySlots& slots) {
    app.TimelineSelectionRecords(band) = DragRecords(slots, [keys](auto slot) {
        return TimelineSelectionRecord{static_cast<int>(slot), 0, 0,
                                       static_cast<int>(keys[slot].frame)};
    });
}
} // namespace

void CollectModelTimelineSelection(MMDApp& app, const mdl::ModelKeySelection& selection) {
    const auto& model = *app.SelectedModel();
    FillSelectionRecords(app, model.boneKeys, Band::ModelBone, selection.bones);
    FillSelectionRecords(app, model.morphKeys, Band::ModelMorph, selection.morphs);
    FillSelectionRecords(app, model.displayKeys, Band::ModelDisplay, selection.displays);
}

void ClearGlobalTimelineKeySelection(MMDApp& app) {
    editor::ClearGlobalKeySelection(app);
}

void CollectGlobalTimelineSelection(MMDApp& app) {
    const editor::GlobalKeySelection selection(app);
    FillSelectionRecords(app, app.CameraKeys(), Band::Camera, selection.cameras);
    FillSelectionRecords(app, app.LightKeys(), Band::Light, selection.lights);
    FillSelectionRecords(app, app.ShadowKeys(), Band::SelfShadow, selection.shadows);
    FillSelectionRecords(app, app.GravityKeys(), Band::Gravity, selection.gravity);

    app.TimelineSelectionRecords(Band::Accessory) =
        DragRecords(selection.accessories, [&](const auto& slot) {
            const auto& key = app.AccessoryKeys(slot.accessory)[slot.index];
            return TimelineSelectionRecord{0, static_cast<int>(slot.index), slot.accessory,
                                           static_cast<int>(key.frame)};
        });
}

} // namespace mikudancestudio
