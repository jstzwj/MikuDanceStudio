#pragma once

#include <Windows.h>
#include <cstdint>

#include "mikudancestudio/mmd_app.hpp"

namespace mikudancestudio {

// A queued export can open the next preview before an editor frame is drawn.
inline bool DispatchPendingMessage(MSG& message) {
    if (!PeekMessageA(&message, nullptr, 0, 0, PM_REMOVE))
        return false;
    TranslateMessage(&message);
    DispatchMessageA(&message);
    return true;
}

class FrameClock {
public:
    explicit FrameClock(DWORD tick) : previous_(tick) {}

    template<class Wait>
    void advance(MMDApp& app, DWORD now, Wait wait) {
        const auto elapsed = static_cast<std::int64_t>(now) - static_cast<std::int64_t>(previous_);
        app.DeltaTime() = static_cast<float>(elapsed) * 0.001f;
        const float delay = 1.0f / app.FpsLimit() - app.DeltaTime();
        previous_ = now;
        if (!app.RecordingWindow() && delay > 0.0f) {
            // Sleep takes whole milliseconds. The simulation advances by the
            // requested interval, without sampling the clock again on wakeup.
            wait(static_cast<DWORD>(static_cast<std::int64_t>(delay * 1000.0f)));
            previous_ += static_cast<std::int64_t>(delay / 0.001f);
            app.DeltaTime() += delay;
        }
        app.TimeNowLow() = static_cast<std::uint32_t>(previous_);
        app.TimeNowHigh() = static_cast<std::uint32_t>(previous_ >> 32);
    }

private:
    std::uint64_t previous_;
};

} // namespace mikudancestudio
