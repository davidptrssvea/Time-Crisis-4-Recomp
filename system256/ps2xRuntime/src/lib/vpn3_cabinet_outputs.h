#pragma once

#include <array>
#include <atomic>
#include <thread>

namespace vpn3
{
inline std::array<std::atomic<unsigned>, 2> cabinetShots{};

class CabinetOutputs
{
public:
    explicit CabinetOutputs(bool enabled);

private:
    std::jthread worker;
};
}
