#pragma once

#include <array>
#include <cstdint>
#include <fstream>
#include <span>
#include <vector>

namespace vpn3
{
struct BossCheckpoint
{
    uint8_t phase;
    uint8_t event;
    uint32_t entry;
    uint32_t tail;
    uint32_t tailWords;
    std::span<const uint32_t> setup;
};

inline const BossCheckpoint *localBossCheckpoint(int chapter)
{
    struct Data
    {
        std::array<BossCheckpoint, 6> checkpoints{};
        std::array<std::vector<uint32_t>, 6> commands;
        bool ready = false;
        Data()
        {
            std::ifstream input("vpn3-boss-setup.bin", std::ios::binary);
            std::array<char, 8> header{};
            if (!input.read(header.data(), header.size()) ||
                header != std::array<char, 8>{'V','P','N','3','B','O','S','S'})
                return;
            for (size_t i = 0; i < checkpoints.size(); ++i)
            {
                std::array<uint32_t, 6> entry{};
                if (!input.read(reinterpret_cast<char *>(entry.data()), sizeof(entry)) ||
                    entry[0] > 255 || entry[1] > 255 || entry[4] > 1024 || entry[5] == 0 || entry[5] > 1024)
                    return;
                commands[i].resize(entry[5]);
                if (!input.read(reinterpret_cast<char *>(commands[i].data()), entry[5] * sizeof(uint32_t)))
                    return;
                checkpoints[i] = {static_cast<uint8_t>(entry[0]), static_cast<uint8_t>(entry[1]),
                                  entry[2], entry[3], entry[4], commands[i]};
            }
            ready = input.peek() == std::char_traits<char>::eof();
        }
    };
    static const Data data;
    if (!data.ready || chapter < 1 || chapter > static_cast<int>(data.checkpoints.size()))
        return nullptr;
    return &data.checkpoints[chapter - 1];
}
}
