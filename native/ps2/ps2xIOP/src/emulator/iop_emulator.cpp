#include <cstdlib>
#include "tc4_spu_rate.h"
#include "iop_emulator.h"
#include "imports/iop_cdvd.h"
#include "imports/iop_dmacman.h"
#include "core/iop_cpu.h"
#include "imports/iop_heaplib.h"
#include "imports/iop_imports.h"
#include "imports/iop_intrman.h"
#include "imports/iop_ioman.h"
#include "iop-kernel-mailbox.h"
#include "imports/iop_loadcore.h"
#include "core/iop_memory.h"
#include "services/iop_module_loader.h"
#include "iop-rpc-command.h"
#include "ps2xRuntime/include/tc4_sif_command.h"
#include "imports/iop_stdio.h"
#include "imports/iop_sysclib.h"
#include "imports/iop_sysmem.h"
#include "imports/iop_timrman.h"
#include "imports/iop_vblank.h"
#include "iop_emulator_const.h"

#include <algorithm>
#include <cstdio>
#include <functional>
#include <cctype>
#include <map>
#include <optional>
#include <span>
#include <sstream>
#include <utility>

namespace ps2x::iop::detail
{
    namespace
    {
        constexpr uint32_t kRamSize = IopMemory::RamSize;
        constexpr uint32_t kKernelHeapBase = IopMemory::HeapBase;
        constexpr uint32_t kKernelHeapLimit = IopMemory::HeapLimit;
        constexpr uint32_t kCallStackBase = kKernelHeapLimit;
        constexpr uint32_t kCallStackLimit = 0x001FFF00u;
        constexpr uint32_t kCallStackSize = 0x2000u;
        constexpr uint32_t kCallStackCapacity = (kCallStackLimit - kCallStackBase) / kCallStackSize;
        constexpr uint64_t kCdvdCompletionCycles = 128u;
        constexpr uint64_t kSifDmaCompletionCycles = 128u;

        uint32_t physicalAddress(uint32_t address)
        {
            return IopMemory::physicalAddress(address);
        }

        int32_t sign16(uint32_t value)
        {
            return static_cast<int16_t>(value & 0xFFFFu);
        }

        bool iequals(std::string_view lhs, std::string_view rhs)
        {
            if (lhs.size() != rhs.size())
                return false;
            for (size_t i = 0; i < lhs.size(); ++i)
            {
                if (std::tolower(static_cast<unsigned char>(lhs[i])) !=
                    std::tolower(static_cast<unsigned char>(rhs[i])))
                    return false;
            }
            return true;
        }

    }

    class IopEmulator::Impl final : public IopGuestExecutor
    {
    public:
        using CpuState = IopCpuState;

        struct Module
        {
            int id = 0;
            std::string path;
            std::string name;
            uint32_t base = 0;
            uint32_t size = 0;
            uint32_t entry = 0;
            uint32_t gp = 0;
            bool resident = false;
            bool reserved = false;
        };

        struct GuestCallback
        {
            uint32_t function = 0;
            uint32_t gp = 0;
        };

        struct ScheduledGuestCallback
        {
            uint32_t function = 0u;
            uint32_t gp = 0u;
            uint32_t argument = 0u;
        };

        explicit Impl(IopHost &hostRef)
            : host(hostRef),
              sysmem(host, memory),
              kernel(memory),
              cdvd(host, memory, kernel),
              vblank(kernel),
              rpc(host, memory, kernel),
              sysclib(memory),
              stdio(host, memory),
              heaplib(memory),
              intrman(memory),
              dmacman(memory),
              timrman(),
              ioman(host, memory),
              cpuCore(memory),
              imports(memory),
              loadcore(memory, imports)
        {
            reset();
        }

        void reset()
        {
            memory.reset();
            // The System 256 cabinet shares the FPGA and JVS register window.
            if (std::getenv("TC4_TEST_ARCADE_IO") &&
                (std::getenv("TC4_SUPER_SYSTEM256") || std::getenv("TC4_TEST_SYSTEM246_MAP")))
            {
                memory.enableSystem246();
                if (std::getenv("TC4_SUPER_SYSTEM256"))
                    memory.mountArcadeSramSave();
            }
            lastMcDetect.reset();
            attachMemoryCard();
            kernel.reset();
            modules.clear();
            imports.reset();
            rpc.reset();
            cdvd.reset();
            intrman.reset();
            timrman.reset();
            vblank.reset();
            ioman.reset();
            pendingDmaInterrupts.clear();
            earliestDmaInterrupt = UINT64_MAX;
            pendingGuestCallbacks.clear();
            nextModuleId = 1;
            totalCycles = 0;
            spu2Cycle = 0;
            spuRate.reset();
            spu2Output.clear();
            totalInstructions = 0;
            eeCycleCarry = 0;
            activeCpu = nullptr;
            lastError.clear();
            servicingDmaInterrupts = false;
            servicingGuestCallbacks = false;
            callDepth = 0u;
            secrMcCommandHandler = {};
            secrMcDevIdHandler = {};
            checkKelfPathCallback = {};
        }

        uint8_t read8(uint32_t address) const
        {
            return memory.read8(address);
        }

        uint16_t read16(uint32_t address) const
        {
            return memory.read16(address);
        }

        uint32_t read32(uint32_t address) const
        {
            return memory.read32(address);
        }

        void write8(uint32_t address, uint8_t value)
        {
            memory.write8(address, value);
            schedulePendingDma();
        }

        void write16(uint32_t address, uint16_t value)
        {
            memory.write16(address, value);
            schedulePendingDma();
        }

        void write32(uint32_t address, uint32_t value)
        {
            memory.write32(address, value);
            schedulePendingDma();
        }

        void attachMemoryCard()
        {
            // Slot 1 is a raw card image next to the folder the HLE memory card services use.
            const std::string root = host.hostPath(HostPathKind::MemoryCardRoot);
            if (root.empty())
                return;
            (void)memory.attachMemoryCard(0, root + ".ps2");
        }

        void schedulePendingDma()
        {
            if (!memory.hasDmaStart())
                return;
            while (const auto dma = memory.takeDmaStart())
            {
                pendingDmaInterrupts[dma->irq] = totalCycles + dma->delayCycles;
                earliestDmaInterrupt = std::min(earliestDmaInterrupt, totalCycles + dma->delayCycles);
            }
        }

        bool readRam(uint32_t address, void *destination, size_t size) const
        {
            return memory.readRam(address, destination, size);
        }

        bool writeRam(uint32_t address, const void *source, size_t size)
        {
            return memory.writeRam(address, source, size);
        }

        bool zeroRam(uint32_t address, size_t size)
        {
            return memory.zeroRam(address, size);
        }

        bool isHardwareAddress(uint32_t phys) const
        {
            return memory.isHardwareAddress(phys);
        }

        uint32_t allocate(uint32_t size, uint32_t alignment = 16u, std::optional<uint32_t> fixed = std::nullopt)
        {
            return memory.allocate(size, alignment, fixed);
        }

        bool freeAllocation(uint32_t address)
        {
            return memory.freeAllocation(address);
        }

