#include "iop_vblank.h"

#include "../core/iop_cpu.h"
#include "../iop_emulator_const.h"
#include "iop-kernel-mailbox.h"
#include "../core/iop_memory.h"
#include "../services/iop_rpc.h"

#include <algorithm>

namespace ps2x::iop::detail
{
    namespace
    {
        uint64_t nextVblankCycle(uint64_t currentCycle, bool end)
        {
            const uint64_t fieldStart = currentCycle - currentCycle % kVblankPeriodCycles;
            const uint64_t edge = fieldStart + (end ? kVblankEndPhaseCycles : 0u);
            return edge > currentCycle ? edge : edge + kVblankPeriodCycles;
        }
    }

    IopVblank::IopVblank(IopKernel &kernel) noexcept
        : m_kernel(kernel)
    {
    }

    void IopVblank::reset()
    {
        for (auto &handlers : m_handlers)
            handlers.clear();
        m_nextCycle.fill(0u);
    }

    bool IopVblank::dispatchImport(uint16_t ordinal, IopCpuState &cpu, uint64_t currentCycle)
    {
        switch (ordinal)
        {
        case 4: // WaitVblankStart
        case 5: // WaitVblankEnd
        case 6: // WaitVblank
        case 7: // WaitNonVblank
        {
            m_kernel.delayCurrentUntil(nextVblankCycle(currentCycle, ordinal == 5u || ordinal == 7u), cpu);
            cpu.gpr[2] = 0u;
            return true;
        }
        case 8: // RegisterVblankHandler
        {
            const size_t phase = cpu.gpr[4] != 0u;
            auto &handlers = m_handlers[phase];
            const Handler handler{cpu.gpr[6], cpu.gpr[7], cpu.gpr[28], static_cast<int32_t>(cpu.gpr[5])};
            if (handler.address == 0u || m_handlers[0].size() + m_handlers[1].size() >= 16u ||
                std::any_of(handlers.begin(), handlers.end(),
                            [&](const Handler &entry) { return entry.address == handler.address; }))
            {
                cpu.gpr[2] = UINT32_MAX;
                return true;
            }
            if (handlers.empty())
                m_nextCycle[phase] = nextVblankCycle(currentCycle, phase != 0u);
            const auto position = std::upper_bound(handlers.begin(), handlers.end(), handler.priority,
                                                   [](int32_t priority, const Handler &entry) { return priority < entry.priority; });
            handlers.insert(position, handler);
            cpu.gpr[2] = 0u;
            return true;
        }
        case 9: // ReleaseVblankHandler
        {
            auto &handlers = m_handlers[cpu.gpr[4] != 0u];
            const auto removed = std::erase_if(handlers, [&](const Handler &entry) { return entry.address == cpu.gpr[5]; });
            cpu.gpr[2] = removed ? 0u : UINT32_MAX;
            return true;
        }
        default:
            return false;
        }
    }

    uint64_t IopVblank::nextEventCycle(uint64_t limit) const noexcept
    {
        for (size_t phase = 0; phase < m_handlers.size(); ++phase)
            if (!m_handlers[phase].empty())
                limit = std::min(limit, m_nextCycle[phase]);
        return limit;
    }

    void IopVblank::serviceDue(uint64_t currentCycle, IopGuestExecutor &executor)
    {
        for (size_t phase = 0; phase < m_handlers.size(); ++phase)
        {
            auto &handlers = m_handlers[phase];
            if (handlers.empty() || currentCycle < m_nextCycle[phase])
                continue;

            m_nextCycle[phase] = nextVblankCycle(currentCycle, phase != 0u);
            // Guest callbacks may wake a thread or make an import call. Iterate a snapshot
            // so that guest actions cannot invalidate the active callback.
            std::array<Handler, 16> callbacks;
            const auto count = handlers.size();
            std::copy(handlers.begin(), handlers.end(), callbacks.begin());
            for (size_t i = 0; i < count; ++i)
            {
                const Handler &handler = callbacks[i];
                if (executor.executeGuestFunctionWithBudget(handler.address, handler.argument, 0u, 0u, 0u,
                                                             handler.gp, 100000u) == 0u)
                    std::erase_if(handlers, [&](const Handler &entry) { return entry.address == handler.address; });
            }
        }
    }

    void IopVblank::removeHandlersInRange(uint32_t base, uint32_t size)
    {
        for (auto &handlers : m_handlers)
            std::erase_if(handlers, [&](const Handler &handler) {
                const uint32_t address = IopMemory::physicalAddress(handler.address);
                return address >= base && address - base < size;
            });
    }
}
