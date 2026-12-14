#include "runtime/gs/ps2_gif_arbiter.h"
#include "../tc4_gif_capture.inl"
#include <algorithm>
#include <cstring>
#include <iterator>

GifArbiter::GifArbiter(ProcessPacketFn processFn)
    : m_processFn(std::move(processFn))
{
}

bool GifArbiter::hasImageTag(const uint8_t *data, uint32_t sizeBytes)
{
    while (sizeBytes >= 16u)
    {
        uint64_t tag;
        std::memcpy(&tag, data, sizeof(tag));
        const uint32_t loops = tag & 0x7fffu;
        const uint32_t format = (tag >> 58u) & 3u;
        if (format >= 2u && loops != 0u)
            return true;
        const uint32_t encodedRegisters = tag >> 60u;
        const uint32_t entries = loops * (encodedRegisters ? encodedRegisters : 16u);
        const uint32_t packetBytes = (1u + (format == 0u ? entries : (entries + 1u) / 2u)) * 16u;
        if (packetBytes > sizeBytes)
            return false;
        data += packetBytes;
        sizeBytes -= packetBytes;
    }
    return false;
}

void GifArbiter::submit(GifPathId pathId, const uint8_t *data, uint32_t sizeBytes, bool path2DirectHl)
{
    if (!data || sizeBytes < 16 || !m_processFn)
        return;

    GifArbiterPacket pkt;
    pkt.pathId = pathId;
    pkt.path2DirectHl = (pathId == GifPathId::Path2) && path2DirectHl;
    pkt.path3Image = (pathId == GifPathId::Path3) && hasImageTag(data, sizeBytes);
    pkt.data.resize(sizeBytes);
    std::memcpy(pkt.data.data(), data, sizeBytes);
    m_queue.push_back(std::move(pkt));
}

bool GifArbiter::tryProcessImmediate(const uint8_t *data, uint32_t sizeBytes)
{
    if (!m_queue.empty() || !m_processFn || !data || sizeBytes < 16u)
        return false;
    m_processFn(data, sizeBytes);
    return true;
}

GifArbiter::PacketView GifArbiter::assemblePacket(GifPathId path, const uint8_t *data, uint32_t sizeBytes)
{
    if (sizeBytes < 16u || (sizeBytes & 15u) != 0u)
        return {data, 0u};
    tc4_gif_capture::record(static_cast<uint32_t>(path), data, sizeBytes);
    auto &partial = m_partialPackets[static_cast<unsigned>(path) - 1];
    if (!partial.tail.empty())
    {
        partial.joined.swap(partial.tail);
        partial.tail.clear();
        partial.joined.insert(partial.joined.end(), data, data + sizeBytes);
        data = partial.joined.data();
        sizeBytes = static_cast<uint32_t>(partial.joined.size());
    }

    // Keep an unfinished transfer together, including the registers that set
    // its destination. A different path can write those same GS registers.
    uint32_t transferStart = sizeBytes;
    for (uint32_t offset = 0u; offset < sizeBytes;)
    {
        const uint32_t tagOffset = offset;
        uint64_t tag;
        std::memcpy(&tag, data + offset, sizeof(tag));
        offset += 16u;
        const uint32_t loops = tag & 0x7fffu;
        // TC4 clears the reserved GIFtag bits. A payload seen at a tag
        // boundary can otherwise prescribe a large, unrelated transfer.
        if (loops != 0u && (tag & 0x00003fffffff0000ull) != 0u)
            return {data, std::min(tagOffset, transferStart)};
        const uint32_t format = (tag >> 58u) & 3u;
        const uint32_t encodedRegisters = tag >> 60u;
        const uint32_t registers = encodedRegisters ? encodedRegisters : 16u;
        const uint32_t qwords = format == 0u ? loops * registers :
                                format == 1u ? (loops * registers + 1u) / 2u : loops;
        const uint32_t available = (sizeBytes - offset) / 16u;
        if (qwords > available)
        {
            // VIF DIRECT and DMA transfer boundaries can split any GIFtag,
            // including IMAGE. Carry the original tag and its payload together.
            if (path != GifPathId::Path1)
                partial.tail.assign(data + std::min(tagOffset, transferStart), data + sizeBytes);
            return {data, std::min(tagOffset, transferStart)};
        }
        if (format == 0u && loops != 0u)
        {
            uint64_t descriptors;
            std::memcpy(&descriptors, data + tagOffset + 8u, sizeof(descriptors));
            for (uint32_t reg = 0u; reg < registers; ++reg)
            {
                if (((descriptors >> (reg * 4u)) & 0xfu) != 0xeu)
                    continue;
                for (uint32_t qw = reg; qw < qwords; qw += registers)
                {
                    uint64_t address;
                    std::memcpy(&address, data + offset + qw * 16u + 8u, sizeof(address));
                    if (address > 0xffu)
                        return {data, std::min(tagOffset, transferStart)};
                    if (path != GifPathId::Path1 && address >= 0x50u && address <= 0x53u)
                        transferStart = std::min(tagOffset, transferStart);
                }
            }
        }
        offset += qwords * 16u;
        if ((tag & 0x8000u) != 0u)
            transferStart = sizeBytes;
    }
    if (transferStart < sizeBytes)
        partial.tail.assign(data + transferStart, data + sizeBytes);
    return {data, transferStart};
}

void GifArbiter::drain()
{
    if (!m_processFn || m_queue.empty())
        return;

    const auto emit = [&](const GifArbiterPacket &packet)
    {
        m_processFn(packet.data.data(), static_cast<uint32_t>(packet.data.size()));
    };
    const auto directHl = std::find_if(m_queue.cbegin(), m_queue.cend(),
                                       [](const GifArbiterPacket &packet) { return packet.path2DirectHl; });
    auto path3Resume = m_queue.cbegin();
    if (directHl != m_queue.cend())
    {
        // DIRECTHL waits for an earlier PATH3 image and its transfer setup.
        // Moving the image by itself can detach it from the registers that set its destination.
        for (auto packet = m_queue.cbegin(); packet != directHl; ++packet)
            if (packet->path3Image)
                path3Resume = std::next(packet);
    }
    for (const auto &packet : m_queue)
        if (packet.pathId == GifPathId::Path1)
            emit(packet);
    for (auto packet = m_queue.cbegin(); packet != m_queue.cend(); ++packet)
    {
        if (packet->pathId != GifPathId::Path2)
            continue;
        if (packet == directHl)
            for (auto pending = m_queue.cbegin(); pending != path3Resume; ++pending)
                if (pending->pathId == GifPathId::Path3)
                    emit(*pending);
        emit(*packet);
    }
    for (auto packet = path3Resume; packet != m_queue.cend(); ++packet)
        if (packet->pathId == GifPathId::Path3)
            emit(*packet);
    m_queue.clear();
}