        void log(LogLevel level, std::string_view text)
        {
            host.log(level, text);
        }

        bool checkInterrupt(CpuState &cpu)
        {
            const uint32_t status = cpu.cop0[12];
            if ((status & 1u) == 0u)
                return false;
            if ((status & 0x2u) != 0u)
                return false;
            const bool pending = memory.interruptControl() != 0u && (memory.interruptStatus() & memory.interruptMask()) != 0u;
            if (!pending)
                return false;
            cpu.cop0[13] |= 0x400u;
            cpuCore.raiseException(cpu, 0u, cpu.pc, false);
            return true;
        }

        unsigned reportedInetBackoffs = 0u;

        enum class ImportDisposition
        {
            Handled,
            JumpToGuest,
            Missing,
        };

        ImportDisposition dispatchImport(const IopImportCall &call, CpuState &cpu)
        {
            const uint32_t a0 = cpu.gpr[4];
            auto setV0 = [&](uint32_t value)
            {
                cpu.gpr[2] = value;
            };

            if (iequals(call.library, "sysmem") && sysmem.dispatchImport(call.ordinal, cpu))
            {
                if (std::getenv("TC4_TEST_ARCADE_IO") && call.ordinal == 4u && cpu.gpr[2] == 0u)
                    std::fprintf(stderr, "[TC4 IOP] allocation failed type=%u size=%u largest=%u caller=%08x\n",
                                 a0, cpu.gpr[5], memory.maxFreeMemory(), cpu.gpr[31]);
                if (std::getenv("TC4_TEST_ARCADE_IO") && call.ordinal == 4u &&
                    cpu.gpr[2] >= 0x172000u && cpu.gpr[5] >= 0x400u)
                    std::fprintf(stderr, "[TC4 IOP] tail alloc type=%u size=%u addr=%08x caller=%08x\n",
                                 a0, cpu.gpr[5], cpu.gpr[2], cpu.gpr[31]);
                return ImportDisposition::Handled;
            }

            if (iequals(call.library, "cdvdman") && call.ordinal == 22u)
            {
                // sceCdRI reads the i.Link identifier of this virtual board.
                constexpr uint8_t virtualId[] = {0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x01u};
                const bool valid = a0 && cpu.gpr[5] &&
                    IopMemory::physicalAddress(a0) <= IopMemory::RamSize - sizeof(virtualId) &&
                    IopMemory::physicalAddress(cpu.gpr[5]) <= IopMemory::RamSize - sizeof(uint32_t);
                if (valid)
                {
                    memory.writeRam(a0, virtualId, sizeof(virtualId));
                    memory.write32(cpu.gpr[5], 0u);
                }
                setV0(valid ? 1u : 0u);
                return ImportDisposition::Handled;
            }
            if (iequals(call.library, "cdvdman") && cdvd.dispatchImport(call.ordinal, cpu))
            {
                if (const auto callback = cdvd.takeCompletionCallback())
                {
                    pendingGuestCallbacks.emplace(
                        totalCycles + kCdvdCompletionCycles,
                        ScheduledGuestCallback{
                            callback->address,
                            callback->gp,
                            callback->reason,
                        });
                }
                return ImportDisposition::Handled;
            }

            if (iequals(call.library, "loadcore") && loadcore.dispatchImport(call.ordinal, cpu))
                return ImportDisposition::Handled;

            if (!kernel.inThread() && callDepth > 0u)
                waitOutsideThread(call.library, call.ordinal, cpu);

            if (iequals(call.library, "thbase") || iequals(call.library, "threadman"))
            {
                return kernel.dispatchThreadImport(call.ordinal, cpu, totalCycles)
                           ? ImportDisposition::Handled
                           : ImportDisposition::Missing;
            }
            if (iequals(call.library, "thmsgbx") && kernel.dispatchMailboxImport(call.ordinal, cpu))
                return ImportDisposition::Handled;
            if (iequals(call.library, "thsemap"))
            {
                return kernel.dispatchSemaphoreImport(call.ordinal, cpu)
                           ? ImportDisposition::Handled
                           : ImportDisposition::Missing;
            }
            if (iequals(call.library, "thevent"))
            {
                return kernel.dispatchEventImport(call.ordinal, cpu)
                           ? ImportDisposition::Handled
                           : ImportDisposition::Missing;
            }
            if (iequals(call.library, "sifcmd"))
            {
                return rpc.dispatchSifCmdImport(call.ordinal, cpu)
                           ? ImportDisposition::Handled
                           : ImportDisposition::Missing;
            }
            if (iequals(call.library, "intrman") && intrman.dispatchImport(call.ordinal, cpu, *this))
                return ImportDisposition::Handled;
            if (iequals(call.library, "secrman"))
            {
                if (call.ordinal == 20u && std::getenv("TC4_TRACE_SECRMAN"))
                {
                    static unsigned traces = 0u;
                    if (traces++ < 16u)
                        std::fprintf(stderr,
                                     "[TC4 SECRMAN] AuthDongle port=%08x slot=%08x cnum=%08x pc=%08x ra=%08x mc-handler=%08x gp=%08x\n",
                                     cpu.gpr[4], cpu.gpr[5], cpu.gpr[6], cpu.pc, cpu.gpr[31],
                                     secrMcCommandHandler.function, secrMcCommandHandler.gp);
                }
                switch (call.ordinal)
                {
                case 4: // SecrSetMcCommandHandler
                    secrMcCommandHandler = {a0, cpu.gpr[28]};
                    setV0(0);
                    return ImportDisposition::Handled;
                case 5: // SecrSetMcDevIDHandler
                    secrMcDevIdHandler = {a0, cpu.gpr[28]};
                    setV0(0);
                    return ImportDisposition::Handled;
                case 6: // SecrAuthCard(port, slot, cnum)
                    // Without the ROM's MagicGate keys the handshake cannot be replayed; the emulated
                    // card is genuine by construction, so report it authenticated as the BIOS would.
                    setV0(1);
                    return ImportDisposition::Handled;
                case 7: // SecrResetAuthCard
                    setV0(0);
                    return ImportDisposition::Handled;
                default:
                    break;
                }
            }
            if (iequals(call.library, "modload") && call.ordinal == 13u)
            {
                checkKelfPathCallback = {a0, cpu.gpr[28]};
                setV0(0);
                return ImportDisposition::Handled;
            }
            // A native IOMAN device table must receive its own driver registrations.
            // Before IOMAN starts, read the staged FPGA and JVS firmware from the card backend.
            if (iequals(call.library, "ioman") && call.version == 0x104u &&
                std::getenv("TC4_TEST_ARCADE_IO") &&
                imports.resolve(call.library, call.ordinal, call.version) == 0u &&
                ioman.dispatchCardFileImport(call.ordinal, cpu))
                return ImportDisposition::Handled;
            if (iequals(call.library, "ioman") &&
                !(std::getenv("TC4_TEST_ORIGINAL_FILEIO") &&
                  imports.resolve(call.library, call.ordinal, call.version) != 0u))
            {
                if (ioman.dispatchImport(call.ordinal, cpu, *this) ||
                    (call.version == 0x102u &&
                     imports.resolve(call.library, call.ordinal, call.version) == 0u &&
                     ioman.dispatchCardFileImport(call.ordinal, cpu)))
                    return ImportDisposition::Handled;
            }
            if (iequals(call.library, "mcman") && call.version == 0x203u && call.ordinal == 21u &&
                imports.resolve(call.library, call.ordinal, call.version) == 0u)
            {
                constexpr int32_t kNoCard = -13;
                const uint32_t slot = cpu.gpr[5];
                int32_t result = kNoCard;
                if (a0 < 2u && slot == 0u)
                {
                    // This folder-backed IOP mount is provisioned from a verified formatted card.
                    const auto path = host.translateGuestPath(
                        a0 == 0u ? "mc0:/.ps2x-mounted" : "mc1:/.ps2x-mounted");
                    if (!path.empty())
                    {
                        const uint64_t handle = host.openHostFile(path);
                        if (handle)
                        {
                            host.closeHostFile(handle);
                            result = 0;
                        }
                    }
                }
                if (lastMcDetect != result)
                {
                    std::ostringstream message;
                    message << "[IOP] McDetectCard2 port=" << a0 << " slot=" << slot
                            << " result=" << result;
                    log(LogLevel::Info, message.str());
                    lastMcDetect = result;
                }
                setV0(static_cast<uint32_t>(result));
                return ImportDisposition::Handled;
            }
            if (iequals(call.library, "sifman") && call.ordinal == 32u)
            {
                // sceSifSetDmaIntr(transfers, count, callback, argument): the copy is sceSifSetDma's,
                // and completion runs the callback as the SIF0 DMA interrupt would.
                const uint32_t callback = cpu.gpr[6];
                const uint32_t argument = cpu.gpr[7];
                (void)rpc.dispatchSifManImport(7u, cpu);
                if (cpu.gpr[2] != 0u && callback != 0u)
                {
                    pendingGuestCallbacks.emplace(totalCycles + kSifDmaCompletionCycles,
                                                  ScheduledGuestCallback{callback, cpu.gpr[28], argument});
                }
                return ImportDisposition::Handled;
            }
            if (iequals(call.library, "sifman"))
            {
                return rpc.dispatchSifManImport(call.ordinal, cpu)
                           ? ImportDisposition::Handled
                           : ImportDisposition::Missing;
            }
            if (iequals(call.library, "vblank") && vblank.dispatchImport(call.ordinal, cpu, totalCycles))
                return ImportDisposition::Handled;
            if (iequals(call.library, "timrman") && timrman.dispatchImport(call.ordinal, cpu, totalCycles))
                return ImportDisposition::Handled;
            if (iequals(call.library, "dmacman") && dmacman.dispatchImport(call.ordinal, cpu))
            {
                // A started channel (SIO2, SPU) queues its completion here, before the caller resumes.
                schedulePendingDma();
                return ImportDisposition::Handled;
            }
            if (iequals(call.library, "stdio") && stdio.dispatchImport(call.ordinal, cpu))
                return ImportDisposition::Handled;
            if (iequals(call.library, "sysclib"))
            {
                return sysclib.dispatchImport(call.ordinal, cpu)
                           ? ImportDisposition::Handled
                           : ImportDisposition::Missing;
            }
            if (iequals(call.library, "heaplib") && heaplib.dispatchImport(call.ordinal, cpu))
                return ImportDisposition::Handled;

            const uint32_t target = imports.resolve(call.library, call.ordinal, call.version);
            if (target == 0u && iequals(call.library, "sio2man") && call.version == 0x203u)
            {
                if (std::getenv("TC4_TRACE_SIO2"))
                {
                    static unsigned traces = 0u;
                    if (traces++ < 24u)
                        std::fprintf(stderr, "[TC4 SIO2] ordinal=%u pc=%08x a0=%08x\\n",
                                     call.ordinal, cpu.pc, a0);
                }
                switch (call.ordinal)
                {
                case 24u: // sio2_mc_transfer_init: transfers are synchronous in this HLE bridge.
                case 26u: // sio2_transfer_reset
                    setV0(0u);
                    return ImportDisposition::Handled;
                case 57u: // sio2_mtap_change_slot default callback
                {
                    const uint32_t args = IopMemory::physicalAddress(a0);
                    if (a0 == 0u || args > IopMemory::RamSize - 8u * sizeof(uint32_t))
                    {
                        setV0(0u);
                        return ImportDisposition::Handled;
                    }
                    int32_t sum = 0;
                    for (uint32_t i = 0u; i < 4u; ++i)
                    {
                        const int32_t slot = static_cast<int32_t>(memory.read32(args + i * 4u));
                        const int32_t changed = slot < 1 ? 1 : 0;
                        memory.write32(args + (i + 4u) * 4u, static_cast<uint32_t>(changed));
                        sum += changed;
                    }
                    setV0(sum == 4 ? 1u : 0u);
                    return ImportDisposition::Handled;
                }
                case 25u: // sio2_transfer
                {
                    constexpr uint32_t transferDataSize = 0x94u;
                    constexpr uint32_t maximumFifoBytes = 0x10000u;
                    const uint32_t data = IopMemory::physicalAddress(a0);
                    const auto validRange = [](uint32_t address, uint64_t size)
                    {
                        if (size == 0u)
                            return true;
                        if (address == 0u)
                            return false;
                        const uint32_t physical = IopMemory::physicalAddress(address);
                        return physical < IopMemory::RamSize && size <= IopMemory::RamSize - physical;
                    };
                    if (a0 == 0u || data > IopMemory::RamSize - transferDataSize)
                    {
                        setV0(0u);
                        return ImportDisposition::Handled;
                    }

                    const uint32_t inSize = memory.read32(data + 0x6Cu);
                    const uint32_t outSize = memory.read32(data + 0x70u);
                    const uint32_t inPointer = memory.read32(data + 0x74u);
                    const uint32_t outPointer = memory.read32(data + 0x78u);
                    const uint32_t inDmaPointer = memory.read32(data + 0x7Cu);
                    const uint32_t inDmaWords = memory.read32(data + 0x80u) & 0xFFFFu;
                    const uint32_t inDmaCount = memory.read32(data + 0x84u) & 0xFFFFu;
                    const uint32_t outDmaPointer = memory.read32(data + 0x88u);
                    const uint32_t outDmaWords = memory.read32(data + 0x8Cu) & 0xFFFFu;
                    const uint32_t outDmaCount = memory.read32(data + 0x90u) & 0xFFFFu;
                    const uint64_t inDmaBytes = 4ull * inDmaWords * std::max<uint32_t>(inDmaCount, 1u);
                    const uint64_t outDmaBytes = 4ull * outDmaWords * std::max<uint32_t>(outDmaCount, 1u);
                    if (inSize > maximumFifoBytes || outSize > maximumFifoBytes ||
                        !validRange(inPointer, inSize) || !validRange(outPointer, outSize) ||
                        (inDmaPointer != 0u && !validRange(inDmaPointer, inDmaBytes)) ||
                        (outDmaPointer != 0u && !validRange(outDmaPointer, outDmaBytes)))
                    {
                        setV0(0u);
                        return ImportDisposition::Handled;
                    }

                    constexpr uint32_t control = IopSio2::kBase + 0x68u;
                    memory.write32(control, memory.read32(control) | 0xCu);
                    for (uint32_t i = 0u; i < 4u; ++i)
                    {
                        memory.write32(IopSio2::kBase + 0x40u + i * 8u, memory.read32(data + 0x04u + i * 4u));
                        memory.write32(IopSio2::kBase + 0x44u + i * 8u, memory.read32(data + 0x14u + i * 4u));
                    }
                    for (uint32_t i = 0u; i < 16u; ++i)
                        memory.write32(IopSio2::kBase + i * 4u, memory.read32(data + 0x28u + i * 4u));
                    for (uint32_t i = 0u; i < inSize; ++i)
                        memory.write8(IopSio2::kDataIn, memory.read8(IopMemory::physicalAddress(inPointer) + i));

                    const auto startDma = [&](uint32_t channel, uint32_t address, uint32_t words, uint32_t count)
                    {
                        const uint32_t base = channel == 11u ? 0x1F801540u : 0x1F801550u;
                        memory.write32(base, IopMemory::physicalAddress(address) & 0x00FFFFFFu);
                        memory.write32(base + 4u, (count << 16u) | words);
                        memory.write32(base + 8u, 0x01000000u);
                    };
                    if (inDmaPointer != 0u)
                        startDma(11u, inDmaPointer, inDmaWords, inDmaCount);
                    if (outDmaPointer != 0u)
                        startDma(12u, outDmaPointer, outDmaWords, outDmaCount);
                    memory.write32(control, memory.read32(control) | 1u);
                    schedulePendingDma();

                    memory.write32(data, memory.read32(IopSio2::kBase + 0x6Cu));
                    memory.write32(data + 0x24u, memory.read32(IopSio2::kBase + 0x70u));
                    memory.write32(data + 0x68u, memory.read32(IopSio2::kBase + 0x74u));
                    for (uint32_t i = 0u; i < outSize; ++i)
                        memory.write8(IopMemory::physicalAddress(outPointer) + i, memory.read8(IopSio2::kDataOut));
                    setV0(1u);
                    return ImportDisposition::Handled;
                }
                default:
                    break;
                }
            }

            if (target == 0u && call.ordinal >= 4u && call.ordinal <= 7u && iequals(call.library, "acdev"))
            {
                // ACDEV wraps the two System 256 SSBUS delay registers. Keep
                // guest reads and writes in the same IOP MMIO register bank.
                constexpr uint32_t memoryDelay = 0x1F801418u;
                constexpr uint32_t ioDelay = 0x1F80141Cu;
                const uint32_t address = call.ordinal < 6u ? memoryDelay : ioDelay;
                if ((call.ordinal & 1u) == 0u)
                    memory.write32(address, a0);
                setV0(memory.read32(address));
                return ImportDisposition::Handled;
            }

            if ((iequals(call.library, "atad") || iequals(call.library, "acata")) &&
                std::getenv("TC4_TRACE_ATA"))
            {
                static unsigned traces = 0;
                if (traces++ < 64)
                {
                    std::ostringstream note;
                    note << "[TC4 ATA import] " << call.library << ":" << call.ordinal
                         << " pc=0x" << std::hex << cpu.pc << " target=0x" << target
                         << " a0=0x" << cpu.gpr[4] << " ra=0x" << cpu.gpr[31];
                    log(LogLevel::Info, note.str());
                }
            }

            if (target != 0u)
            {
                cpu.pc = target;
                cpu.branchPending = false;
                return ImportDisposition::JumpToGuest;
            }


            if (iequals(call.library, "inet") && (call.ordinal == 24u || call.ordinal == 39u) &&
                kernel.inThread() && std::getenv("TC4_TEST_INET_BACKOFF"))
            {
                if (reportedInetBackoffs++ < 4u)
                {
                    std::ostringstream note;
                    note << "[TC4 IOP] unavailable inet import " << call.ordinal
                         << ", err=-1, retry delay on priority " << kernel.currentPriority();
                    log(LogLevel::Warning, note.str());
                }
                constexpr uint64_t kUnavailableDeviceRetryCycles = 1'000'000u;
                kernel.delayCurrentUntil(totalCycles + kUnavailableDeviceRetryCycles, cpu);
                setV0(static_cast<uint32_t>(-1));
                return ImportDisposition::Handled;
            }

            std::ostringstream out;
            out << "[IOP] unhandled import " << call.library << ':' << call.ordinal
                << " version=0x" << std::hex << call.version << " pc=0x" << cpu.pc;
            log(LogLevel::Warning, out.str());
            setV0(0);
            return ImportDisposition::Missing;
        }

