#ifndef PS2_GIF_ARBITER_H
#define PS2_GIF_ARBITER_H

#include <array>
#include <cstdint>
#include <functional>
#include <vector>

enum class GifPathId : uint8_t
{
    Path1 = 1,
    Path2 = 2,
    Path3 = 3,
};

struct GifArbiterPacket
{
    GifPathId pathId;
    bool path2DirectHl = false;
    bool path3Image = false;
    std::vector<uint8_t> data;
};

class GifArbiter
{
public:
    using ProcessPacketFn = std::function<void(const uint8_t *, uint32_t)>;

    GifArbiter() = default;
    explicit GifArbiter(ProcessPacketFn processFn);

    void setProcessPacketFn(ProcessPacketFn fn) { m_processFn = std::move(fn); }

    void submit(GifPathId pathId, const uint8_t *data, uint32_t sizeBytes, bool path2DirectHl = false);

    // When no earlier packet is pending, a packet drained immediately can be forwarded without a copy.
    bool tryProcessImmediate(const uint8_t *data, uint32_t sizeBytes);
    struct PacketView
    {
        const uint8_t *data;
        uint32_t sizeBytes;
    };
    PacketView assemblePacket(GifPathId path, const uint8_t *data, uint32_t sizeBytes);
    bool hasPendingPacket(GifPathId path) const { return !m_partialPackets[static_cast<unsigned>(path) - 1].tail.empty(); }
    void resetPacket(GifPathId path) { m_partialPackets[static_cast<unsigned>(path) - 1].tail.clear(); }
    void drain();
    bool empty() const { return m_queue.empty(); }

private:
    ProcessPacketFn m_processFn;
    std::vector<GifArbiterPacket> m_queue;
    struct PartialPacket
    {
        std::vector<uint8_t> tail;
        std::vector<uint8_t> joined;
    };
    std::array<PartialPacket, 3> m_partialPackets;

    static bool hasImageTag(const uint8_t *data, uint32_t sizeBytes);
};

#endif
