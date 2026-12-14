#pragma once

#include <cstdlib>
#include <string_view>

namespace vpn3
{
inline constexpr float arcadeAspect = 4.0f / 3.0f;

inline float selectedAspect()
{
    static const float aspect = [] {
        if (std::getenv("VPN3_HIDDEN_PROBE"))
        {
            if (const char* test = std::getenv("VPN3_TEST_WIDESCREEN"))
                return std::string_view(test) == "14:9" ? 14.0f / 9.0f : 16.0f / 9.0f;
        }
        const char* value = std::getenv("VPN3_ASPECT_RATIO");
        return value && std::string_view(value) == "16:9" ? 16.0f / 9.0f : arcadeAspect;
    }();
    return aspect;
}
}
