#pragma once

#include <algorithm>
#include <atomic>
#include <cstdlib>

namespace vpn3
{
struct LightgunFrame
{
    int black, white;
    int x, y, width, height;
};

inline std::atomic<int>& lightgunBorderSetting()
{
    static std::atomic<int> strength{[] {
        const char* value = std::getenv("VPN3_SINDEN_BORDER");
        if (!value)
            return 0;
        const int percent = std::atoi(value);
        return percent == 100 || percent == 150 ? percent : 0;
    }()};
    return strength;
}

inline int lightgunBorderStrength()
{
    return lightgunBorderSetting().load(std::memory_order_relaxed);
}

inline std::atomic<int>& lightgunAspectWidth()
{
    static std::atomic<int> width{4};
    return width;
}

inline LightgunFrame lightgunFrame(int width, int height, int strength)
{
    if (!strength || width < 32 || height < 32)
        return {};
    const int unit = std::min(width, height);
    const int black = std::max(1, (unit * 3 + 50) / 100);
    const int white = std::max(1, (unit * strength * 2 + 5000) / 10000);
    const int padding = black + white;
    const int ratioWidth = lightgunAspectWidth().load(std::memory_order_relaxed);
    const int ratioHeight = ratioWidth == 4 ? 3 : 9;
    const int scale = std::min((width - 2 * padding) / ratioWidth, (height - 2 * padding) / ratioHeight);
    const int imageWidth = ratioWidth * scale;
    const int imageHeight = ratioHeight * scale;
    return {black, white, (width - imageWidth) / 2, (height - imageHeight) / 2, imageWidth, imageHeight};
}
}
