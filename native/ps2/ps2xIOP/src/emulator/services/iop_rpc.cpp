#define TC4_ENABLE_SIF_COMMANDS
#include <cstdio>
#include "iop-rpc-command.h"
#ifdef TC4_ENABLE_SIF_COMMANDS
#include "ps2xRuntime/include/tc4_sif_command.h"
#endif

#include "../core/iop_cpu.h"
#include "iop-kernel-mailbox.h"
#include "../core/iop_memory.h"
#include "ps2x/iop/iop_host.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <sstream>
#include <vector>

namespace ps2x::iop::detail
{
    IopRpcBridge::IopRpcBridge(IopHost &host, IopMemory &memory, IopKernel &kernel) noexcept
        : m_host(host), m_memory(memory), m_kernel(kernel)
    {
    }

    void IopRpcBridge::reset()
    {
        m_servers.clear();
#ifdef TC4_ENABLE_SIF_COMMANDS
        m_sifCommandHandlers.clear();
        m_sifSoftwareRegisters.fill(0u);
#endif
        m_nextDmaId = 1u;
        m_sifInitialized = false;
    }

    bool IopRpcBridge::dispatchSifManImport(uint16_t ordinal, IopCpuState &cpu)
    {
        static unsigned calls = 0;
        if (calls++ < 250)
            std::fprintf(stderr, "[IOP SIF] ordinal=%u pc=%08x a0=%08x a1=%08x\n",
                         ordinal, cpu.pc, cpu.gpr[4], cpu.gpr[5]);
        const auto setV0 = [&](uint32_t value)
        {
            cpu.gpr[2] = value;
        };
        switch (ordinal)
        {
        case 4: // sceSifDma2Init
        case 5: // sceSifInit
            m_sifInitialized = true;
            setV0(0u);
            return true;
        case 7: // sceSifSetDma
        {
            constexpr uint32_t kDescriptorSize = 16u;
            constexpr uint32_t kMaxDescriptors = 32u;
            const uint32_t descriptorAddress = cpu.gpr[4];
            const uint32_t descriptorCount = cpu.gpr[5];
            if (descriptorAddress == 0u || descriptorCount == 0u || descriptorCount > kMaxDescriptors)
            {
                setV0(0u);
                return true;
            }

            struct PendingTransfer
            {
                uint32_t source = 0u;
                uint32_t destination = 0u;
                uint32_t size = 0u;
            };

            std::array<uint32_t, kMaxDescriptors * 4u> descriptorWords{};
            const size_t descriptorBytes = static_cast<size_t>(descriptorCount) * kDescriptorSize;
            if (!m_memory.readRam(descriptorAddress, descriptorWords.data(), descriptorBytes))
            {
                setV0(0u);
                return true;
            }

            std::array<PendingTransfer, kMaxDescriptors> pending{};
            uint32_t pendingCount = 0u;
            uint32_t largestTransfer = 0u;
            for (uint32_t i = 0u; i < descriptorCount; ++i)
            {
                const uint32_t source = descriptorWords[i * 4u + 0u];
                const uint32_t destination = descriptorWords[i * 4u + 1u];
                const int32_t signedSize = static_cast<int32_t>(descriptorWords[i * 4u + 2u]);
                if (signedSize <= 0)
                    continue;

                const uint32_t size = static_cast<uint32_t>(signedSize);
                if (calls < 250)
                    std::fprintf(stderr, "[IOP DMA] source=%08x destination=%08x size=%u first=%08x\n",
                                 source, destination, size, m_memory.read32(source));
                if (!m_memory.ownsRamRange(source, size))
                {
                    setV0(0u);
                    return true;
                }
                pending[pendingCount++] = {source, destination, size};
                largestTransfer = std::max(largestTransfer, size);
            }

            // IOP-side sceSifSetDma sends IOP RAM to the EE. Validate all EE
            // destinations before committing any write so a bad chain cannot
            // partially update guest memory, but maybe we could skip this check if we trust the EE-side SIF driver to validate the chain ?!
            // TODO check later
            std::vector<uint8_t> scratch(largestTransfer);
            for (uint32_t i = 0u; i < pendingCount; ++i)
            {
                const PendingTransfer &transfer = pending[i];
                if (!m_host.readGuest(transfer.destination, scratch.data(), transfer.size))
                {
                    setV0(0u);
                    return true;
                }
            }

            for (uint32_t i = 0u; i < pendingCount; ++i)
            {
                const PendingTransfer &transfer = pending[i];
                if (!m_memory.readRam(transfer.source, scratch.data(), transfer.size) || !m_host.writeGuest(transfer.destination, scratch.data(), transfer.size))
                {
                    setV0(0u);
                    return true;
                }
            }

            const uint32_t dmaId = m_nextDmaId++;
            if (m_nextDmaId == 0u || m_nextDmaId > static_cast<uint32_t>(std::numeric_limits<int32_t>::max()))
            {
                m_nextDmaId = 1u;
            }
            setV0(dmaId);
            return true;
        }
        case 8: // sceSifDmaStat
            setV0(0xFFFFFFFFu);
            return true;
        case 29: // sceSifCheckInit
            setV0(m_sifInitialized ? 1u : 0u);
            return true;
        default:
            setV0(0u);
            return true;
        }
    }

