#pragma once

#include <atomic>
#include <array>
#include <cstdlib>
#include <string_view>

namespace vpn3
{
    struct CrtProfile
    {
        std::string_view id;
        const char* label;
        int warpX, warpY;
        int glow, bleed, scanlines, mask, vignette;
    };

    inline constexpr std::array<CrtProfile, 4> crtProfiles{{
        {"off", "Off", 0, 0, 0, 0, 0, 0, 0},
        {"arcade", "Arcade CRT", 26, 38, 100, 100, 100, 100, 100},
        {"soft", "Soft CRT", 16, 24, 130, 170, 53, 38, 63},
        {"sharp", "Sharp CRT", 0, 0, 32, 18, 110, 117, 44},
    }};

    inline std::atomic<int>& arcadeCrtSetting()
    {
        static std::atomic<int> selected{[] {
            const char *profile = std::getenv("VPN3_CRT");
            if (profile)
                for (int i = 1; i < static_cast<int>(crtProfiles.size()); ++i)
                    if (crtProfiles[i].id == profile)
                        return i;
            return 0;
        }()};
        return selected;
    }

    inline bool arcadeCrtEnabled()
    {
        return arcadeCrtSetting().load(std::memory_order_relaxed) != 0;
    }
}
