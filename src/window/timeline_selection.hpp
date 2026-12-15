#pragma once

#include <cstdint>

namespace mikudancestudio {
class MMDApp;
namespace mdl {
struct ModelKeySelection;
}

void BeginTimelineDrag(MMDApp& app);
void UpdateTimelineDrag(MMDApp& app);
void EndTimelineDrag(MMDApp& app);

void ClearGlobalTimelineKeySelection(MMDApp& app);
void ClearModelTimelineKeySelection(MMDApp& app);

// A collapsed track stages a single cell for the next panel redraw.
void StageModelTimelineRangeCell(MMDApp& app, std::int32_t hit, std::int32_t column,
                                 std::int32_t row, bool shiftActive);

void CollectGlobalTimelineSelection(MMDApp& app);
void CollectModelTimelineSelection(MMDApp& app, const mdl::ModelKeySelection& selection);
}