        bool step(CpuState &cpu)
        {
            if (cpu.stopped)
                return false;
            if (cpu.pc == kThreadReturnSentinel || cpu.pc == kCallReturnSentinel)
            {
                cpu.stopped = true;
                return false;
            }
            if (physicalAddress(cpu.pc) >= kRamSize)
            {
                std::ostringstream out;
                out << "[IOP] execution outside RAM pc=0x" << std::hex << cpu.pc;
                log(LogLevel::Error, out.str());
                cpu.stopped = true;
                return false;
            }
            if (checkInterrupt(cpu))
                return true;

            // Import stubs are 'jr ra' followed by the ordinal; skip the registry for every other instruction.
            constexpr uint32_t kJrRa = 0x03E00008u;
            const uint32_t instruction = memory.read32(cpu.pc);
            // The trace address is fixed at startup. Avoid a CRT environment
            // lookup and lock on every emulated IOP instruction.
            static const auto tracePc = []() -> std::optional<uint32_t> {
                if (const char *value = std::getenv("TC4_TRACE_IOP_PC"))
                    return static_cast<uint32_t>(std::strtoul(value, nullptr, 0));
                return std::nullopt;
            }();
            if (tracePc)
            {
                const uint32_t target = *tracePc;
                static unsigned traces = 0u;
                if (traces < 180u && cpu.pc >= target - 0x20u && cpu.pc <= target + 0x20u)
                {
                    std::fprintf(stderr,
                                 "[TC4 IOP PC] cycle=%llu pc=%08x ins=%08x ra=%08x sp=%08x gp=%08x v0=%08x a0=%08x a1=%08x a2=%08x a3=%08x t0=%08x t1=%08x t2=%08x t3=%08x s0=%08x s1=%08x s2=%08x s3=%08x\n",
                                 static_cast<unsigned long long>(totalCycles), cpu.pc, instruction,
                                 cpu.gpr[31], cpu.gpr[29], cpu.gpr[28], cpu.gpr[2], cpu.gpr[4], cpu.gpr[5],
                                 cpu.gpr[6], cpu.gpr[7], cpu.gpr[8], cpu.gpr[9], cpu.gpr[10], cpu.gpr[11],
                                 cpu.gpr[16], cpu.gpr[17], cpu.gpr[18], cpu.gpr[19]);
                    ++traces;
                }
            }
            if (instruction == kJrRa)
            {
                if (const auto import = imports.decode(cpu.pc))
                {
                    const ImportDisposition disposition = dispatchImport(*import, cpu);
                    ++totalInstructions;
                    ++totalCycles;
                    if (disposition == ImportDisposition::JumpToGuest)
                        return true;
                    cpu.pc = cpu.gpr[31];
                    cpu.branchPending = false;
                    return !cpu.stopped;
                }
            }

            const bool running = cpuCore.executeInstruction(cpu, instruction);
            schedulePendingDma();
            ++totalInstructions;
            ++totalCycles;
            return running;
        }