    bool IopRpcBridge::dispatchSifCmdImport(uint16_t ordinal, IopCpuState &cpu)
    {
        static unsigned commandTraces = 0;
        if (std::getenv("TC4_TRACE_SIF_CMD") && ordinal >= 6u && ordinal <= 13u && commandTraces++ < 60u)
            std::fprintf(stderr, "[TC4 SIF] IOP import %u pc=%08x args=%08x,%08x,%08x,%08x\n",
                         ordinal, cpu.pc, cpu.gpr[4], cpu.gpr[5], cpu.gpr[6], cpu.gpr[7]);
        const auto setV0 = [&](uint32_t value)
        {
            cpu.gpr[2] = value;
        };
        switch (ordinal)
        {
        case 4: // InitCmd
        case 5:
        case 8:
        case 9:
        case 14: // InitRpc
        case 15:
        case 16:
            setV0(0);
            return true;
#ifdef TC4_ENABLE_SIF_COMMANDS
        case 6: // sceSifGetSreg
            setV0(cpu.gpr[4] < m_sifSoftwareRegisters.size() ? m_sifSoftwareRegisters[cpu.gpr[4]] : 0u);
            return true;
        case 7: // sceSifSetSreg
            if (cpu.gpr[4] < m_sifSoftwareRegisters.size())
                m_sifSoftwareRegisters[cpu.gpr[4]] = cpu.gpr[5];
            setV0(0u);
            return true;
        case 10: // sceSifAddCmdHandler
            if (cpu.gpr[5] != 0u)
                m_sifCommandHandlers.insert_or_assign(cpu.gpr[4], SifCommandHandler{cpu.gpr[5], cpu.gpr[6], cpu.gpr[28]});
            setV0(0u);
            return true;
        case 11: // sceSifRemoveCmdHandler
            m_sifCommandHandlers.erase(cpu.gpr[4]);
            setV0(0u);
            return true;
#else
        case 6:
        case 7:
        case 10:
        case 11:
            setV0(0u);
            return true;
#endif
        case 12: // sceSifSendCmd
        case 13: // isceSifSendCmd
        {
            constexpr uint32_t kHeaderSize = 16u;
            constexpr uint32_t kMaxPacketSize = 112u;
            const uint32_t commandId = cpu.gpr[4];
            const uint32_t packetAddress = cpu.gpr[5];
            const uint32_t packetSize = cpu.gpr[6];
            const uint32_t extraSource = cpu.gpr[7];
            const uint32_t stackPointer = cpu.gpr[29];
            const uint32_t extraDestination = m_memory.read32(stackPointer + 16u);
            const int32_t signedExtraSize = static_cast<int32_t>(m_memory.read32(stackPointer + 20u));

            if (packetAddress == 0u || packetSize < kHeaderSize || packetSize > kMaxPacketSize ||
                !m_memory.ownsRamRange(packetAddress, packetSize))
            {
                setV0(0u);
                return true;
            }

            std::array<uint8_t, kMaxPacketSize> packet{};
            if (!m_memory.readRam(packetAddress, packet.data(), packetSize))
            {
                setV0(0u);
                return true;
            }

            uint32_t extraSize = 0u;
            if (signedExtraSize > 0)
            {
                extraSize = static_cast<uint32_t>(signedExtraSize);
                if (extraSource == 0u || extraDestination == 0u ||
                    !m_memory.ownsRamRange(extraSource, extraSize) ||
                    !m_host.writeGuest(extraDestination, m_memory.ram().data() + IopMemory::physicalAddress(extraSource), extraSize))
                {
                    setV0(0u);
                    return true;
                }
            }

            const uint32_t sizeWord = packetSize | (extraSize << 8u);
            std::memcpy(packet.data() + 0u, &sizeWord, sizeof(sizeWord));
            std::memcpy(packet.data() + 4u, &extraDestination, sizeof(extraDestination));
            std::memcpy(packet.data() + 8u, &commandId, sizeof(commandId));

            if (!m_host.sendSifCommand(commandId, packet.data(), packetSize))
            {
                // A command without an EE handler is still a completed DMA on  real hardware. Only malformed packets fail above.
            }

            const uint32_t dmaId = m_nextDmaId++;
            if (m_nextDmaId == 0u || m_nextDmaId > static_cast<uint32_t>(std::numeric_limits<int32_t>::max()))
                m_nextDmaId = 1u;
            setV0(dmaId);
            return true;
        }
        case 17: // sceSifRegisterRpc
        {
            RpcServer server;
            server.serverData = cpu.gpr[4];
            server.sid = cpu.gpr[5];
            server.function = cpu.gpr[6];
            server.gp = cpu.gpr[28];
            server.buffer = cpu.gpr[7];
            const uint32_t stackPointer = cpu.gpr[29];
            server.callback = m_memory.read32(stackPointer + 16u);
            server.callbackBuffer = m_memory.read32(stackPointer + 20u);
            server.queue = m_memory.read32(stackPointer + 24u);
            server.priority = m_kernel.currentPriority();
            m_servers[server.sid] = server;
            std::fprintf(stderr, "[IOP RPC] register sid=%08x fn=%08x buffer=%08x\n",
                         server.sid, server.function, server.buffer);
            if (server.sid == 0x76500001u || server.sid == 0x76500003u)
                m_host.log(LogLevel::Info, server.sid == 0x76500001u
                                               ? "[IOP] ACIOPME registered RPC 0x76500001"
                                               : "[IOP] ACJVE registered RPC 0x76500003");
            if (server.serverData != 0u)
            {
                m_memory.write32(server.serverData + 0x20u, server.sid);
                m_memory.write32(server.serverData + 0x28u, server.function);
                m_memory.write32(server.serverData + 0x2Cu, server.buffer);
            }
            setV0(server.serverData);
            return true;
        }
        case 18:
            setV0(0);
            return true;
        case 19: // SetRpcQueue
            setV0(cpu.gpr[4]);
            return true;
        case 20:
        case 21:
            setV0(0);
            return true;
        case 22: // RpcLoop
            m_kernel.sleepCurrent(cpu);
            setV0(0);
            return true;
        case 23: // sceSifGetOtherData(receiveData, eeSource, iopDestination, size, mode)
        {
            // Servers pull large payloads (e.g. memory card writes) straight from EE memory.
            const uint32_t source = cpu.gpr[5];
            const uint32_t destination = cpu.gpr[6];
            const int32_t size = static_cast<int32_t>(cpu.gpr[7]);
            if (size > 0)
            {
                std::vector<uint8_t> payload(static_cast<size_t>(size));
                if (!m_host.readGuest(source, payload.data(), payload.size()) ||
                    !m_memory.writeRam(destination, payload.data(), payload.size()))
                {
                    setV0(static_cast<uint32_t>(-1));
                    return true;
                }
            }
            setV0(0);
            return true;
        }
        case 24: // RemoveRpc
        {
            const uint32_t serverData = cpu.gpr[4];
            for (auto server = m_servers.begin(); server != m_servers.end(); ++server)
            {
                if (server->second.serverData == serverData)
                {
                    m_servers.erase(server);
                    break;
                }
            }
            setV0(0);
            return true;
        }
        case 25:
        case 26:
        case 27:
        case 28:
        case 29:
            setV0(0);
            return true;
        default:
            return false;
        }
    }

