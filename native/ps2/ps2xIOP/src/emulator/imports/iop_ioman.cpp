#include "iop_ioman.h"

#include "../core/iop_cpu.h"
#include "../core/iop_memory.h"
#include "../services/iop_rpc.h"
#include "ps2x/iop/iop_host.h"

#include <algorithm>
#include <limits>

namespace ps2x::iop::detail
{
    IopIoman::IopIoman(IopHost &host, IopMemory &memory) noexcept
        : m_host(host), m_memory(memory)
    {
    }

    IopIoman::~IopIoman()
    {
        reset();
    }

    void IopIoman::reset()
    {
        for (auto &file : m_cardFiles)
        {
            if (file.handle)
                m_host.closeHostFile(file.handle);
            file = {};
        }
        m_devices.clear();
    }

    bool IopIoman::dispatchCardFileImport(uint16_t ordinal, IopCpuState &cpu)
    {
        constexpr uint32_t firstFd = 3u;
        const uint32_t arg0 = cpu.gpr[4];
        const uint32_t arg1 = cpu.gpr[5];
        const uint32_t arg2 = cpu.gpr[6];
        const auto finish = [&](int32_t result)
        {
            cpu.gpr[2] = static_cast<uint32_t>(result);
            return true;
        };
        if (ordinal == 4u) // open
        {
            const auto path = m_memory.readString(arg0, 256);
            if (path != "mc0:FPGA" && path != "mc0:JVFIRM")
                return false;
            if (arg1 != 1u) // FIO_O_RDONLY
                return finish(-13);
            const auto slot = std::find_if(m_cardFiles.begin(), m_cardFiles.end(),
                                           [](const CardFile &file) { return !file.handle; });
            if (slot == m_cardFiles.end())
                return finish(-24);
            const auto handle = m_host.openHostFile(m_host.translateGuestPath(path));
            if (!handle)
                return finish(-2);
            *slot = {handle, 0u};
            m_host.log(LogLevel::Info, "[IOP] opened arcade firmware " + path);
            return finish(static_cast<int32_t>(firstFd + (slot - m_cardFiles.begin())));
        }
        if (arg0 < firstFd || arg0 - firstFd >= m_cardFiles.size())
            return false;
        auto &file = m_cardFiles[arg0 - firstFd];
        if (!file.handle)
            return false;
        switch (ordinal)
        {
        case 5: // close
            m_host.closeHostFile(file.handle);
            file = {};
            return finish(0);
        case 6: // read
        {
            const uint32_t phys = IopMemory::physicalAddress(arg1);
            if (phys >= IopMemory::RamSize || arg2 > IopMemory::RamSize - phys)
                return finish(-14);
            if (arg2 == 0u)
                return finish(0);
            std::vector<uint8_t> bytes(arg2);
            size_t actual = 0;
            if (!m_host.readHostFile(file.handle, file.offset, bytes.data(), bytes.size(), actual) ||
                (actual && !m_memory.writeRam(arg1, bytes.data(), actual)))
                return finish(-5);
            if (file.offset == 0u && actual)
                m_host.log(LogLevel::Info, "[IOP] firmware read: " + std::to_string(actual) + " bytes");
            file.offset += actual;
            return finish(static_cast<int32_t>(actual));
        }
        case 8: // lseek
        {
            uint64_t base = 0;
            if (arg2 > 2u)
                return finish(-22);
            if (arg2 == 1u)
                base = file.offset;
            if (arg2 == 2u && !m_host.hostFileSize(file.handle, base))
                return finish(-5);
            if (base > static_cast<uint64_t>(std::numeric_limits<int32_t>::max()))
                return finish(-22);
            const int64_t next = static_cast<int64_t>(base) + static_cast<int32_t>(arg1);
            if (next < 0 || next > std::numeric_limits<int32_t>::max())
                return finish(-22);
            file.offset = static_cast<uint64_t>(next);
            return finish(static_cast<int32_t>(next));
        }
        default:
            return false;
        }
    }

    bool IopIoman::dispatchImport(uint16_t ordinal, IopCpuState &cpu, IopGuestExecutor &executor)
    {
        constexpr size_t kMaxDevices = 16u;
        const uint32_t a0 = cpu.gpr[4];
        const auto setV0 = [&](uint32_t value)
        {
            cpu.gpr[2] = value;
        };

        switch (ordinal)
        {
        case 20: // AddDrv
        {
            if (a0 == 0u || m_devices.size() >= kMaxDevices)
            {
                setV0(0xFFFFFFFFu);
                return true;
            }

            const uint32_t nameAddress = m_memory.read32(a0);
            const uint32_t operations = m_memory.read32(a0 + 16u);
            const std::string name = m_memory.readString(nameAddress, 64u);
            if (nameAddress == 0u || operations == 0u || name.empty())
            {
                setV0(0xFFFFFFFFu);
                return true;
            }

            m_devices.push_back({a0, cpu.gpr[28], name});
            const uint32_t init = m_memory.read32(operations);
            if (init != 0u)
            {
                const int32_t result = static_cast<int32_t>(
                    executor.executeGuestFunction(init, a0, 0u, 0u, 0u, cpu.gpr[28]));
                if (result < 0)
                {
                    m_devices.pop_back();
                    setV0(0xFFFFFFFFu);
                    return true;
                }
            }

            setV0(0u);
            return true;
        }
        case 21: // DelDrv
        {
            const std::string name = m_memory.readString(a0, 64u);
            const auto device = std::find_if(
                m_devices.begin(), m_devices.end(),
                [&](const Device &candidate)
                { return candidate.name == name; });
            if (device == m_devices.end())
            {
                setV0(0xFFFFFFFFu);
                return true;
            }

            const uint32_t operations = m_memory.read32(device->address + 16u);
            const uint32_t deinit = operations != 0u ? m_memory.read32(operations + 4u) : 0u;
            if (deinit != 0u)
                (void)executor.executeGuestFunction(deinit, device->address, 0u, 0u, 0u, device->gp);
            m_devices.erase(device);
            setV0(0u);
            return true;
        }
        default:
            return false;
        }
    }
}
