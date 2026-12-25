#pragma once

#include <utility>

namespace mikudancestudio {

class MMDApp;

template <class T> void ReleaseResource(T*& resource) {
    if (auto* owned = std::exchange(resource, nullptr))
        owned->Release();
}

void ReleaseDeviceSurfaces(MMDApp& app);
bool WaitForDeviceReset(MMDApp& app);
bool ResumeRendering(MMDApp& app);

} // namespace mikudancestudio