    RpcResult IopRpcBridge::handleRpc(const RpcRequest &request, IopGuestExecutor &executor)
    {
        RpcResult result{};
        const auto serverIt = m_servers.find(request.sid);
        static unsigned logged = 0;
        if (logged++ < 150)
            std::fprintf(stderr, "[IOP RPC] request sid=%08x fn=%08x registered=%d send=%u recv=%u\n",
                         request.sid, request.function, serverIt != m_servers.end(),
                         request.send.size, request.receive.size);
        if (serverIt == m_servers.end() || serverIt->second.function == 0u)
            return result;

        RpcServer &server = serverIt->second;
        static const bool traceArcade = std::getenv("VPN3_TRACE_ARCADE_RPC") != nullptr;
        const bool traceRequest = traceArcade && (request.sid == 0x76500001u || request.sid == 0x76500003u);
        // A synchronous ACIOPME handler lacks the sleeping IOP server thread
        // that normally waits for ACRAM DMA. Complete its single-buffer ACRAM
        // request at the RPC boundary before acknowledging it to the EE.
        if (request.sid == 0x76500001u && (request.function == 2u || request.function == 3u) &&
            request.send.size == 24u && request.receive.size >= 16u)
        {
            std::array<uint32_t, 6> words{};
            if (m_host.readGuest(request.send.address, words.data(), sizeof(words)) &&
                (words[2] >> 28u) == 4u && words[3] == 1u && words[5] <= IopMemory::RamSize)
            {
                const uint32_t board = words[2] & 0x0FFFFFFFu;
                const bool iopBuffer = (words[4] & 1u) != 0u;
                const uint32_t buffer = words[4] & ~1u;
                std::vector<uint8_t> data(words[5]);
                bool transferred;
                if (request.function == 3u)
                {
                    transferred = (iopBuffer ? m_memory.readRam(buffer, data.data(), data.size())
                                             : m_host.readGuest(buffer, data.data(), data.size())) &&
                                  m_memory.writeArcadeRam(board, data);
                }
                else
                {
                    transferred = m_memory.readArcadeRam(board, data) &&
                                  (iopBuffer ? m_memory.writeRam(buffer, data.data(), data.size())
                                             : m_host.writeGuest(buffer, data.data(), data.size()));
                }
                words[0] = transferred ? 0u : 14u;
                words[1] = transferred ? words[5] : static_cast<uint32_t>(-14);
                static unsigned writeTrace = 0u, readTrace = 0u;
                auto &traceCount = request.function == 3u ? writeTrace : readTrace;
                static const bool traceBufram = std::getenv("VPN3_TRACE_BUFRAM") != nullptr;
                if (traceBufram && traceCount < 8u)
                {
                    ++traceCount;
                    std::ostringstream trace;
                    trace << "[VPN3] ACRAM RPC " << (request.function == 3u ? "write" : "read")
                          << " board=0x" << std::hex << board << " buffer=0x" << buffer << std::dec
                          << " bytes=" << words[5] << " transferred=" << transferred;
                    m_host.log(LogLevel::Info, trace.str());
                }
                if (m_host.writeGuest(request.receive.address, words.data(), 16u))
                {
                    result.handled = true;
                    result.resultAddress = request.receive.address;
                    result.serverDispatchPolicy = ServerDispatchPolicy::Suppress;
                    result.signalNowaitCompletion = true;
                    result.signalCompletion = true;
                    return result;
                }
            }
        }
        if (traceRequest)
        {
            std::ostringstream trace;
            trace << "[IOP] arcade RPC 0x" << std::hex << request.sid << std::dec
                  << " function=" << request.function << " request=" << request.send.size
                  << " reply=" << request.receive.size;
            m_host.log(LogLevel::Info, trace.str());
        }
        if (request.send.size != 0u && server.buffer != 0u)
        {
            const uint32_t copySize = std::min<uint32_t>(request.send.size, IopMemory::RamSize - std::min(server.buffer, IopMemory::RamSize));
            if (copySize != 0u)
            {
                // Input polling sends 24 bytes each frame. Keep short messages
                // on the stack and reserve heap storage for larger transfers.
                std::array<uint8_t, 64> shortPayload;
                std::vector<uint8_t> largePayload;
                uint8_t *payload = shortPayload.data();
                if (copySize > shortPayload.size())
                {
                    largePayload.resize(copySize);
                    payload = largePayload.data();
                }
                if (m_host.readGuest(request.send.address, payload, copySize))
                    (void)m_memory.writeRam(server.buffer, payload, copySize);
            }
        }


        static const bool traceSoundBatch = std::getenv("TC4_TRACE_SIF_DMA") != nullptr;
        if (traceSoundBatch && request.sid == 0x80000701u && request.function == 0x80b0u)
        {
            const uint32_t batch = m_memory.read32(server.buffer);
            const uint32_t result = m_memory.read32(server.buffer+4u);
            const uint32_t count = m_memory.read32(server.buffer+8u);
            std::fprintf(stderr,"[IOP SD batch] first=%08x result=%08x count=%u\n", batch,result,count);
            if (count < 512 && m_memory.ownsRamRange(batch,count*8))
                for (uint32_t i = 0; i < count; ++i)
                {
                    const uint32_t first = m_memory.read32(batch+i*8u);
                    if ((first&0xffffu)==6u || (first&0xffffu)==7u)
                        std::fprintf(stderr,"[IOP SD batch] %u op=%08x dst=%08x\n", i,first,m_memory.read32(batch+i*8u+4u));
                }
        }
        uint32_t returnPointer = executor.executeGuestFunction(server.function,
                                                               request.function,
                                                               server.buffer,
                                                               request.send.size,
                                                               0u,
                                                               server.gp);
        if (returnPointer == 0u)
            returnPointer = server.buffer;
        // ACIOPME has finished copying a cabinet backup bank to SRAM. Commit
        // before reporting completion so a confirmed score survives immediate exit.
        // System 256 uses queued transfers (function 2). The SRAM dirty
        // flag distinguishes a completed write from a read or a JVS poll.
        if (request.sid == 0x76500001u && (request.function == 3u || request.function == 2u) && returnPointer != 0u &&
            m_memory.read32(returnPointer) == 0u && !m_memory.flushArcadeSram())
            m_host.log(LogLevel::Warning, "[VPN3 SRAM] Could not save arcade data to disk");
        if (traceRequest)
        {
            std::ostringstream trace;
            trace << "[IOP] arcade RPC 0x" << std::hex << request.sid << std::dec
                  << " function=" << request.function << " reply[0]="
                  << static_cast<int32_t>(m_memory.read32(returnPointer));
            m_host.log(LogLevel::Info, trace.str());
        }
        if (request.receive.address != 0u && request.receive.size != 0u && returnPointer != 0u)
        {
            const uint32_t physical = IopMemory::physicalAddress(returnPointer);
            if (physical < IopMemory::RamSize)
            {
                const uint32_t copySize = std::min<uint32_t>(request.receive.size, IopMemory::RamSize - physical);
                (void)m_host.writeGuest(request.receive.address, m_memory.ram().data() + physical, copySize);
                if (copySize < request.receive.size)
                    (void)m_host.zeroGuest(request.receive.address + copySize, request.receive.size - copySize);
            }
        }

        result.handled = true;
        result.resultAddress = request.receive.address;
        result.serverDispatchPolicy = ServerDispatchPolicy::Suppress;
        result.signalNowaitCompletion = true;
        result.signalCompletion = true;
        return result;
    }

#ifdef TC4_ENABLE_SIF_COMMANDS
    void IopRpcBridge::receiveSifCommand(const SifTransfer &transfer, IopGuestExecutor &executor)
    {
        const uint32_t command = transfer.destinationAddress;
        if (transfer.size < tc4::sifCommandHeaderSize || transfer.size > tc4::sifCommandMaxSize)
            return;

        std::array<uint32_t, tc4::sifCommandMaxSize / sizeof(uint32_t)> packet{};
        if (!m_host.readGuest(transfer.sourceAddress, packet.data(), transfer.size))
            return;
        static unsigned commandTraces = 0;
        if (std::getenv("TC4_TRACE_SIF_CMD") && commandTraces++ < 60u)
            std::fprintf(stderr, "[TC4 SIF] EE -> IOP command %08x bytes=%u\n", command, transfer.size);
        const auto handler = m_sifCommandHandlers.find(command);
        if (handler == m_sifCommandHandlers.end())
        {
            if (command == tc4::sifSetSoftwareRegister && transfer.size == 24u && packet[4] < m_sifSoftwareRegisters.size())
                m_sifSoftwareRegisters[packet[4]] = packet[5];
            return;
        }

        const auto registered = handler->second;
        const uint32_t address = m_memory.allocate(static_cast<uint32_t>(packet.size() * sizeof(uint32_t)), 16u);
        if (address == 0u)
            return;
        packet[0] = (packet[0] & ~0xffu) | transfer.size;
        packet[2] = command;
        if (m_memory.writeRam(address, packet.data(), transfer.size))
            (void)executor.executeGuestFunction(registered.function, address, registered.argument, 0u, 0u, registered.gp);
        (void)m_memory.freeAllocation(address);
    }
#endif