        uint32_t runCpu(CpuState &cpu, uint32_t instructionBudget)
        {
            CpuState *previous = activeCpu;
            activeCpu = &cpu;
            const uint64_t start = totalInstructions;
            while (!cpu.stopped && !cpu.yielded && totalInstructions - start < instructionBudget)
            {
                if (!step(cpu))
                    break;
                if (!servicingDmaInterrupts && totalCycles >= earliestDmaInterrupt)
                    servicePendingDmaInterrupts();
                if (!servicingGuestCallbacks && !pendingGuestCallbacks.empty())
                    servicePendingGuestCallbacks();
            }
            activeCpu = previous;
            return static_cast<uint32_t>(totalInstructions - start);
        }

        uint32_t callFunction(uint32_t address,
                              uint32_t a0,
                              uint32_t a1,
                              uint32_t a2,
                              uint32_t a3,
                              uint32_t gp,
                              uint32_t budget = kMaxCallInstructions)
        {
            struct CallDepthGuard
            {
                uint32_t &depth;
                ~CallDepthGuard() { --depth; }
            };

            const uint32_t depth = callDepth++;
            const CallDepthGuard depthGuard{callDepth};
            CpuState cpu{};
            cpu.pc = address;
            cpu.gpr[4] = a0;
            cpu.gpr[5] = a1;
            cpu.gpr[6] = a2;
            cpu.gpr[7] = a3;
            cpu.gpr[28] = gp;
            if (depth < kCallStackCapacity)
            {
                const uint32_t stackTop = kCallStackLimit - depth * kCallStackSize;
                cpu.gpr[29] = stackTop - 32u;
            }
            else if (activeCpu && activeCpu->gpr[29] > kCallStackBase + kStackGuardBytes)
            {
                // Extremely deep re-entrancy borrows unused space below the
                // suspended caller's live frame. Stack growth remains away
                // from the caller, so its saved registers stay intact.
                cpu.gpr[29] = (activeCpu->gpr[29] - kStackGuardBytes) & ~15u;
            }
            else
            {
                cpu.gpr[29] = kCallStackBase - 32u;
            }
            cpu.gpr[31] = kCallReturnSentinel;
            runCpu(cpu, budget);
            return cpu.gpr[2];
        }

