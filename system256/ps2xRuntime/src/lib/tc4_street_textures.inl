#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <utility>
#include <vector>

namespace tc4_street_textures
{
    constexpr uint32_t firstUpload = 0x3782u;
    constexpr uint32_t endOfAtlas = 0x38eau;
    constexpr uint32_t displacement = 0x38u;
    constexpr uint32_t atlasChecksum = 0xf8e9d14cu;
    constexpr size_t uploadCount = 30;
    constexpr uint32_t fnvOffset = 2166136261u;

    // These are the addresses already present in the game's draw packets.
    constexpr std::array<std::pair<uint16_t, uint16_t>, 10> carBindings{{
        {0x37bau, 0x37dcu}, {0x37ddu, 0x37ffu}, {0x3800u, 0x3822u}, {0x3823u, 0x3845u},
        {0x3846u, 0x3868u}, {0x3869u, 0x3879u}, {0x387du, 0x388du}, {0x3891u, 0x38d1u},
        {0x38d5u, 0x38ddu}, {0x38deu, 0x391eu},
    }};

    // Zero disables collection. Each visit uses a new ID so the GS worker can discard a partial batch on reentry.
    inline std::atomic<uint64_t> scene{0};
    inline void setStreetScene(bool active)
    {
        static uint64_t visit = 0;
        if (active && scene.load(std::memory_order_relaxed) == 0)
            scene.store(++visit, std::memory_order_release);
        else if (!active && scene.load(std::memory_order_relaxed) != 0)
            scene.store(0, std::memory_order_release);
    }

    inline uint32_t hash(uint32_t seed, const uint8_t *data, size_t size)
    {
        for (size_t i = 0; i < size; ++i)
            seed = (seed ^ data[i]) * 16777619u;
        return seed;
    }

    inline bool isCarTexture(uint64_t texture)
    {
        const uint32_t format = (texture >> 20u) & 0x3fu;
        if (format != 0x13u && format != 0x14u)
            return false;
        const uint16_t image = texture & 0x3fffu;
        const uint16_t palette = (texture >> 37u) & 0x3fffu;
        return std::find(carBindings.begin(), carBindings.end(), std::make_pair(image, palette)) != carBindings.end();
    }

    inline bool referencesCars(const uint8_t *data, uint32_t size)
    {
        for (uint32_t offset = 0; size - offset >= 16u;)
        {
            uint64_t tag, descriptors;
            std::memcpy(&tag, data + offset, sizeof(tag));
            std::memcpy(&descriptors, data + offset + 8u, sizeof(descriptors));
            offset += 16u;
            const uint32_t loops = tag & 0x7fffu;
            const uint32_t format = (tag >> 58u) & 3u;
            const uint32_t encodedRegisters = tag >> 60u;
            const uint32_t registers = encodedRegisters ? encodedRegisters : 16u;
            const uint32_t entrySize = format == 0u ? 16u : 8u;
            const uint32_t entries = loops * registers;
            const uint32_t payloadSize = format == 0u ? entries * 16u :
                format == 1u ? ((entries + 1u) & ~1u) * 8u : loops * 16u;
            if (payloadSize > size - offset)
                break;
            if (format < 2u)
            {
                for (uint32_t reg = 0; reg < registers; ++reg)
                {
                    const uint32_t desc = (descriptors >> (reg * 4u)) & 15u;
                    const bool addressAndData = format == 0u && desc == 0x0eu;
                    if (desc != 6u && desc != 7u && !addressAndData)
                        continue;
                    for (uint32_t index = reg; index < entries; index += registers)
                    {
                        const uint32_t entry = offset + index * entrySize;
                        if (addressAndData && data[entry + 8u] != 6u && data[entry + 8u] != 7u)
                            continue;
                        uint64_t texture;
                        std::memcpy(&texture, data + entry, sizeof(texture));
                        if (isCarTexture(texture))
                            return true;
                    }
                }
            }
            offset += payloadSize;
        }
        return false;
    }

    struct Upload
    {
        uint64_t bitbltbuf;
        uint64_t trxreg;
        std::vector<uint8_t> pixels;
    };

    // Access occurs while the GS frontend holds its state lock.
    class Atlas
    {
    public:
        void observe(uint64_t visit, uint32_t base, uint32_t width, uint32_t format, uint32_t x, uint32_t y,
                     uint32_t columns, uint32_t rows, const uint8_t *pixels, uint32_t size)
        {
            if (visit != m_visit)
            {
                m_visit = visit;
                m_expected = firstUpload;
                m_checksum = fnvOffset;
                m_pending.clear();
                m_ready = false;
                m_installed = false;
            }
            if (m_ready || m_installed || !visit || base != m_expected || x || y || !columns || !rows)
                return;
            if (m_pending.empty() && (format != 0x14u || size != 8192u || hash(fnvOffset, pixels, size) != 0x190f57e7u))
                return;
            const uint32_t header[] = {base, width, format, x, y, columns, rows, size, size};
            m_checksum = hash(m_checksum, reinterpret_cast<const uint8_t *>(header), sizeof(header));
            m_checksum = hash(m_checksum, pixels, size);
            const uint64_t bitbltbuf = (static_cast<uint64_t>(base + displacement) << 32u) |
                (static_cast<uint64_t>(width) << 48u) | (static_cast<uint64_t>(format) << 56u);
            const uint64_t trxreg = (static_cast<uint64_t>(rows) << 32u) | columns;
            m_pending.push_back({bitbltbuf, trxreg, {pixels, pixels + size}});
            m_expected += (size + 255u) / 256u;
            if (m_expected == endOfAtlas && m_pending.size() == uploadCount && m_checksum == atlasChecksum)
                m_ready = true;
        }

        std::vector<Upload> forDraw(uint64_t visit, const uint8_t *data, uint32_t size)
        {
            if (!visit || visit != m_visit || !m_ready || m_installed || !referencesCars(data, size))
                return {};

            // Upload to the reserved car region. Moving reads down instead would let the next scenery upload
            // overwrite the bumper textures and would leave the game with two owners for the same VRAM blocks.
            m_installed = true;
            std::fprintf(stderr, "[TC4 GS] Restoring %zu street texture and palette uploads\n", m_pending.size());
            return std::move(m_pending);
        }

    private:
        uint64_t m_visit = 0;
        uint32_t m_expected = firstUpload;
        uint32_t m_checksum = fnvOffset;
        bool m_ready = false;
        bool m_installed = false;
        std::vector<Upload> m_pending;
    };

    inline Atlas atlas;
}

