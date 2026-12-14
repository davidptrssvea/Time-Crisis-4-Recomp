// Based on Blackline Interactive implementation
#include "runtime/ps2_memory.h"
#include "runtime/gs/ps2_gif_arbiter.h"
#include "ps2_vif1_worker.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <immintrin.h>

enum VIFCmd : uint8_t
{
    VIF_NOP = 0x00,
    VIF_STCYCL = 0x01,
    VIF_OFFSET = 0x02,
    VIF_BASE = 0x03,
    VIF_ITOP = 0x04,
    VIF_STMOD = 0x05,
    VIF_MSKPATH3 = 0x06,
    VIF_MARK = 0x07,
    VIF_FLUSHE = 0x10,
    VIF_FLUSH = 0x11,
    VIF_FLUSHA = 0x13,
    VIF_MSCAL = 0x14,
    VIF_MSCALF = 0x15,
    VIF_MSCNT = 0x17,
    VIF_STMASK = 0x20,
    VIF_STROW = 0x30,
    VIF_STCOL = 0x31,
    VIF_MPG = 0x4A,
    VIF_DIRECT = 0x50,
    VIF_DIRECTHL = 0x51,
};

namespace
{
    constexpr uint8_t kGifFmtImage = 2u;

    // pos already points past the decoded NOP. Never rewind it when the
    // next quadword is mixed or the transfer ends with fewer than 16 bytes.
    template <class Registers>
    void skipZeroPadding(const uint8_t *data, uint32_t sizeBytes, uint32_t &pos, Registers &regs)
    {
        const uint32_t first = pos;
        while (sizeBytes - pos >= 16u)
        {
            const __m128i block = _mm_loadu_si128(reinterpret_cast<const __m128i *>(data + pos));
            if (!_mm_testz_si128(block, block))
                break;
            pos += 16u;
        }
        if (pos != first)
        {
            regs.code = 0u;
            regs.num = 0u;
        }
    }

    struct NormalUnpack
    {
        uint8_t *destination;
        const uint8_t *source;
        uint32_t address, count, cl, wl, mask, sourceOffset, sourceSize;
        bool zeroExtend;
        const uint32_t *row;
        const uint32_t *col;
    };

    template <uint32_t Bytes>
    __m128i loadUnpackBytes(const uint8_t *source)
    {
        if constexpr (Bytes == 16u)
            return _mm_loadu_si128(reinterpret_cast<const __m128i *>(source));
        uint64_t low = 0u;
        std::memcpy(&low, source, std::min(Bytes, 8u));
        const __m128i lower = _mm_cvtsi64_si128(static_cast<int64_t>(low));
        if constexpr (Bytes > 8u)
        {
            uint64_t high = 0u;
            std::memcpy(&high, source + 8u, Bytes - 8u);
            return _mm_unpacklo_epi64(lower, _mm_cvtsi64_si128(static_cast<int64_t>(high)));
        }
        return lower;
    }

    template <uint32_t Components, uint32_t ScalarBytes>
    void unpackNormal(const NormalUnpack &unpack)
    {
        if constexpr (Components == 3u && ScalarBytes == 4u)
        {
            // V3-32 geometry with one write per cycle and a fixed W from ROW.
            // Only XYZ is consumed, so omit the lookahead and mask decoding.
            if (unpack.wl == 1u && (unpack.mask & 0xffu) == 0x40u)
            {
                const __m128i row = _mm_loadu_si128(reinterpret_cast<const __m128i *>(unpack.row));
                uint32_t addr = unpack.address;
                for (uint32_t i = 0; i < unpack.count; ++i, addr += unpack.cl)
                {
                    const __m128i xyz = loadUnpackBytes<12>(unpack.source + i * 12u);
                    auto *dst = reinterpret_cast<__m128i *>(unpack.destination + (addr & 1023u) * 16u);
                    _mm_storeu_si128(dst, _mm_blend_epi16(xyz, row, 0xc0));
                }
                return;
            }
        }
        __m128i row = _mm_setzero_si128();
        __m128i rowMask[4]{}, colMask[4]{}, keepMask[4]{};
        if (unpack.mask != 0u)
        {
            row = _mm_loadu_si128(reinterpret_cast<const __m128i *>(unpack.row));
            for (uint32_t i = 0; i < 4u; ++i)
            {
                const uint32_t field = unpack.mask >> (i * 8u);
                const __m128i selections = _mm_setr_epi32(field & 3u, (field >> 2u) & 3u,
                                                          (field >> 4u) & 3u, (field >> 6u) & 3u);
                rowMask[i] = _mm_cmpeq_epi32(selections, _mm_set1_epi32(1));
                colMask[i] = _mm_cmpeq_epi32(selections, _mm_set1_epi32(2));
                keepMask[i] = _mm_cmpeq_epi32(selections, _mm_set1_epi32(3));
            }
        }

        uint32_t address = unpack.address;
        uint32_t cycle = 0u;
        const uint8_t *source = unpack.source;
        for (uint32_t i = 0; i < unpack.count; ++i)
        {
            auto *destination = reinterpret_cast<__m128i *>(unpack.destination + (address++ & 0x3FFu) * 16u);
            __m128i value;
            if constexpr (Components == 3u)
            {
                const uint32_t end = (i + 1u) * Components * ScalarBytes;
                // V3 consumes three scalars, but VIF may latch a fourth from the
                // same incoming quadword. At a quadword boundary W is zero.
                if (((unpack.sourceOffset + end) & 15u) != 0u && end + ScalarBytes <= unpack.sourceSize)
                    value = loadUnpackBytes<4u * ScalarBytes>(source);
                else
                    value = loadUnpackBytes<3u * ScalarBytes>(source);
            }
            else
                value = loadUnpackBytes<Components * ScalarBytes>(source);
            source += Components * ScalarBytes;
            if constexpr (ScalarBytes == 1u)
                value = unpack.zeroExtend ? _mm_cvtepu8_epi32(value) : _mm_cvtepi8_epi32(value);
            else if constexpr (ScalarBytes == 2u)
                value = unpack.zeroExtend ? _mm_cvtepu16_epi32(value) : _mm_cvtepi16_epi32(value);
            if constexpr (Components == 1u)
                value = _mm_shuffle_epi32(value, _MM_SHUFFLE(0, 0, 0, 0));
            else if constexpr (Components == 2u)
                value = _mm_shuffle_epi32(value, _MM_SHUFFLE(1, 0, 1, 0));

            if (unpack.mask != 0u)
            {
                const uint32_t index = std::min(cycle, 3u);
                const __m128i col = _mm_set1_epi32(static_cast<int32_t>(unpack.col[index]));
                value = _mm_blendv_epi8(value, row, rowMask[index]);
                value = _mm_blendv_epi8(value, col, colMask[index]);
                value = _mm_blendv_epi8(value, _mm_loadu_si128(destination), keepMask[index]);
            }
            _mm_storeu_si128(destination, value);
            if (++cycle == unpack.wl)
            {
                cycle = 0u;
                address += unpack.cl - unpack.wl;
            }
        }
    }