        // Module startup and file I/O may sleep while an ATA worker owns the bus.
        uint32_t callStorageThread(uint32_t address, uint32_t a0, uint32_t a1,
                                   uint32_t a2, uint32_t priority, uint32_t gp)
        {
            constexpr uint32_t argsSize = 5u * sizeof(uint32_t);
            constexpr uint32_t stackSize = 0x3000u;
            const uint32_t args = allocate(argsSize);
            if (!args)
                return static_cast<uint32_t>(-12);
            memory.write32(args + 0u, 0x02000000u);
            memory.write32(args + 4u, 0u);
            memory.write32(args + 8u, address);
            memory.write32(args + 12u, stackSize);
            memory.write32(args + 16u, priority);
            CpuState threadCall{};
            threadCall.gpr[4] = args;
            (void)kernel.dispatchThreadImport(4u, threadCall, totalCycles);
            (void)freeAllocation(args);
            const auto tid = static_cast<int32_t>(threadCall.gpr[2]);
            if (tid <= 0)
                return static_cast<uint32_t>(-12);
            threadCall.gpr[4] = static_cast<uint32_t>(tid);
            threadCall.gpr[5] = a0;
            threadCall.gpr[6] = a1;
            threadCall.gpr[28] = gp;
            (void)kernel.dispatchThreadImport(7u, threadCall, totalCycles);

            uint32_t result = static_cast<uint32_t>(-116);
            const uint64_t deadline = totalCycles + kIopClockHz;
            bool first = true;
            while (totalCycles < deadline)
            {
                advanceSpu2();
                servicePendingDmaInterrupts();
                servicePendingGuestCallbacks();
                timrman.serviceDue(totalCycles, *this);
                vblank.serviceDue(totalCycles, *this);
                IopThread *next = kernel.beginNextReady(totalCycles);
                if (!next)
                {
                    totalCycles += 256u;
                    continue;
                }
                const bool caller = next->id == tid;
                if (caller && first)
                {
                    first = false;
                    next->cpu.gpr[6] = a2;
                }
                const uint64_t before = totalCycles;
                runCpu(next->cpu, kDefaultSlice);
                const bool finished = caller && (next->cpu.pc == kThreadReturnSentinel || next->cpu.stopped);
                if (finished)
                    result = next->cpu.gpr[2];
                kernel.endTimeslice(*next, kThreadReturnSentinel);
                if (finished)
                    break;
                if (totalCycles == before)
                    ++totalCycles;
            }
            (void)kernel.dispatchThreadImport(5u, threadCall, totalCycles);
            if (static_cast<int32_t>(result) == -116)
                log(LogLevel::Warning, "[TC4 ATA] IOP storage call timed out");
            return result;
        }

        uint32_t executeGuestFunction(uint32_t address,
                                      uint32_t a0,
                                      uint32_t a1,
                                      uint32_t a2,
                                      uint32_t a3,
                                      uint32_t gp) override
        {
            return callFunction(address, a0, a1, a2, a3, gp);
        }

        uint32_t executeGuestFunctionWithBudget(uint32_t address,
                                                uint32_t a0,
                                                uint32_t a1,
                                                uint32_t a2,
                                                uint32_t a3,
                                                uint32_t gp,
                                                uint32_t instructionBudget) override
        {
            return callFunction(address, a0, a1, a2, a3, gp, instructionBudget);
        }

        // Not that good to use exception handling for control flow but will do for now
        void servicePendingDmaInterrupts()
        {
            if (servicingDmaInterrupts || pendingDmaInterrupts.empty())
                return;

            servicingDmaInterrupts = true;

            std::vector<int> completed;
            earliestDmaInterrupt = UINT64_MAX;
            for (auto it = pendingDmaInterrupts.begin(); it != pendingDmaInterrupts.end();)
            {
                if (it->second > totalCycles)
                {
                    earliestDmaInterrupt = std::min(earliestDmaInterrupt, it->second);
                    ++it;
                    continue;
                }
                completed.push_back(it->first);
                it = pendingDmaInterrupts.erase(it);
            }
            try
            {
                for (const int irq : completed)
                    (void)intrman.dispatchInterrupt(irq, *this);
            }
            catch (...)
            {
                servicingDmaInterrupts = false;
                throw;
            }
            servicingDmaInterrupts = false;
        }

