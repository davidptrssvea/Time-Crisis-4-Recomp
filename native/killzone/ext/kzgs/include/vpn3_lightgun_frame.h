#pragma once

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <string_view>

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
        return percent == 50 || percent == 100 || percent == 150 ? percent : 0;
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

enum class SplitScreen { Off, Fit, Fill };

inline SplitScreen splitScreen()
{
    static const auto mode = [] {
        const auto* value = std::getenv("TC4_SPLIT_SCREEN");
        if (!value || !std::getenv("TC4_LINK_LOCAL")) return SplitScreen::Off;
        const std::string_view choice(value);
        return choice == "fit" ? SplitScreen::Fit : choice == "fill" ? SplitScreen::Fill : SplitScreen::Off;
    }();
    return mode;
}

// One geometry for presentation, input sampling and the diagnostic grid.
// Absolute devices report inclusive endpoints. Keep both inside the last pixel.
inline double framePoint(double origin, double extent, double value)
{
    return origin + std::clamp(value * extent, 0., std::max(0., extent - 1.));
}

inline LightgunFrame lightgunFrame(int width, int height, int strength,
    int ratioWidth = lightgunAspectWidth().load(std::memory_order_relaxed))
{
    const auto split = splitScreen();
    const bool ultra=ratioWidth==64 || ratioWidth==43;
    if ((!strength && !ultra && split == SplitScreen::Off) || width < 32 || height < 32)
        return {};
    const int unit = std::min(width, height);
    const int black = strength ? std::max(1, (unit * (strength == 50 ? 1 : 3) + 50) / 100) : 0;
    const int white = strength ? std::max(1, (unit * strength * 2 + 5000) / 10000) : 0;
    const int padding = black + white;
    if (split == SplitScreen::Fill)
        return {black, white, padding, padding, width - 2 * padding, height - 2 * padding};
    if (ultra) {
        const double ratio=ratioWidth==64 ? 64./27. : 43./18.;
        const int w=std::min(width-2*padding,int((height-2*padding)*ratio+.5));
        const int h=int(w/ratio+.5);
        return {black,white,(width-w)/2,(height-h)/2,w,h};
    }
    const int ratioHeight = ratioWidth == 4 ? 3 : 9;
    const int scale = std::min((width - 2 * padding) / ratioWidth, (height - 2 * padding) / ratioHeight);
    const int imageWidth = ratioWidth * scale;
    const int imageHeight = ratioHeight * scale;
    return {black, white, (width - imageWidth) / 2, (height - imageHeight) / 2, imageWidth, imageHeight};
}
}