    uint32_t pendingGifImageQwc(const uint8_t *data, uint32_t sizeBytes)
    {
        if (!data || sizeBytes < 16u)
            return 0u;

        uint32_t offset = 0u;
        while (offset + 16u <= sizeBytes)
        {
            uint64_t tagLo = 0u;
            std::memcpy(&tagLo, data + offset, sizeof(tagLo));
            offset += 16u;

            const uint32_t nloop = static_cast<uint32_t>(tagLo & 0x7FFFu);
            const uint8_t flg = static_cast<uint8_t>((tagLo >> 58) & 0x3u);
            uint32_t nreg = static_cast<uint32_t>((tagLo >> 60) & 0xFu);
            if (nreg == 0u)
                nreg = 16u;

            uint64_t payloadBytes = 0u;
            if (flg == 0u) // PACKED
            {
                payloadBytes = static_cast<uint64_t>(nloop) * nreg * 16ull;
            }
            else if (flg == 1u) // REGLIST, padded to a quadword
            {
                payloadBytes = static_cast<uint64_t>(nloop) * nreg * 8ull;
                payloadBytes = (payloadBytes + 15ull) & ~15ull;
            }
            else if (flg == kGifFmtImage || flg == 3u) // FLG=3 ("disabled" in the GS manual) behaves exactly like IMAGE: NLOOP qwords of image data.
            {
                payloadBytes = static_cast<uint64_t>(nloop) * 16ull;
                const uint64_t availableBytes = sizeBytes - offset;
                if (payloadBytes > availableBytes)
                {
                    return static_cast<uint32_t>((payloadBytes - availableBytes) / 16ull);
                }
            }
            else
            {
                return 0u;
            }

            if (payloadBytes > static_cast<uint64_t>(sizeBytes - offset))
                return 0u;
            offset += static_cast<uint32_t>(payloadBytes);
        }

        return 0u;
    }

    bool startsVifDirect(const uint8_t *data, uint32_t sizeBytes)
    {
        // A quadword-aligned DIRECT payload can be preceded by up to three NOPs.
        for (uint32_t offset = 0u; offset < 16u && offset + 4u <= sizeBytes; offset += 4u)
        {
            uint32_t word;
            std::memcpy(&word, data + offset, sizeof(word));
            if (word != 0u)
            {
                const uint32_t opcode = (word >> 24u) & 0x7Fu;
                return (word & 0x00FF0000u) == 0u && (opcode == VIF_DIRECT || opcode == VIF_DIRECTHL);
            }
        }
        return false;
    }
}

void PS2Memory::processVIF0Data(uint32_t srcPhys, uint32_t sizeBytes)
{
    if (sizeBytes == 0u || srcPhys >= PS2_RAM_SIZE)
        return;

    const uint64_t requestedEnd = static_cast<uint64_t>(srcPhys) + static_cast<uint64_t>(sizeBytes);
    if (requestedEnd > static_cast<uint64_t>(PS2_RAM_SIZE))
        sizeBytes = PS2_RAM_SIZE - srcPhys;

    processVIF0Data(m_rdram + srcPhys, sizeBytes);
}