        void servicePendingGuestCallbacks()
        {
            if (servicingGuestCallbacks || pendingGuestCallbacks.empty())
                return;

            std::vector<ScheduledGuestCallback> callbacks;
            for (auto it = pendingGuestCallbacks.begin(); it != pendingGuestCallbacks.end();)
            {
                if (it->first > totalCycles)
                    break;
                callbacks.push_back(it->second);
                it = pendingGuestCallbacks.erase(it);
            }
            if (callbacks.empty())
                return;

            servicingGuestCallbacks = true;
            try
            {
                for (const ScheduledGuestCallback &callback : callbacks)
                {
                    if (callback.function != 0u)
                    {
                        (void)callFunction(callback.function,
                                           callback.argument,
                                           0u,
                                           0u,
                                           0u,
                                           callback.gp,
                                           100000u);
                    }
                }
            }
            catch (...)
            {
                servicingGuestCallbacks = false;
                throw;
            }
            servicingGuestCallbacks = false;
        }

        void runCycles(uint64_t cycles) noexcept
        {
            try
            {
                const uint64_t target = totalCycles + cycles;
                while (totalCycles < target)
                {
                    advanceSpu2();
                    servicePendingDmaInterrupts();
                    servicePendingGuestCallbacks();
                    timrman.serviceDue(totalCycles, *this);
                    vblank.serviceDue(totalCycles, *this);
                    IopThread *next = kernel.beginNextReady(totalCycles);
                    if (!next)
                    {
                        uint64_t nextWake = kernel.nextWakeCycle(target);
                        for (const auto &[irq, completionCycle] : pendingDmaInterrupts)
                            nextWake = std::min(nextWake, completionCycle);
                        if (!pendingGuestCallbacks.empty())
                            nextWake = std::min(nextWake, pendingGuestCallbacks.begin()->first);
                        nextWake = timrman.nextEventCycle(nextWake);
                        nextWake = vblank.nextEventCycle(nextWake);
                        // AutoDMA completions fall on SPU2 block boundaries; sleeping past them starves streams.
                        nextWake = std::min(nextWake, spu2Cycle + static_cast<uint64_t>(memory.spu2FramesUntilBlock()) * spuCyclesPerSample);
                        totalCycles = std::max(totalCycles + 1u, std::min(target, nextWake));
                        continue;
                    }
                    const uint64_t before = totalCycles;
                    runCpu(next->cpu, static_cast<uint32_t>(std::min<uint64_t>(kDefaultSlice, target - totalCycles)));
                    kernel.endTimeslice(*next, kThreadReturnSentinel);
                    if (totalCycles == before)
                        ++totalCycles;
                }
            }
            catch (...)
            {
                // Runtime scheduling must never throw through EeScheduler::accountCycles().
            }
        }

