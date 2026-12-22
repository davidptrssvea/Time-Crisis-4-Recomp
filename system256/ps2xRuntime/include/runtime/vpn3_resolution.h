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

    inline constexpr std::array<Resolution, 7> resolutions{{
        {"original", "Original", 640, 448, 1},
        {"720p", "720p", 1280, 720, 2},
        {"1080p", "1080p", 1920, 1080, 3},
        {"4k", "4K", 3840, 2160, 5},
        // Window dimensions stay 16:9. The 6x raster is 3840 x 2688.
        {"6x", "6x (3840 x 2688)", 3840, 2160, 6},
        {"uw1080", "2560x1080", 2560, 1080, 4},
        {"uw1440", "3440x1440", 3440, 1440, 5},
    }};

    // A shared 4K monitor gives each cabinet only 1920 horizontal pixels.
    // Keep the swap chain at desktop size and the saved solo profile intact.
    inline int rasterForSession(const Resolution &profile)
    {
        const auto *split = std::getenv("TC4_SPLIT_SCREEN");
        if (split && std::getenv("TC4_LINK_LOCAL") && profile.rasterScale == 5 &&
            (std::string_view(split) == "fit" || std::string_view(split) == "fill") &&
            !std::getenv("TC4_FULL_RASTER"))
            return 3;
        return profile.rasterScale;
    }

    inline int sharpness()
    {
        const char *value = std::getenv("VPN3_SHARPNESS");
        if (!value || !*value) return 0;
        char *end = nullptr;
        const long amount = std::strtol(value, &end, 10);
        return *end == '\0' && amount >= 0 && amount <= 100 ? static_cast<int>(amount) : 0;
    }

    inline const Resolution &selectedResolution()
    {
        if (const char *id = std::getenv("VPN3_RESOLUTION"))
            for (const Resolution &resolution : resolutions)
                if (resolution.id == id)
                    return resolution;
        return resolutions.front();
    }
}