void PS2Memory::processVIF0Data(const uint8_t *data, uint32_t sizeBytes)
{
    if (sizeBytes == 0u)
        return;

    uint32_t pos = 0;
    while (pos + 4 <= sizeBytes)
    {
        uint32_t cmd = 0u;
        std::memcpy(&cmd, data + pos, sizeof(cmd));
        pos += 4u;

        const uint8_t opcode = static_cast<uint8_t>((cmd >> 24) & 0x7Fu);
        const uint16_t imm = static_cast<uint16_t>(cmd & 0xFFFFu);
        const uint8_t num = static_cast<uint8_t>((cmd >> 16) & 0xFFu);
        const bool irq = (cmd & 0x80000000u) != 0u;

        vif0_regs.code = cmd;
        vif0_regs.num = num;
        if (irq)
            vif0_regs.stat |= (1u << 11);

        if (opcode == VIF_NOP)
        {
            skipZeroPadding(data, sizeBytes, pos, vif0_regs);
            continue;
        }
        else if (opcode == VIF_STCYCL)
        {
            vif0_regs.cycle = imm;
            continue;
        }
        else if (opcode == VIF_ITOP)
        {
            vif0_regs.itops = imm & 0x3FFu;
            continue;
        }
        else if (opcode == VIF_STMOD)
        {
            vif0_regs.mode = imm & 3u;
            continue;
        }
        else if (opcode == VIF_MARK)
        {
            vif0_regs.mark = imm;
            vif0_regs.stat |= (1u << 6);
            continue;
        }
        else if (opcode == VIF_FLUSHE || opcode == VIF_FLUSH || opcode == VIF_FLUSHA)
        {
            continue;
        }
        else if (opcode == VIF_STMASK)
        {
            if (pos + 4u > sizeBytes)
                break;
            std::memcpy(&vif0_regs.mask, data + pos, sizeof(vif0_regs.mask));
            pos += 4u;
            continue;
        }
        else if (opcode == VIF_STROW)
        {
            if (pos + 16u > sizeBytes)
                break;
            std::memcpy(vif0_regs.row, data + pos, 16u);
            pos += 16u;
            continue;
        }
        else if (opcode == VIF_STCOL)
        {
            if (pos + 16u > sizeBytes)
                break;
            std::memcpy(vif0_regs.col, data + pos, 16u);
            pos += 16u;
            continue;
        }
        else if (opcode == VIF_MPG)
        {
            const uint32_t destAddr = static_cast<uint32_t>(imm & 0x1FFu) * 8u;
            const uint32_t instructionCount = (num == 0u) ? 256u : static_cast<uint32_t>(num);
            const uint32_t mpgBytes = instructionCount * 8u;
            uint32_t copyBytes = 0u;
            if (m_vu0Code && destAddr < PS2_VU0_CODE_SIZE && mpgBytes > 0u)
            {
                copyBytes = mpgBytes;
                if (destAddr + copyBytes > PS2_VU0_CODE_SIZE)
                    copyBytes = PS2_VU0_CODE_SIZE - destAddr;
                if (pos + copyBytes <= sizeBytes)
                {
                    std::memcpy(m_vu0Code + destAddr, data + pos, copyBytes);
                    markVU0CodeModified();
                }
            }

            pos += mpgBytes;
            if (pos > sizeBytes)
                break;
            continue;
        }
        else if ((opcode & 0x60u) == 0x60u)
        {
            const uint8_t vn = static_cast<uint8_t>((opcode >> 2) & 0x3u);
            const uint8_t vl = static_cast<uint8_t>(opcode & 0x3u);
            const int components = static_cast<int>(vn) + 1;
            int bitsPerComponent = 32;
            switch (vl)
            {
            case 0:
                bitsPerComponent = 32;
                break;
            case 1:
                bitsPerComponent = 16;
                break;
            case 2:
                bitsPerComponent = 8;
                break;
            case 3:
                bitsPerComponent = (vn == 3u) ? 4 : 16;
                break;
            default:
                break;
            }
            const int bitsPerVector = (vl == 3u && vn == 3u) ? 16 : (components * bitsPerComponent);
            uint32_t bytesPerVector = static_cast<uint32_t>((bitsPerVector + 7) / 8);
            const uint32_t writeVectorCount = (num == 0u) ? 256u : static_cast<uint32_t>(num);
            uint32_t cl = vif0_regs.cycle & 0xFFu;
            uint32_t wl = (vif0_regs.cycle >> 8) & 0xFFu;
            if (cl == 0u)
                cl = 1u;
            if (wl == 0u)
                wl = 1u;
            uint32_t sourceVectorCount = writeVectorCount;
            if (cl < wl)
            {
                const uint32_t fullBlocks = writeVectorCount / wl;
                uint32_t remainder = writeVectorCount % wl;
                if (remainder > cl)
                    remainder = cl;
                sourceVectorCount = fullBlocks * cl + remainder;
            }
            uint32_t totalBytes = sourceVectorCount * bytesPerVector;
            totalBytes = (totalBytes + 3u) & ~3u;

            if (m_vu0Data && pos + totalBytes <= sizeBytes && vl == 0u)
            {
                uint32_t vuAddr = static_cast<uint32_t>(imm & 0x3FFu);
                if ((imm & 0x8000u) != 0u)
                    vuAddr = (vuAddr + (vif0_regs.tops & 0x3FFu)) & 0x3FFu;
                const uint8_t *srcBase = data + pos;
                uint32_t srcIndex = 0u;
                for (uint32_t writeIndex = 0; writeIndex < writeVectorCount; ++writeIndex)
                {
                    const uint32_t cyclePos = writeIndex % wl;
                    const bool sourceAvailable = (cl >= wl) || (cyclePos < cl);
                    uint32_t destVec = (cl >= wl) ? ((vuAddr + (writeIndex / wl) * cl + cyclePos) & 0x3FFu)
                                                  : ((vuAddr + writeIndex) & 0x3FFu);
                    const uint32_t destOff = destVec * 16u;
                    if (destOff + 16u > PS2_VU0_DATA_SIZE)
                    {
                        if (sourceAvailable && srcIndex < sourceVectorCount)
                            ++srcIndex;
                        continue;
                    }
                    if (!sourceAvailable || srcIndex >= sourceVectorCount)
                        continue;
                    const uint8_t *srcVec = srcBase + srcIndex * bytesPerVector;
                    ++srcIndex;
                    uint32_t lanes[4] = {0u, 0u, 0u, 0u};
                    std::memcpy(lanes, m_vu0Data + destOff, sizeof(lanes));
                    const uint32_t limit = (components > 4) ? 4u : static_cast<uint32_t>(components);
                    for (uint32_t c = 0; c < limit; ++c)
                    {
                        uint32_t scalar = 0u;
                        std::memcpy(&scalar, srcVec + c * 4u, sizeof(scalar));
                        lanes[c] = scalar;
                    }
                    _mm_storeu_si128(reinterpret_cast<__m128i *>(m_vu0Data + destOff), _mm_loadu_si128(reinterpret_cast<const __m128i *>(lanes)));
                }
            }
            pos += totalBytes;
            if (pos > sizeBytes)
                break;
            continue;
        }
        else
        {
            break;
        }
    }
}