        // RPC handlers run synchronously, outside any IOP thread, so a blocking wait cannot park them. The
        // real server thread would sleep while the rest of the IOP keeps running, so do exactly that here:
        // run other threads, timers and interrupts until the wait can be satisfied.
        void waitOutsideThread(std::string_view library, uint16_t ordinal, const CpuState &cpu)
        {
            constexpr uint64_t kSliceCycles = 2048u;
            constexpr uint64_t kGiveUpCycles = kIopClockHz; // a second of IOP time; then fall back to not blocking
            std::function<bool()> ready;
            uint64_t wakeCycle = 0u;
            if (iequals(library, "thevent") && ordinal == 10u) // WaitEventFlag
                ready = [&, id = static_cast<int>(cpu.gpr[4]), bits = cpu.gpr[5], mode = cpu.gpr[6]]()
                { return kernel.eventFlagReady(id, bits, mode); };
            else if (iequals(library, "thsemap") && ordinal == 8u) // WaitSema
                ready = [&, id = static_cast<int>(cpu.gpr[4])]()
                { return kernel.semaphoreReady(id); };
            else if ((iequals(library, "thbase") || iequals(library, "threadman")) && ordinal == 33u) // DelayThread
            {
                wakeCycle = totalCycles + (static_cast<uint64_t>(cpu.gpr[4]) * kIopClockHz + 999'999ull) / 1'000'000ull;
                ready = [&]()
                { return totalCycles >= wakeCycle; };
            }
            else
                return;

            // The waiting handler's instruction budget must not be spent by the code that runs meanwhile.
            const uint64_t instructionsBefore = totalInstructions;
            const uint64_t giveUp = totalCycles + kGiveUpCycles;
            while (!ready() && totalCycles < giveUp)
                runCycles(wakeCycle != 0u ? std::min(kSliceCycles, std::max<uint64_t>(wakeCycle - totalCycles, 1u)) : kSliceCycles);
            totalInstructions = instructionsBefore;
        }

        // The handler stands in for the server's own thread, which only gets the CPU once every ready
        // thread that outranks it has blocked. Running it at once lets a stop request tear down objects
        // a more urgent thread is still iterating (CRI's PSM thread then calls through a freed vtable).
        RpcResult handleRpc(const RpcRequest &request)
        {
            const int priority = rpc.serverPriority(request.sid);
            // The request arrives as a SIF interrupt, so a thread stopped inside CpuSuspendIntr also keeps the
            // server out until it re-enables interrupts, whatever its priority.
            const auto mustWait = [&]()
            { return kernel.hasCriticalSectionInProgress() || (priority >= 0 && kernel.hasReadyAtOrAbove(priority)); };
            constexpr uint64_t kSliceCycles = 2048u;
            const uint64_t giveUp = totalCycles + kIopClockHz; // a busy-looping thread must not hang the EE
            while (mustWait() && totalCycles < giveUp)
                runCycles(kSliceCycles);
            return rpc.handleRpc(request, *this);
        }

        void advanceSpu2()
        {
            const size_t flushFrames = super256 ? 768u : 512u;
            while (totalCycles - spu2Cycle >= spuCyclesPerSample)
            {
                const uint64_t due = (totalCycles - spu2Cycle) / spuCyclesPerSample;
                // Stop at each AutoDMA block so a completion IRQ can restart the stream before the next pull.
                const uint32_t frames = static_cast<uint32_t>(std::min<uint64_t>(due, memory.spu2FramesUntilBlock()));
                memory.mixSpu2(frames, spu2Output);
                spu2Cycle += static_cast<uint64_t>(frames) * spuCyclesPerSample;
                schedulePendingDma();
                servicePendingDmaInterrupts();
                if (spu2Output.size() >= flushFrames * 2u)
                {
                    if (super256)
                    {
                        const auto &pcm = spuRate.convert(spu2Output);
                        host.audioOutput(pcm.data(), pcm.size() / 2u);
                    }
                    else
                        host.audioOutput(spu2Output.data(), spu2Output.size() / 2u);
                    spu2Output.clear();
                }
            }
        }

        // Disc modules are loaded from anonymous buffers; their export table names what they are.
        std::string exportedLibraryName(const Module &module) const
        {
            constexpr uint32_t kExportMagic = 0x41C00000u;
            for (uint32_t address = module.base; address + 20u <= module.base + module.size; address += 4u)
            {
                if (memory.read32(address) != kExportMagic)
                    continue;
                std::string name;
                for (uint32_t i = 0; i < 8u; ++i)
                {
                    const char c = static_cast<char>(memory.read8(address + 12u + i));
                    if (c == '\0')
                        break;
                    name.push_back(c);
                }
                return name;
            }
            return {};
        }

        ModuleLoadResult loadImage(std::string path, std::span<const uint8_t> image, const void *arguments, uint32_t argumentSize)
        {
            ModuleLoadResult result{true, -1, -1};
            const IopImageLoadResult loaded = IopModuleLoader::load(image, memory);
            if (!loaded)
            {
                if (loaded.error == IopImageLoadError::InvalidElf)
                    log(LogLevel::Error, "[IOP] rejected invalid/non-MIPS IRX ELF");
                else if (loaded.error == IopImageLoadError::ArenaExhausted)
                    log(LogLevel::Error, "[IOP] module arena exhausted");
                return result;
            }
            if (!loaded.relocationsComplete)
                log(LogLevel::Warning, "[IOP] one or more IRX relocations were unsupported");
            imports.forgetDecodedStubs();

            Module module;
            module.id = nextModuleId++;
            module.path = std::move(path);
            const size_t slash = module.path.find_last_of("/\\:");
            module.name = slash == std::string::npos ? module.path : module.path.substr(slash + 1u);
            module.base = loaded.base;
            module.size = loaded.size;
            module.entry = loaded.entry;
            module.gp = loaded.gp;
            module.reserved = loaded.reserved;

            if (iequals(module.name, "ACJVE.IRX") && module.size >= 0x7B8u &&
                memory.read32(module.base + 0x790u) == 0x00139100u &&
                memory.read32(module.base + 0x794u) == 0x00112840u &&
                memory.read32(module.base + 0x798u) == 0x02452821u &&
                memory.read32(module.base + 0x79Cu) == 0x24A50900u &&
                memory.read32(module.base + 0x7B4u) == 0x00111100u)
            {
                // ACJVE lays out two arrays of 16-byte requests, but its allocation
                // counts only two bytes per entry. Keep the JVS read buffer inside
                // its allocation so polling cannot overwrite the next IOP heap block.
                memory.write32(module.base + 0x794u, 0x00112940u); // sll a1, s1, 5
            }

            // Module entries take (argc, argv); drivers such as CRI ADX read their configuration
            // ("spucore=1", thread priorities) from argv and silently fall back to defaults otherwise.
            const std::span<const uint8_t> rawArguments(static_cast<const uint8_t *>(arguments),
                                                        arguments ? argumentSize : 0u);
            uint32_t argc = 0u;
            const size_t argvBytes = IopModuleLoader::buildStartArguments(module.name, rawArguments, 0u, argc).size();
            uint32_t args = allocate(static_cast<uint32_t>(argvBytes), 16u);
            if (args)
            {
                const std::vector<uint8_t> argv = IopModuleLoader::buildStartArguments(module.name, rawArguments, args, argc);
                writeRam(args, argv.data(), argv.size());
            }
            else
            {
                argc = 0u;
            }
            const bool fpgaModule = module.path == "host:arcade-boot/ACLOCORE.IRX";
            if (fpgaModule)
            {
                memory.enableSystem246();
                std::vector<uint8_t> sram;
                if (IopModuleLoader::readWholeHostFile(host, "host:arcade-boot/SRAM.bin", sram) &&
                    memory.loadArcadeSram(sram))
                    log(LogLevel::Info, "[IOP] mounted a working copy of the arcade SRAM");
                memory.mountArcadeSramSave();
            }
            // ACLOCORE sends the bitstream one bit at a time through the FPGA's clock register.
            // The original HDD driver queues ATA work from its startup function.
            const uint32_t startResult = std::search(image.begin(), image.end(), "hdd: max open", "hdd: max open" + 13) != image.end()
                ? callStorageThread(module.entry, argc, args, 0u, 0x58u, module.gp)
                : callFunction(module.entry, argc, args, 0u, 0u, module.gp,
                               fpgaModule ? 20'000'000u : kMaxCallInstructions);
            if (fpgaModule)
            {
                std::ostringstream fpga;
                fpga << "[IOP] System 246 FPGA program " << (memory.fpgaProgrammed() ? "finished" : "incomplete")
                     << ", clock edges=" << memory.fpgaClockEdges();
                log(LogLevel::Info, fpga.str());
            }
            if (args)
                freeAllocation(args);
            module.resident = startResult == 0u || startResult == 2u;
            result.moduleId = module.id;
            result.startResult = static_cast<int32_t>(startResult);
            modules[module.id] = std::move(module);

            std::ostringstream out;
            out << "[IOP] loaded IRX id=" << result.moduleId
                << " entry=0x" << std::hex << modules[result.moduleId].entry
                << " base=0x" << modules[result.moduleId].base
                << " start=" << std::dec << result.startResult;
            if (std::getenv("TC4_TRACE_IOP_LOAD"))
                out << " path=\"" << modules[result.moduleId].path << '"';
            if (std::getenv("TC4_TRACE_IOP_LOAD") && result.moduleId == 33 && modules[result.moduleId].size != 0u)
            {
                std::vector<uint8_t> image(modules[result.moduleId].size);
                if (memory.readRam(modules[result.moduleId].base, image.data(), image.size()))
                {
                    if (FILE *dump = std::fopen("iop-module-33-r6.bin", "wb"))
                    {
                        std::fwrite(image.data(), 1u, image.size(), dump);
                        std::fclose(dump);
                    }
                }
            }
            if (const std::string library = exportedLibraryName(modules[result.moduleId]); !library.empty())
                out << " exports=" << library;
            if (argc > 1u)
            {
                out << " args=\"";
                for (const uint8_t c : rawArguments)
                    out << (c == 0u ? ' ' : static_cast<char>(c));
                out << '"';
            }
            log(LogLevel::Info, out.str());
            return result;
        }

        ModuleLoadResult loadModule(std::string_view path, const void *arguments, uint32_t argumentSize)
        {
            std::vector<uint8_t> image;
            if (!IopModuleLoader::readWholeHostFile(host, path, image))
            {
                log(LogLevel::Warning, std::string("[IOP] failed to open IRX '") + std::string(path) + "'");
                return {true, -1, -1};
            }
            return loadImage(std::string(path), image, arguments, argumentSize);
        }

        ModuleLoadResult loadModuleBuffer(uint32_t guestAddress, const void *arguments, uint32_t argumentSize)
        {
            std::vector<uint8_t> image;
            // sceSifLoadModuleBuffer takes an IOP address the EE filled with sceSifSetDma;
            // EE memory remains a fallback for hosts that stage the image there.
            if (!IopModuleLoader::readElfFromIopRam(memory, guestAddress, image) &&
                !IopModuleLoader::readElfFromGuest(host, guestAddress, image))
            {
                std::ostringstream out;
                out << "[IOP] no ELF image at buffer 0x" << std::hex << guestAddress << " in IOP or EE memory";
                log(LogLevel::Warning, out.str());
                return {true, -1, -1};
            }
            std::ostringstream tag;
            tag << "buffer@0x" << std::hex << guestAddress;
            return loadImage(tag.str(), image, arguments, argumentSize);
        }

        bool stopModule(int32_t moduleId, int32_t *result)
        {
            auto it = modules.find(moduleId);
            if (it == modules.end())
                return false;
            // A removable IRX normally exposes a stop entry through module metadata. We do not guess it; terminate owned execution and release the image cleanly.
            kernel.terminateThreadsInRange(it->second.base, it->second.size);
            rpc.removeServersInRange(it->second.base, it->second.size);
            vblank.removeHandlersInRange(it->second.base, it->second.size);
            imports.eraseRange(it->second.base, it->second.size);
            if (it->second.reserved)
                (void)memory.freeAllocation(it->second.base);
            modules.erase(it);
            kernel.cleanupDeadThreads();
            if (result)
                *result = 0;
            return true;
        }

        IopHost &host;
        std::optional<int32_t> lastMcDetect;
        IopMemory memory;
        IopSysmem sysmem;
        IopKernel kernel;
        IopCdvd cdvd;
        IopVblank vblank;
        IopRpcBridge rpc;
        IopSysclib sysclib;
        IopStdio stdio;
        IopHeaplib heaplib;
        IopIntrman intrman;
        IopDmacman dmacman;
        IopTimrman timrman;
        IopIoman ioman;
        IopCpuCore cpuCore;
        IopImportRegistry imports;
        IopLoadcore loadcore;
        std::map<int, Module> modules;
        std::map<int, uint64_t> pendingDmaInterrupts;
        // Never later than the earliest entry above, so the per-instruction check can skip the map walk.
        uint64_t earliestDmaInterrupt = UINT64_MAX;
        std::multimap<uint64_t, ScheduledGuestCallback> pendingGuestCallbacks;
        uint32_t nextModuleId = 1;
        uint64_t totalCycles = 0;
        // TC4 streams and SPU voices use a 72 kHz clock. Schedule AutoDMA
        // on the same clock, converting only the final stereo mix for the host.
        static_assert(kIopClockHz % tc4::SpuRate::sourceHz == 0);
        const bool super256 = std::getenv("TC4_SUPER_SYSTEM256") != nullptr;
        const uint32_t spuCyclesPerSample = super256 ? kIopClockHz / tc4::SpuRate::sourceHz : IopSpu2::kCyclesPerSample;
        tc4::SpuRate spuRate;
        uint64_t spu2Cycle = 0;
        std::vector<int16_t> spu2Output;
        uint64_t totalInstructions = 0;
        uint64_t eeCycleCarry = 0;
        CpuState *activeCpu = nullptr;
        std::string lastError;
        bool servicingDmaInterrupts = false;
        bool servicingGuestCallbacks = false;
        uint32_t callDepth = 0u;
        GuestCallback secrMcCommandHandler;
        GuestCallback secrMcDevIdHandler;
        GuestCallback checkKelfPathCallback;
    };

