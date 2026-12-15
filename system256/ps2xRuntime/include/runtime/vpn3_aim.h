#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace vpn3 {
struct Point {
    double x, y;
};

struct Viewport {
    double x, y, width, height;
};

struct Aim {
    Point cursor;                 // The point to draw, in framebuffer pixels.
    Point normalized;             // Top-left origin, relative to the drawn game image.
    std::uint16_t camera_x, camera_y; // JVS camera sample, with Y increasing upward.
    bool on_screen;
};

inline constexpr std::uint16_t offscreen_camera = 0xffff;

class MouseTrigger {
public:
    void update(std::uint64_t frame, Aim aim, bool left_pressed, bool right_pressed, bool focused) {
        if (!focused) {
            *this = {};
            return;
        }

        reload_pending_ |= right_pressed;
        if (reload_pending_) {
            // Let the cabinet see the trigger released before a queued reload.
            if (trigger_until_ != 0 && frame < trigger_until_ + 2)
                return;
            aim.on_screen = false;
            aim.camera_x = aim.camera_y = offscreen_camera;
            reload_pending_ = false;
        } else if (!left_pressed || active(frame)) {
            return;
        }

        shot_ = aim;
        trigger_until_ = frame + 6;
    }

    bool active(std::uint64_t frame) const { return frame < trigger_until_; }
    const Aim &shot() const { return shot_; }

private:
    Aim shot_{};
    std::uint64_t trigger_until_ = 0;
    bool reload_pending_ = false;
};

using GunCalibration = std::array<Point, 9>;

inline std::uint16_t camera_code(double value) {
    const auto code = static_cast<std::uint16_t>(std::clamp(value, 1.0, 65534.0));
    return code == 0x7fff ? 0x7ffe : code;
}

inline Aim apply_calibration(Aim aim, const GunCalibration &points) {
    if (!aim.on_screen) {
        return aim;
    }

    // The guest calibration uses points at screen center and ±230 by ±140.
    // Its position is the inverse bilinear map of each of these four cells.
    constexpr std::size_t grid[3][3] = {{1, 5, 2}, {8, 0, 6}, {4, 7, 3}};
    const double screen_x = (aim.normalized.x - 0.5) * 640.0;
    const double screen_y = (aim.normalized.y - 0.5) * 448.0;
    const std::size_t column = screen_x < 0.0 ? 0u : 1u;
    const std::size_t row = screen_y < 0.0 ? 0u : 1u;
    const double x = screen_x / 230.0 + (column == 0u ? 1.0 : 0.0);
    const double y = screen_y / 140.0 + (row == 0u ? 1.0 : 0.0);
    const Point top_left = points[grid[row][column]];
    const Point top_right = points[grid[row][column + 1]];
    const Point bottom_left = points[grid[row + 1][column]];
    const Point bottom_right = points[grid[row + 1][column + 1]];
    aim.camera_x = camera_code(std::lerp(std::lerp(top_left.x, top_right.x, x),
                                         std::lerp(bottom_left.x, bottom_right.x, x), y));
    aim.camera_y = camera_code(std::lerp(std::lerp(top_left.y, top_right.y, x),
                                         std::lerp(bottom_left.y, bottom_right.y, x), y));
    return aim;
}

inline Viewport fit_arcade_image(double width, double height) {
    constexpr double aspect = 4.0 / 3.0;
    const double image_width = std::min(width, height * aspect);
    const double image_height = image_width / aspect;
    return {(width - image_width) / 2.0, (height - image_height) / 2.0,
            image_width, image_height};
}

// Let sticks and gyro reach both horizontal view-switch edges in wide mode.
inline double clamp_pad_x(double x, bool wide) {
    return wide ? std::clamp(x, 0., 1.) : std::clamp(x, .045, .955);
}

inline Point move_pad_aim(Point position, Point stick, double seconds, bool wide = false) {
    const double length = std::hypot(stick.x, stick.y);
    if (length <= 0.19)
        return position;
    const double speed = (std::min(length, 1.0) - 0.19) / 0.81;
    const double movement = speed * speed * std::clamp(seconds, 0.0, 0.05) * 1.8 / length;
    return {clamp_pad_x(position.x + stick.x * movement * (wide ? 0.5625 : 0.75), wide),
            std::clamp(position.y + stick.y * movement, 0.045, 0.955)};
}

// Sensor deltas are integrated by timestamp in tc4link. Never apply the
// analog stick dead zone or the render frame duration to them a second time.
inline Point gyro_aim(Point p, double dx, double dy, bool reset, bool wide) {
    if(reset)return {.5,.5};
    return {clamp_pad_x(p.x+dx*(wide?9./16.:3./4.),wide),
            std::clamp(p.y+dy,.045,.955)};
}

inline Aim sample_aim(Point logical_mouse, Point framebuffer_per_logical_pixel,
                      Viewport view, double reload_inset = 0.01, Point curvature = {}, Point shot_offset = {}) {
    const Point cursor{logical_mouse.x * framebuffer_per_logical_pixel.x,
                       logical_mouse.y * framebuffer_per_logical_pixel.y};
    if (view.width <= 0.0 || view.height <= 0.0 ||
        !std::isfinite(cursor.x) || !std::isfinite(cursor.y)) {
        return {cursor, {}, offscreen_camera, offscreen_camera, false};
    }

    Point aim{(cursor.x - view.x) / view.width, (cursor.y - view.y) / view.height};
    if (aim.x < reload_inset || aim.x > 1.0 - reload_inset ||
        aim.y < reload_inset || aim.y > 1.0 - reload_inset) {
        return {cursor, aim, offscreen_camera, offscreen_camera, false};
    }
    if (curvature.x != 0.0 || curvature.y != 0.0) {
        const Point glass{aim.x * 2.0 - 1.0, aim.y * 2.0 - 1.0};
        const Point warped{glass.x * (1.0 + curvature.x * glass.y * glass.y),
                           glass.y * (1.0 + curvature.y * glass.x * glass.x)};
        aim = {warped.x * 0.5 + 0.5, warped.y * 0.5 + 0.5};
        if (aim.x < reload_inset || aim.x > 1.0 - reload_inset ||
            aim.y < reload_inset || aim.y > 1.0 - reload_inset) {
            return {cursor, aim, offscreen_camera, offscreen_camera, false};
        }
    }

    // Apply the trim only after the pointer has passed the off-screen reload check.
    // Offsets are measured in pixels at the original 640 x 448 resolution.
    aim.x = std::clamp(aim.x + shot_offset.x / 640.0, reload_inset, 1.0 - reload_inset);
    aim.y = std::clamp(aim.y + shot_offset.y / 448.0, reload_inset, 1.0 - reload_inset);

    // Match the camera-space convention used by the PCSX2x6 Vampire Night driver.
    constexpr double visible_x = 230.0 / 320.0;
    constexpr double visible_y = 140.0 / 224.0;
    return {cursor, aim, camera_code((0.5 + (aim.x - 0.5) * visible_x) * 65535.0),
            camera_code((0.5 + (0.5 - aim.y) * visible_y) * 65535.0), true};
}
}
