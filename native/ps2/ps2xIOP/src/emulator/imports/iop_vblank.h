#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace ps2x::iop::detail
{
    struct IopCpuState;
    class IopGuestExecutor;
    class IopKernel;

    class IopVblank
    {
    public:
        explicit IopVblank(IopKernel &kernel) noexcept;

        void reset();
        [[nodiscard]] bool dispatchImport(uint16_t ordinal, IopCpuState &cpu, uint64_t currentCycle);
        void serviceDue(uint64_t currentCycle, IopGuestExecutor &executor);
        [[nodiscard]] uint64_t nextEventCycle(uint64_t limit) const noexcept;
        void removeHandlersInRange(uint32_t base, uint32_t size);

    private:
        struct Handler
        {
            uint32_t address;
            uint32_t argument;
            uint32_t gp;
            int32_t priority;
        };

        IopKernel &m_kernel;
        std::array<std::vector<Handler>, 2> m_handlers;
        std::array<uint64_t, 2> m_nextCycle{};
    };
}