    IopEmulator::IopEmulator(IopHost &host)
        : m_impl(std::make_unique<Impl>(host))
    {
    }

    IopEmulator::~IopEmulator() = default;

    void IopEmulator::reset()
    {
        m_impl->reset();
    }

    ModuleLoadResult IopEmulator::loadModule(std::string_view path, const void *arguments, uint32_t argumentSize)
    {
        return m_impl->loadModule(path, arguments, argumentSize);
    }

    ModuleLoadResult IopEmulator::loadModuleBuffer(uint32_t guestAddress, const void *arguments, uint32_t argumentSize)
    {
        return m_impl->loadModuleBuffer(guestAddress, arguments, argumentSize);
    }

    bool IopEmulator::stopModule(int32_t moduleId, int32_t *result)
    {
        return m_impl->stopModule(moduleId, result);
    }

    int32_t IopEmulator::findModuleByAddress(uint32_t address) const noexcept
    {
        const uint32_t phys = address & 0x1FFFFFFFu;
        for (const auto &[id, module] : m_impl->modules)
        {
            if (phys >= module.base && phys - module.base < module.size)
                return id;
        }
        return -1;
    }

    void IopEmulator::runEeCycles(uint64_t eeCycles) noexcept
    {
        const uint64_t total = m_impl->eeCycleCarry + eeCycles;
        const uint64_t iopCycles = total / 8u;
        m_impl->eeCycleCarry = total % 8u;
        if (iopCycles)
            m_impl->runCycles(iopCycles);
    }

    RpcResult IopEmulator::handleRpc(const RpcRequest &request)
    {
        return m_impl->handleRpc(request);
    }

    bool IopEmulator::hasRpcServer(uint32_t sid) const noexcept
    {
        return m_impl->rpc.hasServer(sid);
    }

    void IopEmulator::onSifTransfer(const SifTransfer &transfer)
    {
        if (transfer.kind == tc4::sifCommandTransfer)
            m_impl->rpc.receiveSifCommand(transfer, *m_impl);
        else
            m_impl->rpc.onSifTransfer(transfer);
    }

    uint32_t IopEmulator::allocateMemory(uint32_t size, uint32_t alignment)
    {
        return m_impl->memory.allocate(size, alignment);
    }

    bool IopEmulator::freeMemory(uint32_t address)
    {
        return m_impl->memory.freeAllocation(address);
    }

    void IopEmulator::setArcadeControls(const ArcadeGuns &guns, uint32_t insertedCoins) noexcept
    {
        m_impl->memory.setArcadeControls(guns, insertedCoins);
    }

    bool IopEmulator::readMemory(uint32_t address, void *destination, size_t size) const
    {
        return isMemoryRange(address, size) &&
               m_impl->memory.readRam(address, destination, size);
    }

    bool IopEmulator::writeMemory(uint32_t address, const void *source, size_t size)
    {
        return isMemoryRange(address, size) &&
               m_impl->memory.writeRam(address, source, size);
    }

    bool IopEmulator::zeroMemory(uint32_t address, size_t size)
    {
        return isMemoryRange(address, size) &&
               m_impl->memory.zeroRam(address, size);
    }

    bool IopEmulator::isMemoryRange(uint32_t address, size_t size) const
    {
        const bool physicalSegment = address < IopMemory::RamSize;
        const bool cachedSegment = address >= 0x80000000u && address < 0x80200000u;
        const bool uncachedSegment = address >= 0xA0000000u && address < 0xA0200000u;
        if (!physicalSegment && !cachedSegment && !uncachedSegment)
            return false;
        const uint32_t physical = IopMemory::physicalAddress(address);
        return physical <= IopMemory::RamSize && size <= IopMemory::RamSize - physical;
    }

    uint64_t IopEmulator::cycles() const noexcept
    {
        return m_impl->totalCycles;
    }

    uint64_t IopEmulator::instructions() const noexcept
    {
        return m_impl->totalInstructions;
    }

    uint32_t IopEmulator::loadedModuleCount() const noexcept
    {
        return static_cast<uint32_t>(m_impl->modules.size());
    }

    uint32_t IopEmulator::threadCount() const noexcept
    {
        return static_cast<uint32_t>(m_impl->kernel.threadCount());
    }

    uint32_t IopEmulator::rpcServerCount() const noexcept
    {
        return static_cast<uint32_t>(m_impl->rpc.serverCount());
    }

}
