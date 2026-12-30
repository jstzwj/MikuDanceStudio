#pragma once

#include <utility>

namespace mikudancestudio {

class MMDApp;

template <class T> void ReleaseResource(T*& resource) {
    if (auto* owned = std::exchange(resource, nullptr))
        owned->Release();
}

// A reset invalidates the two copying surfaces. The recording graph can still
// be reading the CPU buffer until the last submitted frame has drained.
void ReleaseRecordingBuffers(MMDApp& app);
void ReleaseDeviceSurfaces(MMDApp& app);
bool WaitForDeviceReset(MMDApp& app);
bool ResumeRendering(MMDApp& app);

} // namespace mikudancestudio
