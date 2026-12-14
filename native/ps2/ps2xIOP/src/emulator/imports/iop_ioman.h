#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace ps2x::iop
{
    class IopHost;
}

namespace ps2x::iop::detail
{
    struct IopCpuState;
    class IopGuestExecutor;
    class IopMemory;

    class IopIoman
    {
    public:
        IopIoman(IopHost &host, IopMemory &memory) noexcept;
        ~IopIoman();

        void reset();
        [[nodiscard]] bool dispatchCardFileImport(uint16_t ordinal, IopCpuState &cpu);
        [[nodiscard]] bool dispatchImport(uint16_t ordinal, IopCpuState &cpu, IopGuestExecutor &executor);

    private:
        struct Device
        {
            uint32_t address = 0u;
            uint32_t gp = 0u;
            std::string name;
        };

        struct CardFile
        {
            uint64_t handle = 0u;
            uint64_t offset = 0u;
        };
        IopHost &m_host;
        IopMemory &m_memory;
        std::array<CardFile, 16> m_cardFiles{};
        std::vector<Device> m_devices;
    };
}