void PS2Memory::processVIF1Data(uint32_t srcPhys, uint32_t sizeBytes)
{
    if (sizeBytes == 0u || srcPhys >= PS2_RAM_SIZE)
        return;

    const uint64_t requestedEnd = static_cast<uint64_t>(srcPhys) + static_cast<uint64_t>(sizeBytes);
    if (requestedEnd > static_cast<uint64_t>(PS2_RAM_SIZE))
        sizeBytes = PS2_RAM_SIZE - srcPhys;

    processVIF1Data(m_rdram + srcPhys, sizeBytes);
}

void PS2Memory::processVIF1Data(const uint8_t *data, uint32_t sizeBytes)
{
    if (sizeBytes == 0u)
        return;

    std::vector<uint8_t> joined;
    if (!m_vif1PendingCommandBytes.empty())
    {
        joined.swap(m_vif1PendingCommandBytes);
        joined.insert(joined.end(), data, data + sizeBytes);
        data = joined.data();
        sizeBytes = static_cast<uint32_t>(joined.size());
    }
    static const bool vpn3Arcade = std::getenv("VPN3_PLAY") && !std::getenv("TC4_SUPER_SYSTEM256");
    static const bool tc4Arcade = std::getenv("TC4_SUPER_SYSTEM256") != nullptr;
    static const bool traceTc4Vif = std::getenv("TC4_TEST_GIF_TRACE") != nullptr;
    static thread_local unsigned tracedVifCommands = 0;
    static thread_local unsigned tracedVifCalls = 0;
    static thread_local unsigned tracedVifContinues = 0;
    const bool traceScene = traceTc4Vif && gs_regs.vsyncTick.load(std::memory_order_relaxed) >= 3800;
    uint32_t pos = 0;
    const auto deferCommand = [&](uint32_t offset)
    {
        m_vif1PendingCommandBytes.assign(data + offset, data + sizeBytes);
    };
    const auto advanceVu1Buffers = [&]()
    {
        vif1_regs.top = vif1_regs.tops & 0x3FFu;
        vif1_regs.itop = vif1_regs.itops & 0x3FFu;
        const bool dbf = (vif1_regs.stat & (1u << 7)) != 0u;
        vif1_regs.tops = (vif1_regs.base + (dbf ? 0u : vif1_regs.ofst)) & 0x3FFu;
        vif1_regs.stat ^= (1u << 7);
    };
    const auto nextMeshBatch = [&](uint32_t offset)
    {
        const auto word = [&](uint32_t address)
        {
            uint32_t value;
            std::memcpy(&value, data + address, sizeof(value));
            return value;
        };
        // Vampire Night begins each of these batches with a new header and
        // vertex data, immediately after the previous batch's MSCAL.
        for (uint32_t i = offset; i + 44u <= sizeBytes; i += 4u)
        {
            if (word(i) != 0x01000404u)
                continue;
            uint32_t call = i + 4u;
            while (call < i + 32u && call + 40u <= sizeBytes && word(call) == 0u)
                call += 4u;
            if (call + 40u > sizeBytes || word(call) != 0x14000004u)
                continue;
            const uint32_t header = call + 4u;
            const uint32_t vertices = word(header + 4u);
            if (word(header) == 0x60048000u && vertices != 0u && vertices <= 0xFFu &&
                word(header + 20u) == 0x01000105u && word(header + 24u) == 0x20000000u &&
                word(header + 28u) == 0x40404040u && word(header + 32u) == (0x78008004u | (vertices << 16u)))
                return header;
        }
        return sizeBytes;
    };
    const auto submitImageContinuation = [&](const uint8_t *payload, uint32_t availableQwc, bool directHl)
    {
        const uint32_t qwc = std::min(m_vif1PendingPath2ImageQwc, availableQwc);
        if (qwc == 0u)
            return 0u;
        const uint32_t payloadBytes = qwc * 16u;
        m_vif1PendingPath2ImageQwc -= qwc;
        std::vector<uint8_t> imagePacket(16u + payloadBytes, 0u);
        const uint64_t imageTag =
            static_cast<uint64_t>(qwc) |
            (m_vif1PendingPath2ImageQwc == 0u ? (1ull << 15) : 0ull) |
            (static_cast<uint64_t>(kGifFmtImage) << 58);
        std::memcpy(imagePacket.data(), &imageTag, sizeof(imageTag));
        std::memcpy(imagePacket.data() + 16u, payload, payloadBytes);
        submitGifPacket(GifPathId::Path2, imagePacket.data(), static_cast<uint32_t>(imagePacket.size()), true, directHl);
        if (m_vif1PendingPath2ImageQwc == 0u)
            m_vif1PendingPath2DirectHl = false;
        return qwc;
    };

    while (pos + 4 <= sizeBytes)
    {
        if (m_vif1PendingPath2ImageQwc != 0u && !startsVifDirect(data + pos, sizeBytes - pos))
        {
            const uint32_t used = submitImageContinuation(data + pos, (sizeBytes - pos) / 16u, m_vif1PendingPath2DirectHl);
            if (used == 0u)
            {
                deferCommand(pos);
                return;
            }
            pos += used * 16u;
            continue;
        }

        const uint32_t commandOffset = pos;
        uint32_t cmd;
        memcpy(&cmd, data + pos, 4);
        pos += 4;

        uint8_t opcode = (cmd >> 24) & 0x7F;
        uint16_t imm = cmd & 0xFFFF;
        uint8_t num = (cmd >> 16) & 0xFF;
        const bool irq = (cmd & 0x80000000u) != 0u;

        // Track most-recent command for VIFn_CODE emulation.
        vif1_regs.code = cmd;
        vif1_regs.num = num;
        if (irq)
            vif1_regs.stat |= (1u << 11); // INT

        if (opcode == VIF_NOP)
        {
            if (m_vif1PendingPath2ImageQwc == 0u)
                skipZeroPadding(data, sizeBytes, pos, vif1_regs);
            continue;
        }
        else if (opcode == VIF_STCYCL)
        {
            vif1_regs.cycle = imm;
            continue;
        }
        else if (opcode == VIF_OFFSET)
        {
            // VIF double-buffer setup. OFFSET clears DBF and resets TOPS to BASE.
            // Do not rewrite BASE from the previous TOPS value.
            vif1_regs.ofst = imm & 0x3FFu;
            vif1_regs.tops = vif1_regs.base & 0x3FFu;
            vif1_regs.stat &= ~(1u << 7); // clear DBF
            continue;
        }
        else if (opcode == VIF_BASE)
        {
            // BASE only updates the base register. TOPS changes on OFFSET/MSCAL.
            vif1_regs.base = imm & 0x3FFu;
            continue;
        }
        else if (opcode == VIF_ITOP)
        {
            // ITOP VIFcode writes pending ITOPS; VU XITOP observes it after MSCAL/MSCNT.
            vif1_regs.itops = imm & 0x3FFu;
            continue;
        }
        else if (opcode == VIF_STMOD)
        {
            vif1_regs.mode = imm & 3u;
            continue;
        }
        else if (opcode == VIF_MSKPATH3)
        {
            // VIF command docs: MSKPATH3 uses IMMEDIATE bit 15.
            const bool wasMasked = m_path3Masked;
            m_path3Masked = (imm & 0x8000u) != 0u;
            if (wasMasked && !m_path3Masked)
                flushMaskedPath3Packets();
            continue;
        }
        else if (opcode == VIF_MARK)
        {
            vif1_regs.mark = imm;
            vif1_regs.stat |= (1u << 6); // MRK
            continue;
        }
        else if (opcode == VIF_FLUSHE || opcode == VIF_FLUSH || opcode == VIF_FLUSHA)
        {
            // VU work and PATH1/PATH2 complete synchronously here. FLUSHA also
            // gates subsequent draws on previously submitted PATH3 transfers.
            if (opcode == VIF_FLUSHA && tc4Arcade && m_gifArbiter)
                m_gifArbiter->drain();
            continue;
        }
        else if (opcode == VIF_MSCAL || opcode == VIF_MSCALF)
        {
            uint32_t startPC = (uint32_t)imm * 8u;

            advanceVu1Buffers();
            const uint32_t runTop = vif1_regs.top;
            const uint32_t runItop = vif1_regs.itop;
            if (traceScene && m_vu1Data && tracedVifCalls++ < 15)
            {
                uint32_t words[20]{};
                for (uint32_t lane = 0; lane < 5; ++lane)
                    std::memcpy(words + lane * 4, m_vu1Data + ((runTop + lane) & 0x3FFu) * 16u, 16u);
                std::fprintf(stderr, "[TC4 VIF] MSCAL pc=%04x top=%03x itop=%03x", startPC, runTop, runItop);
                for (const uint32_t word : words)
                    std::fprintf(stderr, " %08x", word);
                std::fputc('\n', stderr);
            }

            if (!ps2Vif1Mscal(startPC, runTop, runItop) && m_vu1MscalCallback)
                m_vu1MscalCallback(startPC, runTop, runItop);
            continue;
        }
        else if (opcode == VIF_MSCNT)
        {
            advanceVu1Buffers();
            const uint32_t runTop = vif1_regs.top;
            const uint32_t runItop = vif1_regs.itop;
            if (traceScene && m_vu1Data && tracedVifContinues < 6u)
            {
                uint32_t words[20]{};
                for (uint32_t lane = 0; lane < 5; ++lane)
                    std::memcpy(words + lane * 4, m_vu1Data + ((runTop + lane) & 0x3FFu) * 16u, 16u);
                std::fprintf(stderr, "[TC4 VIF] MSCNT top=%03x itop=%03x", runTop, runItop);
                for (const uint32_t word : words)
                    std::fprintf(stderr, " %08x", word);
                std::fputc('\n', stderr);
                if (tracedVifContinues == 0u)
                {
                    if (FILE *file = std::fopen("first-mesh-vu1-code.bin", "wb"))
                    {
                        std::fwrite(m_vu1Code, 1, PS2_VU1_CODE_SIZE, file);
                        std::fclose(file);
                    }
                    if (FILE *file = std::fopen("first-mesh-vu1-data.bin", "wb"))
                    {
                        std::fwrite(m_vu1Data, 1, PS2_VU1_DATA_SIZE, file);
                        std::fclose(file);
                    }
                }
                ++tracedVifContinues;
            }

            if (!ps2Vif1Mscnt(runTop, runItop) && m_vu1MscntCallback)
                m_vu1MscntCallback(runTop, runItop);
            continue;
        }
        else if (opcode == VIF_STMASK)
        {
            if (pos + 4 > sizeBytes)
            {
                deferCommand(commandOffset);
                return;
            }
            uint32_t maskValue = 0;
            std::memcpy(&maskValue, data + pos, sizeof(maskValue));
            vif1_regs.mask = maskValue;
            pos += 4;
            continue;
        }
        else if (opcode == VIF_STROW)
        {
            if (pos + 16 > sizeBytes)
            {
                deferCommand(commandOffset);
                return;
            }
            std::memcpy(vif1_regs.row, data + pos, 16);
            pos += 16;
            continue;
        }
        else if (opcode == VIF_STCOL)
        {
            if (pos + 16 > sizeBytes)
            {
                deferCommand(commandOffset);
                return;
            }
            std::memcpy(vif1_regs.col, data + pos, 16);
            pos += 16;
            continue;
        }
        else if (opcode == VIF_MPG)
        {
            uint32_t destAddr = (uint32_t)imm * 8u;
            const uint32_t instructionCount = (num == 0u) ? 256u : static_cast<uint32_t>(num);
            const uint32_t mpgBytes = instructionCount * 8u;
            if (mpgBytes > sizeBytes - pos)
            {
                deferCommand(commandOffset);
                return;
            }
            if (traceTc4Vif && gs_regs.vsyncTick.load(std::memory_order_relaxed) >= 3720)
            {
                static thread_local unsigned samples = 0;
                if (samples++ < 70u)
                    std::fprintf(stderr, "[TC4 MPG] frame=%llu dest=%03x instructions=%u\n",
                                 static_cast<unsigned long long>(gs_regs.vsyncTick.load(std::memory_order_relaxed)),
                                 destAddr, instructionCount);
            }
            if (m_vu1Code && destAddr < PS2_VU1_CODE_SIZE && mpgBytes > 0)
            {
                uint32_t copyBytes = mpgBytes;
                if (destAddr + copyBytes > PS2_VU1_CODE_SIZE)
                    copyBytes = PS2_VU1_CODE_SIZE - destAddr;
                const uint8_t *program = data + pos;
                static const bool testMeshVariant = std::getenv("TC4_TEST_MESH_VARIANT") != nullptr;
                if (testMeshVariant && destAddr == 0u && instructionCount == 0x40u &&
                    std::memcmp(program, m_rdram + 0x3930A0u, mpgBytes) == 0)
                {
                    program = m_rdram + 0x395270u;
                    copyBytes = 0x36u * 8u;
                }
                if (std::memcmp(m_vu1Code + destAddr, program, copyBytes) != 0)
                {
                    std::memcpy(m_vu1Code + destAddr, program, copyBytes);
                    markVU1CodeModified();
                }
            }
            pos += mpgBytes;
            continue;
        }
        else if (opcode == VIF_DIRECT || opcode == VIF_DIRECTHL)
        {
            uint32_t qwCount = imm;
            if (qwCount == 0)
                qwCount = 65536;
            const uint32_t availableQw = (sizeBytes - pos) / 16u;
            if (qwCount > availableQw)
            {
                deferCommand(commandOffset);
                return;
            }

            const bool directHl = opcode == VIF_DIRECTHL;
            if (tc4Arcade && m_gifArbiter)
            {
                // The VIF command defines the payload. PATH2 keeps unfinished
                // GIFtags across commands, even when the next command is not DIRECT.
                const auto packet = m_gifArbiter->assemblePacket(GifPathId::Path2, data + pos, qwCount * 16u);
                if (packet.sizeBytes != 0u)
                    submitGifPacket(GifPathId::Path2, packet.data, packet.sizeBytes, true, directHl);
            }
            else
            {
                const uint32_t continuation = submitImageContinuation(data + pos, qwCount, directHl);
                const uint32_t remainingQwc = qwCount - continuation;
                if (remainingQwc != 0u)
                {
                    const uint8_t *payload = data + pos + continuation * 16u;
                    const uint32_t bytes = remainingQwc * 16u;
                    submitGifPacket(GifPathId::Path2, payload, bytes, true, directHl);
                    const uint32_t pendingImageQw = pendingGifImageQwc(payload, bytes);
                    if (pendingImageQw != 0u)
                    {
                        m_vif1PendingPath2ImageQwc = pendingImageQw;
                        m_vif1PendingPath2DirectHl = directHl;
                    }
                }
            }

            pos += qwCount * 16;
            continue;
        }
        else if ((opcode & 0x60) == 0x60)
        {
            uint8_t vn = (opcode >> 2) & 0x3;
            uint8_t vl = opcode & 0x3;
            const bool maskEnable = (opcode & 0x10u) != 0u;
            int components = vn + 1;
            int bitsPerComponent = 32;
            switch (vl)
            {
            case 0:
                bitsPerComponent = 32;
                break;
            case 1:
                bitsPerComponent = 16;
                break;
            case 2:
                bitsPerComponent = 8;
                break;
            case 3:
                bitsPerComponent = (vn == 3) ? 4 : 16;
                break;
            default:
                break;
            }
            int bitsPerVector = (vl == 3 && vn == 3) ? 16 : (components * bitsPerComponent);
            uint32_t bytesPerVector = (bitsPerVector + 7) / 8;
            // UNPACK semantics: NUM is 8-bit and NUM==0 means 256 vectors (writes).
            const uint32_t writeVectorCount = (num == 0u) ? 256u : static_cast<uint32_t>(num);

            // STCYCL controls write cycles for UNPACK.
            uint32_t cl = vif1_regs.cycle & 0xFFu;
            uint32_t wl = (vif1_regs.cycle >> 8) & 0xFFu;
            if (wl == 0u)
                wl = 256u;

            uint32_t sourceVectorCount = writeVectorCount;
            if (cl < wl)
            {
                const uint32_t fullBlocks = writeVectorCount / wl;
                uint32_t remainder = writeVectorCount % wl;
                if (remainder > cl)
                    remainder = cl;
                sourceVectorCount = fullBlocks * cl + remainder;
            }

            uint32_t totalBytes = sourceVectorCount * bytesPerVector;
            totalBytes = (totalBytes + 3) & ~3u;
            if (totalBytes > sizeBytes - pos)
            {
                deferCommand(commandOffset);
                return;
            }

            uint32_t vuAddr = (uint32_t)imm & 0x3FFu;
            if ((imm & 0x8000u) != 0u)
                vuAddr = (vuAddr + (vif1_regs.tops & 0x3FFu)) & 0x3FFu;

            const bool zeroExtend = (imm & 0x4000u) != 0u;
            if (traceScene && tracedVifCommands++ < 100)
            {
                std::fprintf(stderr, "[TC4 VIF] UNPACK cmd=%02x vectors=%u cl=%u wl=%u mode=%u dst=%03x mask=%08x\n",
                             opcode, writeVectorCount, cl, wl, vif1_regs.mode, vuAddr, maskEnable ? vif1_regs.mask : 0u);
                if (opcode == 0x74u && totalBytes >= 16u)
                {
                    uint32_t uv[4]{};
                    std::memcpy(uv, data + pos, sizeof(uv));
                    std::fprintf(stderr, "[TC4 VIF] UV %08x %08x %08x %08x row=%08x %08x %08x %08x\n",
                                 uv[0], uv[1], uv[2], uv[3], vif1_regs.row[0], vif1_regs.row[1],
                                 vif1_regs.row[2], vif1_regs.row[3]);
                }
            }

            if (m_vu1Data)
            {
                const uint8_t *srcBase = data + pos;
                const bool normalMode = vif1_regs.mode == 0u;
                if (!maskEnable && normalMode && vn == 3u && vl == 0u && cl >= wl)
                {
                    // Copy each run of complete quadwords, preserving STCYCL's
                    // gaps and the wrap at the end of VU1 memory.
                    const uint32_t vectorsPerRun = cl == wl ? writeVectorCount : wl;
                    uint32_t remaining = writeVectorCount;
                    while (remaining != 0u)
                    {
                        const uint32_t vectors = std::min(vectorsPerRun, remaining);
                        const uint32_t firstBytes = std::min(vectors, 1024u - vuAddr) * 16u;
                        const uint32_t runBytes = vectors * 16u;
                        std::memcpy(m_vu1Data + vuAddr * 16u, srcBase, firstBytes);
                        if (firstBytes != runBytes)
                            std::memcpy(m_vu1Data, srcBase + firstBytes, runBytes - firstBytes);
                        vuAddr = (vuAddr + cl) & 0x3FFu;
                        srcBase += runBytes;
                        remaining -= vectors;
                    }
                    pos += totalBytes;
                    continue;
                }

                if (normalMode && cl >= wl && vl <= 2u)
                {
                    // This mode reads a source vector for every write, with
                    // STCYCL gaps and optional row, column and write-protect masks.
                    constexpr auto unpackers = std::array{
                        std::array{unpackNormal<1, 4>, unpackNormal<1, 2>, unpackNormal<1, 1>},
                        std::array{unpackNormal<2, 4>, unpackNormal<2, 2>, unpackNormal<2, 1>},
                        std::array{unpackNormal<3, 4>, unpackNormal<3, 2>, unpackNormal<3, 1>},
                        std::array{unpackNormal<4, 4>, unpackNormal<4, 2>, unpackNormal<4, 1>}};
                    unpackers[vn][vl]({m_vu1Data, srcBase, vuAddr, writeVectorCount, cl, wl,
                                       maskEnable ? vif1_regs.mask : 0u, pos, totalBytes,
                                       zeroExtend, vif1_regs.row, vif1_regs.col});
                    pos += totalBytes;
                    continue;
                }

                uint32_t srcIndex = 0u;
                uint32_t destination = vuAddr;
                uint32_t writesInCycle = 0u;
                const uint32_t cycleSkip = cl >= wl ? cl - wl : 0u;
                for (uint32_t writeIndex = 0; writeIndex < writeVectorCount; ++writeIndex)
                {
                    const uint32_t cyclePos = writesInCycle++;
                    const bool sourceAvailable = (cl >= wl) || (cyclePos < cl);
                    const uint32_t destOff = (destination++ & 0x3FFu) * 16u;
                    if (writesInCycle == wl)
                    {
                        writesInCycle = 0u;
                        destination += cycleSkip;
                    }
                    if (destOff + 16u > PS2_VU1_DATA_SIZE)
                    {
                        if (sourceAvailable && srcIndex < sourceVectorCount)
                            ++srcIndex;
                        continue;
                    }

                    uint32_t lanes[4] = {0u, 0u, 0u, 0u};
                    std::memcpy(lanes, m_vu1Data + destOff, sizeof(lanes));
                    uint32_t decompressed[4] = {lanes[0], lanes[1], lanes[2], lanes[3]};
                    bool decoded = false;

                    const uint8_t *srcVec = nullptr;
                    if (sourceAvailable && srcIndex < sourceVectorCount)
                    {
                        srcVec = srcBase + srcIndex * bytesPerVector;
                        ++srcIndex;
                        decoded = true;
                    }

                    auto extend16 = [&](uint16_t raw) -> uint32_t
                    {
                        if (zeroExtend)
                            return static_cast<uint32_t>(raw);
                        return static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(raw)));
                    };

                    auto extend8 = [&](uint8_t raw) -> uint32_t
                    {
                        if (zeroExtend)
                            return static_cast<uint32_t>(raw);
                        return static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(raw)));
                    };

                    bool handledFormat = true;
                    if (!decoded)
                    {
                        handledFormat = false;
                    }
                    else if (vl == 0u)
                    {
                        if (components == 1)
                        {
                            uint32_t scalar = 0;
                            std::memcpy(&scalar, srcVec, sizeof(scalar));
                            decompressed[0] = scalar;
                            decompressed[1] = scalar;
                            decompressed[2] = scalar;
                            decompressed[3] = scalar;
                        }
                        else
                        {
                            const uint32_t limit = (components > 4) ? 4u : static_cast<uint32_t>(components);
                            for (uint32_t c = 0; c < limit; ++c)
                            {
                                uint32_t scalar = 0;
                                std::memcpy(&scalar, srcVec + c * 4u, sizeof(scalar));
                                decompressed[c] = scalar;
                            }
                        }
                    }
                    else if (vl == 1u)
                    {
                        if (components == 1)
                        {
                            uint16_t raw = 0;
                            std::memcpy(&raw, srcVec, sizeof(raw));
                            const uint32_t scalar = extend16(raw);
                            decompressed[0] = scalar;
                            decompressed[1] = scalar;
                            decompressed[2] = scalar;
                            decompressed[3] = scalar;
                        }
                        else
                        {
                            const uint32_t limit = (components > 4) ? 4u : static_cast<uint32_t>(components);
                            for (uint32_t c = 0; c < limit; ++c)
                            {
                                uint16_t raw = 0;
                                std::memcpy(&raw, srcVec + c * 2u, sizeof(raw));
                                decompressed[c] = extend16(raw);
                            }
                        }
                    }
                    else if (vl == 2u)
                    {
                        if (components == 1)
                        {
                            const uint32_t scalar = extend8(srcVec[0]);
                            decompressed[0] = scalar;
                            decompressed[1] = scalar;
                            decompressed[2] = scalar;
                            decompressed[3] = scalar;
                        }
                        else
                        {
                            const uint32_t limit = (components > 4) ? 4u : static_cast<uint32_t>(components);
                            for (uint32_t c = 0; c < limit; ++c)
                            {
                                decompressed[c] = extend8(srcVec[c]);
                            }
                        }
                    }
                    else if (vl == 3u && vn == 3u)
                    {
                        // V4-5: packed color-like format in a single 16-bit value.
                        uint16_t packed = 0;
                        std::memcpy(&packed, srcVec, sizeof(packed));
                        decompressed[0] = (packed & 0x1Fu) << 3u;
                        decompressed[1] = ((packed >> 5u) & 0x1Fu) << 3u;
                        decompressed[2] = ((packed >> 10u) & 0x1Fu) << 3u;
                        decompressed[3] = (packed >> 15u) << 7u;
                    }
                    else
                    {
                        handledFormat = false;
                    }
                    if (handledFormat && components == 2)
                    {
                        decompressed[2] = decompressed[0];
                        decompressed[3] = decompressed[1];
                    }
                    if (handledFormat && components == 3)
                    {
                        decompressed[3] = 0;
                        const uint32_t end = srcIndex * bytesPerVector;
                        const uint32_t scalarBytes = bytesPerVector / 3u;
                        if (((pos + end) & 15u) != 0u && end + scalarBytes <= totalBytes)
                        {
                            if (scalarBytes == 4u)
                                std::memcpy(&decompressed[3], srcBase + end, 4u);
                            else if (scalarBytes == 2u)
                            {
                                uint16_t raw = 0;
                                std::memcpy(&raw, srcBase + end, 2u);
                                decompressed[3] = extend16(raw);
                            }
                            else
                                decompressed[3] = extend8(srcBase[end]);
                        }
                    }

                    // Unknown compressed format fallback: preserve legacy raw-copy behavior.
                    if (!handledFormat && decoded && !maskEnable && normalMode)
                    {
                        uint32_t copyBytes = (bytesPerVector < 16u) ? bytesPerVector : 16u;
                        std::memcpy(m_vu1Data + destOff, srcVec, copyBytes);
                        continue;
                    }

                    const bool canAdd = (vl != 3u || vn != 3u);
                    const uint32_t mode = canAdd ? (vif1_regs.mode & 3u) : 0u;
                    const uint32_t colIdx = (cyclePos > 3u) ? 3u : cyclePos;
                    const uint32_t maskCycle = (cyclePos > 3u) ? 3u : cyclePos;

                    for (uint32_t field = 0u; field < 4u; ++field)
                    {
                        uint32_t maskSpec = 0u;
                        if (maskEnable)
                        {
                            const uint32_t shift = ((maskCycle * 4u) + field) * 2u;
                            maskSpec = (vif1_regs.mask >> shift) & 0x3u;
                        }

                        // In fill-write cycles with suspended source reads, treat raw-data selections as row-fill.
                        if (!decoded && maskSpec == 0u)
                            maskSpec = 1u;

                        uint32_t writeVal = lanes[field];
                        if (maskSpec == 0u)
                        {
                            if (handledFormat)
                            {
                                writeVal = decompressed[field];
                                if (canAdd && (mode == 1u || mode == 2u))
                                {
                                    writeVal = writeVal + vif1_regs.row[field];
                                    if (mode == 2u)
                                        vif1_regs.row[field] = writeVal;
                                }
                                else if (mode == 3u)
                                    vif1_regs.row[field] = writeVal;
                            }
                        }
                        else if (maskSpec == 1u)
                        {
                            writeVal = vif1_regs.row[field];
                        }
                        else if (maskSpec == 2u)
                        {
                            writeVal = vif1_regs.col[colIdx];
                        }
                        else
                        {
                            continue; // write-protect
                        }

                        lanes[field] = writeVal;
                    }

                    std::memcpy(m_vu1Data + destOff, lanes, sizeof(lanes));
                }
            }
            pos += totalBytes;
            continue;
        }
        else if (vpn3Arcade)
        {
            // Payload bytes after the error cannot be interpreted as VIF commands.
            const uint32_t resume = nextMeshBatch(pos);
            static thread_local unsigned reports = 0;
            if (reports < 12)
            {
                ++reports;
                std::fprintf(stderr, "[VIF1] dropped damaged batch at %04x/%04x (code %08x, resume %04x)\n",
                             commandOffset, sizeBytes, cmd, resume);
            }
            if (resume == sizeBytes)
                return;

            vif1_regs.cycle = 0x0404u;
            advanceVu1Buffers(); // Account for the rejected batch's MSCAL without executing it.
            pos = resume;
        }
    }
}
