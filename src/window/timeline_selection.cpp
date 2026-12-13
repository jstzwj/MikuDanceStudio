#include "timeline_selection.hpp"
#include "frame_key_selection.hpp"
#include "../model/selected_keys.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include <cstdlib>

namespace mikudancestudio {

void ClearModelTimelineKeySelection(MMDApp& app) {
    if (auto* model = app.SelectedModel())
        mdl::ClearModelKeySelection(*model);
}

void StageModelTimelineRangeCell(MMDApp& app, std::int32_t type, std::int32_t column,
                                 std::int32_t row, bool shiftActive) {
    if (type == -1) { // loc_4483B8 / loc_448AB8
        if (shiftActive) {
            app.SetTimelineRangeCell(column, row);
            app.TimelineRangeApplyEnabled() = 1;
        } else {
            app.TimelineSelectionChanged() = 1;
        }
    } else { // type == -2, loc_4483F1/0x448AF1
        app.SetTimelineRangeCell(column, row);
        if (!shiftActive)
            ClearModelTimelineKeySelection(app);
    }
}

// Sort by signed frame, preserving the ordering used for equal-frame drag records.
int CompareFunction(const void* a, const void* b) {
    const std::int32_t keyA = static_cast<const TimelineSelectionRecord*>(a)->words[3];
    const std::int32_t keyB = static_cast<const TimelineSelectionRecord*>(b)->words[3];
    if (keyA >= keyB)
        return keyA > keyB;
    return -1;
}

namespace {
TimelineSelectionRecord* AllocateRecords(MMDApp& app, TimelineSelectionBand band) {
    const auto count = static_cast<std::size_t>(app.TimelineSelectionCount(band));
    auto* records = static_cast<TimelineSelectionRecord*>(
        ::operator new(count * sizeof(TimelineSelectionRecord)));
    app.TimelineSelectionRecords(band) = records;
    return records;
}

void SortRecords(MMDApp& app, TimelineSelectionBand band) {
    std::qsort(app.TimelineSelectionRecords(band),
               static_cast<std::size_t>(app.TimelineSelectionCount(band)),
               sizeof(TimelineSelectionRecord), CompareFunction);
}

template <class Key>
void FillSelectionRecords(MMDApp& app, const Key* keys, TimelineSelectionBand band,
                          const mdl::KeySlots& slots) {
    app.TimelineSelectionCount(band) = static_cast<std::int32_t>(slots.size());
    if (slots.empty())
        return;
    auto* out = AllocateRecords(app, band);
    for (auto slot : slots) {
        out->words[0] = static_cast<std::int32_t>(slot);
        out->words[3] = static_cast<std::int32_t>(keys[slot].frame);
        ++out;
    }
    SortRecords(app, band);
}
} // namespace

void CollectModelTimelineSelection(MMDApp& app, const mdl::ModelKeySelection& selection) {
    const auto& model = *app.SelectedModel();
    FillSelectionRecords(app, model.boneKeys, TimelineSelectionBand::ModelBone, selection.bones);
    FillSelectionRecords(app, model.morphKeys, TimelineSelectionBand::ModelMorph, selection.morphs);
    FillSelectionRecords(app, model.displayKeys, TimelineSelectionBand::ModelDisplay,
                         selection.displays);
}

void ClearGlobalTimelineKeySelection(MMDApp& app) {
    editor::ClearGlobalKeySelection(app);
}

void CollectGlobalTimelineSelection(MMDApp& app) {
    using Band = TimelineSelectionBand;
    const editor::GlobalKeySelection selection(app);
    FillSelectionRecords(app, app.CameraKeys(), Band::Camera, selection.cameras);
    FillSelectionRecords(app, app.LightKeys(), Band::Light, selection.lights);
    FillSelectionRecords(app, app.ShadowKeys(), Band::SelfShadow, selection.shadows);
    FillSelectionRecords(app, app.GravityKeys(), Band::Gravity, selection.gravity);

    const auto& accessories = selection.accessories;
    app.TimelineSelectionCount(Band::Accessory) = static_cast<std::int32_t>(accessories.size());
    if (accessories.empty())
        return;
    auto* out = AllocateRecords(app, Band::Accessory);
    for (const auto& slot : accessories) {
        const auto& key = app.AccessoryKeys(slot.accessory)[slot.index];
        out->words[1] = static_cast<std::int32_t>(slot.index);
        out->words[2] = slot.accessory;
        out->words[3] = static_cast<std::int32_t>(key.frame);
        ++out;
    }
    SortRecords(app, Band::Accessory);
}

} // namespace mikudancestudio