    void IopRpcBridge::onSifTransfer(const SifTransfer &transfer)
    {
        // The EE SIF transport owns the actual directional memory movement.
        // Services still receive both phases through IopSubsystem, but mirroring
        // IOP bytes through an equal-numbered EE address would alias two distinct
        // PS2 address spaces and can overwrite live game data.
        (void)transfer;
    }

    void IopRpcBridge::removeServersInRange(uint32_t base, uint32_t size)
    {
#ifdef TC4_ENABLE_SIF_COMMANDS
        std::erase_if(m_sifCommandHandlers, [base, size](const auto &entry) {
            return IopMemory::physicalAddress(entry.second.function) - base < size;
        });
#endif
        for (auto server = m_servers.begin(); server != m_servers.end();)
        {
            const uint32_t function = IopMemory::physicalAddress(server->second.function);
            if (function >= base && function < base + size)
                server = m_servers.erase(server);
            else
                ++server;
        }
    }

    int IopRpcBridge::serverPriority(uint32_t sid) const noexcept
    {
        const auto server = m_servers.find(sid);
        return server != m_servers.end() ? server->second.priority : -1;
    }

    bool IopRpcBridge::hasServer(uint32_t sid) const noexcept
    {
        const auto server = m_servers.find(sid);
        return server != m_servers.end() && server->second.function != 0u;
    }
}
