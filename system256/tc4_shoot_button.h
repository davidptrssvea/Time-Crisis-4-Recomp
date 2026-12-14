#pragma once
#include <cstdint>

namespace tc4
{
    // A cabinet reads a switch level. Keep the existing six-tick window for
    // short taps between polls, then follow a held button until its release.
    class ShootButton
    {
        std::uint64_t tapUntil = 0;
        bool tracking = false;

    public:
        bool update(std::uint64_t tick, bool pressed, bool down)
        {
            if (pressed)
            {
                tracking = true;
                tapUntil = tick + 6;
            }
            if (!down)
                tracking = false;
            return tracking || tick < tapUntil;
        }
    };
}
