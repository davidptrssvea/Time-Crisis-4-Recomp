#include "vpn3_raw_mouse.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <commctrl.h>
#include <iterator>
#include <unordered_map>
#include <utility>

#pragma comment(lib, "comctl32.lib")

namespace vpn3
{
    void waitForCabinetInput()
    {
        // Wake on new input; the timeout also services polled controllers.
        // Do not repeatedly wake on a message already inspected by GLFW.
        if (MsgWaitForMultipleObjectsEx(0, nullptr, 2, QS_INPUT, 0) == WAIT_FAILED)
            Sleep(2);
    }

    struct RawMouse::State
    {
        HWND window = nullptr;
        HANDLE absoluteDevice = nullptr;
        struct Track
        {
            POINT cursor{};
            bool positioned = false;
            uint32_t presses = 0;
        };
        std::array<Track, 2> tracks{};
        bool twoGuns = false;
        LightGunSeats seats;
        std::unordered_map<HANDLE, POINT> unpairedPositions;

        static constexpr UINT_PTR subclassId = 1u;

        bool absolutePosition(const RAWMOUSE &mouse, POINT &cursor) const
        {
            const bool allScreens = (mouse.usFlags & MOUSE_VIRTUAL_DESKTOP) != 0;
            cursor = {rawDesktopCoordinate(mouse.lLastX, allScreens ? GetSystemMetrics(SM_XVIRTUALSCREEN) : 0,
                                           GetSystemMetrics(allScreens ? SM_CXVIRTUALSCREEN : SM_CXSCREEN)),
                      rawDesktopCoordinate(mouse.lLastY, allScreens ? GetSystemMetrics(SM_YVIRTUALSCREEN) : 0,
                                           GetSystemMetrics(allScreens ? SM_CYVIRTUALSCREEN : SM_CYSCREEN))};
            return ScreenToClient(window, &cursor) != FALSE;
        }

        void read(HRAWINPUT packet)
        {
            RAWINPUT input{};
            UINT bytes = sizeof(input);
            if (GetRawInputData(packet, RID_INPUT, &input, &bytes, sizeof(RAWINPUTHEADER)) == UINT(-1) ||
                input.header.dwType != RIM_TYPEMOUSE)
                return;

            const auto &mouse = input.data.mouse;
            const bool absolute = (mouse.usFlags & MOUSE_MOVE_ABSOLUTE) != 0;
            LightGunSeats::Assignment assignment{0, false};
            if (twoGuns)
            {
                assignment = seats.route(reinterpret_cast<uintptr_t>(input.header.hDevice), absolute,
                                         (mouse.usButtonFlags & RI_MOUSE_LEFT_BUTTON_DOWN) != 0);
                if (assignment.seat < 0)
                {
                    POINT cursor{};
                    if (seats.waitingFor() && absolute && input.header.hDevice && absolutePosition(mouse, cursor))
                        unpairedPositions[input.header.hDevice] = cursor;
                    return;
                }
            }
            else
            {
                if (absolute)
                    absoluteDevice = input.header.hDevice;
                if (absoluteDevice && input.header.hDevice != absoluteDevice)
                    return;
            }
            auto &[cursor, positioned, presses] = tracks[assignment.seat];

            if (absolute)
                positioned = absolutePosition(mouse, cursor);
            else if (!twoGuns)
            {
                const bool wasPositioned = positioned;
                if (!positioned)
                {
                    POINT start{};
                    positioned = GetCursorPos(&start) && ScreenToClient(window, &start);
                    cursor = start;
                }
                RECT bounds{};
                if (wasPositioned && GetClientRect(window, &bounds) && bounds.right > 0 && bounds.bottom > 0)
                {
                    cursor.x = rawRelativeCoordinate(cursor.x, mouse.lLastX, bounds.right);
                    cursor.y = rawRelativeCoordinate(cursor.y, mouse.lLastY, bounds.bottom);
                }
            }

            if (assignment.joined)
            {
                if (auto latest = unpairedPositions.extract(input.header.hDevice); !positioned && !latest.empty())
                {
                    cursor = latest.mapped();
                    positioned = true;
                }
                return;
            }
            const USHORT down[] = {RI_MOUSE_LEFT_BUTTON_DOWN, RI_MOUSE_RIGHT_BUTTON_DOWN,
                                   RI_MOUSE_MIDDLE_BUTTON_DOWN, RI_MOUSE_BUTTON_4_DOWN, RI_MOUSE_BUTTON_5_DOWN};
            for (unsigned index = 0; index < std::size(down); ++index)
                if ((mouse.usButtonFlags & down[index]) != 0)
                    presses |= 1u << index;
        }

