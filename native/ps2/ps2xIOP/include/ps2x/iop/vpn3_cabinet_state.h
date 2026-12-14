#pragma once

#include <atomic>
#include <cstdint>

namespace vpn3
{
// First JVS GPIO byte sent by the game. The two start lamps are bits 6 and 5.
inline std::atomic<uint8_t> cabinetJvsOutputs{0};
}
