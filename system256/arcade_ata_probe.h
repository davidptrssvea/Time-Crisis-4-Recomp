#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace tc4probe
{
constexpr uint32_t ataBase = 0x16000000u;
constexpr uint32_t alternateStatus = 0x16160000u;
constexpr uint32_t interruptCause = 0x1241C000u;
constexpr uint32_t acknowledgeInterrupt = 0x13000000u;
constexpr uint16_t ataCause = 0x8000u;
constexpr int arcadeInterrupt = 13;

constexpr uint32_t dev9Base = 0x10000000u;
constexpr uint32_t dev9AtaBase = dev9Base + 0x40u;
inline uint32_t dev9AtaAlias(uint32_t address)
{
    if (address == dev9AtaBase + 0x1cu)
        return alternateStatus;
    if (address >= dev9AtaBase && address <= dev9AtaBase + 14u && (address & 1u) == 0u)
        return ataBase + (address - dev9AtaBase) * 0x8000u;
    return address;
}
inline bool isRegister(uint32_t address)
{
    return address == alternateStatus ||
           (address >= ataBase && address <= ataBase + 0x70000u && (address & 0xFFFFu) == 0);
}

// A read-only ATA task file for the boot probe. The block image remains a CHD.
class AtaDisk
{
    using Open = int (*)(const char*, int, void*, void**);
    using Read = int (*)(void*, uint32_t, void*);
    using Close = void (*)(void*);
    HMODULE library = nullptr;
    void* disk = nullptr;
    Read readHunk = nullptr;
    Close closeDisk = nullptr;
    std::array<uint8_t, 8> registers{};
    std::vector<uint8_t> transfer;
    uint64_t sectors = 0;
    uint32_t hunkBytes = 0;
    size_t cursor = 0;
    uint8_t status = 0x50, error = 0;
    unsigned busyReads = 0;
    uint8_t control = 0;
    bool interruptPending = false;
    enum class Dma { None, Read, Write };
    Dma pendingDma = Dma::None;
    uint64_t writeLba = 0;
    static constexpr size_t sectorBytes = 512u;
    std::unordered_map<uint64_t, std::array<uint8_t, sectorBytes>> writeOverlay;
    std::vector<uint8_t> hunkCache;
    std::vector<uint32_t> cachedHunks;
    uint64_t readRequests = 0;
    uint64_t cacheHits = 0;
    uint64_t cacheMisses = 0;
    const bool trace = std::getenv("TC4_TRACE_ATA") != nullptr;
    const bool perf = std::getenv("PS2X_PERF_LOG") != nullptr;

    static uint64_t bigEndian(const uint8_t* bytes, unsigned count)
    {
        uint64_t value = 0;
        for (unsigned i = 0; i < count; ++i)
            value = (value << 8) | bytes[i];
        return value;
    }

    void logReadStats() const
    {
        std::fprintf(stderr, "[TC4 CHD] reads=%llu cache_hits=%llu cache_misses=%llu\n",
                     static_cast<unsigned long long>(readRequests), static_cast<unsigned long long>(cacheHits),
                     static_cast<unsigned long long>(cacheMisses));
    }

    void fail()
    {
        transfer.clear();
        cursor = 0;
        pendingDma = Dma::None;
        status = 0x51;
        error = 0x04;
    }

    void refresh()
    {
        transfer.clear();
        cursor = 0;
        pendingDma = Dma::None;
        status = 0x50;
        error = 0;
    }

    void identify()
    {
        transfer.assign(512, 0);
        const auto word = [&](size_t i, uint16_t value) {
            transfer[2*i] = static_cast<uint8_t>(value);
            transfer[2*i + 1] = static_cast<uint8_t>(value >> 8);
        };
        word(0, 0x0040);
        word(1, 12500);
        word(3, 13);
        word(6, 56);
        word(49, 0x0200); // LBA access
        word(53, 1);
        word(60, static_cast<uint16_t>(sectors));
        word(61, static_cast<uint16_t>(sectors >> 16));
        status = 0x58;
    }

    std::optional<uint64_t> taskLba() const
    {
        const auto head = registers[6] & 15u;
        uint64_t lba;
        if (registers[6] & 0x40)
            lba = static_cast<uint64_t>(head) << 24 | static_cast<uint64_t>(registers[5]) << 16 |
                  static_cast<uint64_t>(registers[4]) << 8 | registers[3];
        else
        {
            if (registers[3] == 0 || registers[3] > 56 || head >= 13)
                return std::nullopt;
            const auto cyl = static_cast<uint32_t>(registers[5]) << 8 | registers[4];
            lba = (cyl * 13 + head) * 56 + registers[3] - 1;
        }
        const unsigned count = registers[2] ? registers[2] : 256u;
        return lba < sectors && count <= sectors - lba ? std::optional<uint64_t>(lba) : std::nullopt;
    }

    void readSectors(uint8_t command)
    {
        const auto address = taskLba();
        if (!address)
        {
            fail();
            return;
        }
        const uint64_t lba = *address;
        const unsigned count = registers[2] ? registers[2] : 256u;
        transfer.reserve(count * sectorBytes);
        const uint64_t endSector = lba + count;
        const uint64_t sectorsPerHunk = hunkBytes / sectorBytes;
        for (uint64_t sector = lba; sector < endSector;)
        {
            if (const auto overlay = writeOverlay.find(sector); overlay != writeOverlay.end())
            {
                transfer.insert(transfer.end(), overlay->second.begin(), overlay->second.end());
                ++sector;
                continue;
            }
            const auto index = static_cast<uint32_t>(sector / sectorsPerHunk);
            const size_t slot = index % cachedHunks.size();
            auto *block = hunkCache.data() + slot * hunkBytes;
            if (cachedHunks[slot] != index)
            {
                ++cacheMisses;
                cachedHunks[slot] = UINT32_MAX;
                if (readHunk(disk, index, block) != 0)
                {
                    fail();
                    return;
                }
                cachedHunks[slot] = index;
            }
            else
                ++cacheHits;
            const uint64_t inHunk = sector % sectorsPerHunk;
            const uint64_t available = std::min(endSector - sector, sectorsPerHunk - inHunk);
            const auto *begin = block + inHunk * sectorBytes;
            transfer.insert(transfer.end(), begin, begin + available * sectorBytes);
            // Guest writes are temporary and take precedence over the immutable CHD cache.
            if (!writeOverlay.empty())
            {
                auto *output = transfer.data() + transfer.size() - available * sectorBytes;
                for (uint64_t i = 0; i < available; ++i)
                {
                    const auto overlay = writeOverlay.find(sector + i);
                    if (overlay != writeOverlay.end())
                        std::copy(overlay->second.begin(), overlay->second.end(), output + i * sectorBytes);
                }
            }
            sector += available;
        }
        status = 0x58;
        ++readRequests;
        if (perf && (readRequests & 1023u) == 0u)
            logReadStats();
        if (trace)
            std::fprintf(stderr, "[TC4 CHD] guest ATA command %02x read LBA %llu (%u sectors)\n", command,
                         static_cast<unsigned long long>(lba), count);
    }

public:
    AtaDisk()
    {
        const char* path = std::getenv("TC4_TEST_HDD");
        const char* dll = std::getenv("TC4_TEST_CHDR");
        if (!path || !dll)
            return;
        std::array<uint8_t, 124> header{};
        std::FILE* file = std::fopen(path, "rb");
        if (!file)
            return;
        const bool valid = std::fread(header.data(), 1, header.size(), file) == header.size() &&
                           bigEndian(header.data(), 8) == 0x4D436F6D70724844ull &&
                           bigEndian(header.data() + 12, 4) == 5 && bigEndian(header.data() + 60, 4) == 512;
        std::fclose(file);
        if (!valid)
            return;
        sectors = bigEndian(header.data() + 32, 8) / 512;
        hunkBytes = static_cast<uint32_t>(bigEndian(header.data() + 56, 4));
        if (!sectors || !hunkBytes || hunkBytes % sectorBytes != 0 || hunkBytes > 1024u * 1024u ||
            (sectors - 1) / (hunkBytes / sectorBytes) >= UINT32_MAX)
            return;
        library = LoadLibraryA(dll);
        if (!library)
            return;
        const auto open = reinterpret_cast<Open>(GetProcAddress(library, "chd_open"));
        readHunk = reinterpret_cast<Read>(GetProcAddress(library, "chd_read"));
        closeDisk = reinterpret_cast<Close>(GetProcAddress(library, "chd_close"));
        if (!open || !readHunk || !closeDisk || open(path, 1, nullptr, &disk) != 0)
            return;
        constexpr size_t cacheCapacity = 8u * 1024u * 1024u;
        cachedHunks.resize(cacheCapacity / hunkBytes, UINT32_MAX);
        hunkCache.resize(cachedHunks.size() * hunkBytes);
        std::fprintf(stderr, "[TC4 CHD] attached read-only ATA image, %llu sectors\n",
                     static_cast<unsigned long long>(sectors));
    }
    ~AtaDisk()
    {
        if (disk && (perf || trace))
            logReadStats();
        if (disk && closeDisk)
            closeDisk(disk);
        if (library)
            FreeLibrary(library);
    }

    bool attached() const { return disk != nullptr; }
    bool pendingInterrupt() const { return interruptPending; }
    void acknowledge() { interruptPending = false; }
    bool canDma(bool write) const { return pendingDma == (write ? Dma::Write : Dma::Read); }
    bool transferDma(std::span<uint8_t> bytes, bool write)
    {
        if (!canDma(write) || bytes.empty() || bytes.size() > transfer.size() - cursor)
            return false;
        if (write)
            std::copy(bytes.begin(), bytes.end(), transfer.begin() + cursor);
        else
            std::copy_n(transfer.data() + cursor, bytes.size(), bytes.data());
        cursor += bytes.size();
        if (cursor != transfer.size())
            return true;
        if (write)
        {
            for (size_t offset = 0; offset < transfer.size(); offset += sectorBytes)
            {
                auto &sector = writeOverlay[writeLba + offset / sectorBytes];
                std::copy_n(transfer.data() + offset, sectorBytes, sector.data());
            }
            std::fprintf(stderr, "[TC4 ATA] temporary write LBA %llu (%zu sectors)\n",
                         static_cast<unsigned long long>(writeLba), transfer.size() / sectorBytes);
        }
        pendingDma = Dma::None;
        status = 0x50;
        interruptPending = (control & 2u) == 0u;
        return true;
    }
    uint16_t read(uint32_t address)
    {
        address = dev9AtaAlias(address);
        if (!disk)
            return 0;
        const bool secondarySelected = (registers[6] & 0x10) != 0;
        if (address == alternateStatus || address == ataBase + 0x70000u)
        {
            if (secondarySelected)
                return 0;
            if (busyReads)
            {
                --busyReads;
                return 0x80;
            }
            return status;
        }
        const unsigned reg = (address - ataBase) >> 16;
        if (reg == 1)
            return error;
        if (reg != 0)
            return registers[reg];
        // Task-file latches can be probed even if the selected device is absent.
        if (secondarySelected || cursor + 1 >= transfer.size())
            return 0;
        const auto word = uint16_t(transfer[cursor]) | uint16_t(uint16_t(transfer[cursor + 1]) << 8);
        cursor += 2;
        if (cursor == transfer.size())
            status = 0x50;
        return word;
    }
    bool write(uint32_t address, uint16_t value)
    {
        const bool dev9 = dev9AtaAlias(address) != address;
        address = dev9AtaAlias(address);
        if (!disk)
            return false;
        if (address == alternateStatus)
        {
            control = static_cast<uint8_t>(value);
            if (value & 4)
            {
                refresh();
                busyReads = 2;
                acknowledge();
                registers[2] = 1;
                registers[3] = 1;
                registers[4] = 0;
                registers[5] = 0;
            }
            return false;
        }
        const unsigned reg = (address - ataBase) >> 16;
        if (reg == 0)
            return false;
        registers[reg] = static_cast<uint8_t>(value);
        if (reg != 7 || (registers[6] & 0x10))
            return false;
        refresh();
        if (trace)
            std::fprintf(stderr, "[TC4 ATA] guest command %02x via %s\n", registers[7], dev9 ? "DEV9" : "ACATA");
        switch (registers[7])
        {
        case 0x00: busyReads = 1; return false;
        case 0x20: case 0x21: readSectors(registers[7]); break;
        case 0xC8: case 0xC9:
            readSectors(registers[7]);
            if (!transfer.empty())
            {
                pendingDma = Dma::Read;
                status = 0x80;
                return false;
            }
            break;
        case 0xCA: case 0xCB:
            if (const auto address = taskLba(); address && writeOverlay.size() < 131072u)
            {
                writeLba = *address;
                const unsigned count = registers[2] ? registers[2] : 256u;
                transfer.resize(count * sectorBytes);
                pendingDma = Dma::Write;
                status = 0x80;
                return false;
            }
            fail();
            break;
        case 0xEC: identify(); break;
        case 0x91: case 0xE7: case 0xEA: case 0xEF: break;
        default: fail(); break;
        }
        if (dev9 || (control & 2u))
            return false;
        interruptPending = true;
        return true;
    }
};

inline AtaDisk& ata()
{
    static AtaDisk disk;
    return disk;
}
}
