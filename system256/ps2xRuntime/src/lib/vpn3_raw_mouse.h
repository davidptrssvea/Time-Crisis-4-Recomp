#pragma once

#include "runtime/vpn3_aim.h"
#include <array>
#include <memory>
#include <unordered_set>

namespace vpn3
{
    void waitForCabinetInput();

    inline int rawDesktopCoordinate(int value, int origin, int extent)
    {
        return origin + static_cast<int>((static_cast<int64_t>(std::clamp(value, 0, 65535)) *
                                          std::max(0, extent - 1) + 32767) / 65535);
    }

    inline int rawRelativeCoordinate(int origin, int displacement, int extent)
    {
        return static_cast<int>(std::clamp(static_cast<int64_t>(origin) + displacement,
                                           int64_t{0}, static_cast<int64_t>(std::max(0, extent - 1))));
    }

    class LightGunSeats
    {
    public:
        struct Assignment { int seat; bool joined; };

        Assignment route(uintptr_t device, bool absolute, bool trigger)
        {
            if (!device)
                return {-1, false};
            if (absolute)
                absoluteDevices_.insert(device);
            for (int seat = 0; seat < 2; ++seat)
                if (seats_[seat] == device)
                    return {seat, false};
            const int seat = waitingFor() - 1;
            if (!trigger || seat < 0 || !absoluteDevices_.contains(device))
                return {-1, false};
            seats_[seat] = device;
            return {seat, true};
        }

        int waitingFor() const { return !seats_[0] ? 1 : !seats_[1] ? 2 : 0; }

        int remove(uintptr_t device)
        {
            absoluteDevices_.erase(device);
            for (int seat = 0; seat < 2; ++seat)
                if (device && seats_[seat] == device)
                {
                    seats_[seat] = 0;
                    return seat;
                }
            return -1;
        }

    private:
        std::array<uintptr_t, 2> seats_{};
        std::unordered_set<uintptr_t> absoluteDevices_;
    };

    class RawMouse
    {
    public:
        RawMouse();
        ~RawMouse();
        bool attach(void *window);
        void setTwoGuns(bool enabled);
        int waitingForGun() const;
        bool hasPosition(int seat = 0) const;
        Point position(Point fallback, double width, double height, int seat = 0) const;
        uint32_t takePresses(int seat = 0) const;

    private:
        struct State;
        std::unique_ptr<State> state_;
    };
}
