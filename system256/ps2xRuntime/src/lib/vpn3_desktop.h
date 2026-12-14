#pragma once

#include "raylib.h"
#include "runtime/vpn3_aim.h"
#include <cmath>
#include <cstdlib>
#include <initializer_list>
#include <string_view>

namespace vpn3
{
    inline int setting(const char *name, int fallback, int minimum, int maximum)
    {
        const char *value = std::getenv(name);
        if (!value || !*value)
            return fallback;
        char *end = nullptr;
        const long parsed = std::strtol(value, &end, 10);
        return *end == '\0' && parsed >= minimum && parsed <= maximum ? static_cast<int>(parsed) : fallback;
    }

    inline int attenuation(int percent)
    {
        return percent == 0 ? -999 : static_cast<int>(std::lround(200.0 * std::log10(percent / 100.0)));
    }

    // Negative values encode mouse buttons. Positive values are raylib keys.
    inline bool bindingPressed(int binding)
    {
        return binding < 0 ? IsMouseButtonPressed(-binding - 1) : IsKeyPressed(binding);
    }

#ifdef PS2X_HAVE_KZGS
    struct CabinetPad
    {
        int index = -1;
        Point aim{0.5, 0.5};

        bool pressed(int button) const { return index >= 0 && IsGamepadButtonPressed(index, button); }
        bool down(int button) const { return index >= 0 && IsGamepadButtonDown(index, button); }

        Point stick(uint32_t ignoredButtons = 0) const
        {
            if (index < 0)
                return {};
            const auto aimButton = [&](int button) { return !(ignoredButtons & (1u << button)) && down(button); };
            const double x = static_cast<int>(aimButton(GAMEPAD_BUTTON_LEFT_FACE_RIGHT)) - aimButton(GAMEPAD_BUTTON_LEFT_FACE_LEFT);
            const double y = static_cast<int>(aimButton(GAMEPAD_BUTTON_LEFT_FACE_DOWN)) - aimButton(GAMEPAD_BUTTON_LEFT_FACE_UP);
            if (x != 0.0 || y != 0.0)
                return {x * 0.66, y * 0.66};
            const Point left{GetGamepadAxisMovement(index, GAMEPAD_AXIS_LEFT_X), GetGamepadAxisMovement(index, GAMEPAD_AXIS_LEFT_Y)};
            const Point right{GetGamepadAxisMovement(index, GAMEPAD_AXIS_RIGHT_X), GetGamepadAxisMovement(index, GAMEPAD_AXIS_RIGHT_Y)};
            return right.x * right.x + right.y * right.y > left.x * left.x + left.y * left.y ? right : left;
        }

        bool shoot() const { return pressed(GAMEPAD_BUTTON_RIGHT_TRIGGER_2) || pressed(GAMEPAD_BUTTON_RIGHT_FACE_DOWN); }
        bool reload() const { return pressed(GAMEPAD_BUTTON_LEFT_TRIGGER_2) || pressed(GAMEPAD_BUTTON_RIGHT_FACE_RIGHT); }
        bool coin() const { return pressed(GAMEPAD_BUTTON_MIDDLE_LEFT); }
        bool start() const { return pressed(GAMEPAD_BUTTON_MIDDLE_RIGHT); }
    };

    inline void refreshCabinetPads(std::array<CabinetPad, 2> &pads)
    {
        for (auto &pad : pads)
            if (pad.index >= 0 && !IsGamepadAvailable(pad.index))
                pad = {};
        for (int index = 0; index < 4; ++index)
        {
            if (!IsGamepadAvailable(index) || pads[0].index == index || pads[1].index == index)
                continue;
            auto vacant = std::find_if(pads.begin(), pads.end(), [](const auto &pad) { return pad.index < 0; });
            if (vacant == pads.end())
                break;
            vacant->index = index;
        }
    }
#endif

#if defined(PS2X_HAVE_KZGS) && defined(_WIN32)
    class DesktopSight
    {
    public:
        DesktopSight() = default;
        DesktopSight(const DesktopSight &) = delete;
        DesktopSight &operator=(const DesktopSight &) = delete;
        ~DesktopSight() { reset(); }

        bool install(std::string_view style)
        {
            if (style == "standard")
            {
                reset();
                return true;
            }
            if (style != "blue-circle" && style != "red-square")
                return false;
            if (cursor_ && style_ == style)
                return true;
            GLFWwindow *window = glfwGetCurrentContext();
            if (!window)
                return false;

            constexpr int size = 64;
            constexpr int center = size / 2;
            Image image = GenImageColor(size, size, BLANK);
            const Color tint = style == "blue-circle" ? Color{64, 190, 255, 255} : Color{255, 57, 91, 255};
            for (int thickness : {7, 5, 3})
            {
                const Color glow{tint.r, tint.g, tint.b, static_cast<unsigned char>(thickness == 7 ? 22 : thickness == 5 ? 41 : 78)};
                const int offset = thickness / 2;
                ImageDrawRectangle(&image, center - 21, center - offset, 43, thickness, glow);
                ImageDrawRectangle(&image, center - offset, center - 21, thickness, 43, glow);
                if (style == "blue-circle")
                {
                    ImageDrawCircleLines(&image, center, center, 18 - offset, glow);
                    ImageDrawCircleLines(&image, center, center, 18 + offset, glow);
                }
                else
                    ImageDrawRectangleLines(&image, {18, 18, 29, 29}, thickness, glow);
            }
            if (style == "blue-circle")
            {
                const Color blue = tint;
                ImageDrawCircleLines(&image, center, center, 18, blue);
                ImageDrawRectangle(&image, center - 18, center - 1, 37, 3, blue);
                ImageDrawRectangle(&image, center - 1, center - 18, 3, 37, blue);
                for (int direction : {-1, 1})
                {
                    ImageDrawTriangle(&image, {center + direction * 23.0f, center},
                                      {center + direction * 30.0f, center - 3.0f},
                                      {center + direction * 30.0f, center + 3.0f}, blue);
                    ImageDrawTriangle(&image, {center, center + direction * 23.0f},
                                      {center - 3.0f, center + direction * 30.0f},
                                      {center + 3.0f, center + direction * 30.0f}, blue);
                }
            }
            else
            {
                const Color red = tint;
                ImageDrawRectangleLines(&image, {18, 18, 29, 29}, 1, red);
                ImageDrawRectangle(&image, center - 20, center, 41, 1, red);
                ImageDrawRectangle(&image, center, center - 20, 1, 41, red);
            }
            ImageDrawCircle(&image, center, center, 2, Color{255, 247, 241, 252});
            GLFWimage pixels{size, size, static_cast<unsigned char *>(image.data)};
            GLFWcursor *next = glfwCreateCursor(&pixels, center, center);
            UnloadImage(image);
            if (!next)
                return false;
            reset();
            cursor_ = next;
            style_ = style;
            glfwSetCursor(window, cursor_);
            return true;
        }

        void reset()
        {
            if (cursor_)
            {
                glfwDestroyCursor(cursor_);
                cursor_ = nullptr;
                style_ = {};
            }
        }

        void restore() const
        {
            if (cursor_)
                glfwSetCursor(glfwGetCurrentContext(), cursor_);
        }

    private:
        GLFWcursor *cursor_ = nullptr;
        std::string_view style_;
    };
#endif
}
