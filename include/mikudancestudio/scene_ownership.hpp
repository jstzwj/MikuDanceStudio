// ===========================================================================
// MikuDanceStudio - ownership of scene-resident heap allocations
// ===========================================================================
#pragma once

#include "mikudancestudio/global_key_layout.hpp"
#include <cstring>
#include <new>

namespace mikudancestudio {

class MMDApp;

template <typename Key> Key* NewZeroedTrack() {
    constexpr std::size_t bytes = mdl::kTimelineKeyCapacity * sizeof(Key);
    auto* keys = static_cast<Key*>(::operator new(bytes));
    std::memset(keys, 0, bytes);
    return keys;
}

void ResetCameraAttachment(MMDApp& app);
void CloseSceneVideo(MMDApp& app);
void ClearVideoBackground(MMDApp& app);
void ClearSceneMedia(MMDApp& app);

// Preserve the reference executable's release order.  These are raw,
// zero-initialized blocks allocated with operator new and released with operator delete.
void AllocateGlobalTimelineTracks(MMDApp& app);
void AllocateAccessoryTracks(MMDApp& app);
void ReleaseSceneModels(MMDApp& app);
void ReleaseGlobalTimelineTracks(MMDApp& app);
void ReleaseAccessoriesAndTracks(MMDApp& app);

} // namespace mikudancestudio