        static LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam,
                                            UINT_PTR id, DWORD_PTR user)
        {
            auto &state = *reinterpret_cast<State *>(user);
            if (message == WM_INPUT && GET_RAWINPUT_CODE_WPARAM(wparam) == RIM_INPUT)
                state.read(reinterpret_cast<HRAWINPUT>(lparam));
            if (message == WM_KILLFOCUS)
            {
                state.absoluteDevice = nullptr;
                state.tracks = {};
                state.unpairedPositions.clear();
            }
            if (message == WM_INPUT_DEVICE_CHANGE && wparam == GIDC_REMOVAL)
            {
                if (reinterpret_cast<HANDLE>(lparam) == state.absoluteDevice)
                {
                    state.absoluteDevice = nullptr;
                    state.tracks[0] = {};
                }
                const int seat = state.seats.remove(static_cast<uintptr_t>(lparam));
                state.unpairedPositions.erase(reinterpret_cast<HANDLE>(lparam));
                if (seat >= 0)
                    state.tracks[seat] = {};
            }
            if (message == WM_NCDESTROY)
                RemoveWindowSubclass(window, windowProc, id);
            return DefSubclassProc(window, message, wparam, lparam);
        }
    };

    RawMouse::RawMouse() = default;

    RawMouse::~RawMouse()
    {
        if (state_)
        {
            const RAWINPUTDEVICE mouse{1, 2, RIDEV_REMOVE, nullptr};
            RegisterRawInputDevices(&mouse, 1, sizeof(mouse));
            if (IsWindow(state_->window))
                RemoveWindowSubclass(state_->window, State::windowProc, State::subclassId);
        }
    }

    bool RawMouse::attach(void *window)
    {
        if (!window || state_)
            return false;
        auto state = std::make_unique<State>();
        state->window = static_cast<HWND>(window);
        if (!SetWindowSubclass(state->window, State::windowProc, State::subclassId,
                               reinterpret_cast<DWORD_PTR>(state.get())))
            return false;

        // Foreground only, and keep the standard cursor available for drivers
        // that deliver Windows cursor events.
        const RAWINPUTDEVICE mouse{1, 2, RIDEV_DEVNOTIFY, state->window};
        if (!RegisterRawInputDevices(&mouse, 1, sizeof(mouse)))
        {
            RemoveWindowSubclass(state->window, State::windowProc, State::subclassId);
            return false;
        }
        state_ = std::move(state);
        return true;
    }

    void RawMouse::setTwoGuns(bool enabled)
    {
        if (state_ && state_->twoGuns != enabled)
        {
            state_->twoGuns = enabled;
            state_->tracks = {};
            state_->seats = {};
            state_->unpairedPositions.clear();
            state_->absoluteDevice = nullptr;
        }
    }

    int RawMouse::waitingForGun() const
    {
        return state_ && state_->twoGuns ? state_->seats.waitingFor() : 0;
    }

    bool RawMouse::hasPosition(int seat) const
    {
        return state_ && state_->tracks[seat].positioned;
    }

    Point RawMouse::position(Point fallback, double width, double height, int seat) const
    {
        RECT bounds{};
        if (!hasPosition(seat) || !GetClientRect(state_->window, &bounds) ||
            bounds.right <= 0 || bounds.bottom <= 0)
            return fallback;
        const auto cursor = state_->tracks[seat].cursor;
        return {cursor.x * width / bounds.right, cursor.y * height / bounds.bottom};
    }

    uint32_t RawMouse::takePresses(int seat) const
    {
        return state_ ? std::exchange(state_->tracks[seat].presses, 0u) : 0;
    }
}
