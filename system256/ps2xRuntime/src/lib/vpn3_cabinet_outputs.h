#pragma once

#include <array>
#include <atomic>
#include <thread>

namespace vpn3
{
inline std::array<std::atomic<unsigned>, 2> cabinetShots{};

inline std::atomic<int> outputStatus{};
inline std::array<std::atomic<unsigned>,2> telemetry{};

// Publish one coherent sample for each cabinet, including the linked peer.
inline unsigned cabinetSample(unsigned slot,unsigned ammo,unsigned lives){
    if(slot>=4 || ammo>999 || lives>9)return 0;
    return 0x10000u | (slot<<14) | (lives<<10) | ammo;
}
class CabinetOutputs
{
public:
    explicit CabinetOutputs(bool enabled);

private:
    std::jthread worker;
};
}
