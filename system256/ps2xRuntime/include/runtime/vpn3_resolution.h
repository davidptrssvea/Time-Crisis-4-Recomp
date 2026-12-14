#pragma once

#include <array>
#include <cstdlib>
#include <string_view>

namespace vpn3
{
    struct Resolution
    {
        std::string_view id;
        const char *label;
        int width;
        int height;
        int rasterScale;
    };

    inline constexpr std::array<Resolution, 4> resolutions{{
        {"original", "Original", 640, 448, 1},
        {"720p", "720p", 1280, 720, 2},
        {"1080p", "1080p", 1920, 1080, 3},
        {"4k", "4K", 3840, 2160, 5},
    }};

    inline const Resolution &selectedResolution()
    {
        if (const char *id = std::getenv("VPN3_RESOLUTION"))
            for (const Resolution &resolution : resolutions)
                if (resolution.id == id)
                    return resolution;
        return resolutions.front();
    }
}
