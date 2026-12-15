#pragma once

#include <algorithm>
#include <cstddef>

namespace mikudancestudio {

inline constexpr int kTimelineHitGridStride = 200;
inline constexpr int kTimelineFrameColumnWidth = 13;
inline constexpr int kTimelineTrackRowHeight = 14;
inline constexpr int kTimelineFirstFrameX = 100;

inline constexpr int kTimelineFirstTrackY = 160;
inline constexpr int kTimelineFixedTracks = 4;
inline constexpr int kTimelineFirstAccessoryY =
    kTimelineFirstTrackY + kTimelineFixedTracks * kTimelineTrackRowHeight;
inline constexpr int kTimelinePanelLeft = 6;
inline constexpr int kTimelinePanelTop = 145;

// Zero means an empty model cell. The first key and collapsed groups have
// distinct hit values because no individual key index identifies a group.
inline constexpr int kTimelineRootHit = -10;
inline constexpr int kTimelineSelectedGroup = -1;
inline constexpr int kTimelineUnselectedGroup = -2;

inline constexpr std::size_t TimelineCell(int column, int track) {
    return static_cast<std::size_t>(column) * kTimelineHitGridStride + track;
}

// The hit maps are column-major. A captured mouse can leave the panel in any direction.
template <class Visit>
void VisitTimelineSelectionCells(int firstColumn, int lastColumn, int firstTrack, int lastTrack,
                                 Visit&& visit) {
    lastColumn = std::min(lastColumn, kTimelineHitGridStride);
    lastTrack = std::min(lastTrack, kTimelineHitGridStride);
    for (int column = std::max(0, firstColumn); column < lastColumn; ++column)
        for (int track = std::max(0, firstTrack); track < lastTrack; ++track)
            visit(TimelineCell(column, track), track);
}

} // namespace mikudancestudio
