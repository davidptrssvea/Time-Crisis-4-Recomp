#pragma once

#include <cstdint>
#include <vector>

struct GSRegisters;

namespace ps2x::hardware_gs
{
    class ScopedPacketBatch
    {
    public:
        ScopedPacketBatch();
        ~ScopedPacketBatch();
        ScopedPacketBatch(const ScopedPacketBatch &) = delete;
        ScopedPacketBatch &operator=(const ScopedPacketBatch &) = delete;
    };

    bool open(void *window);
    void close();
    bool active();
    uint64_t completedFrames();
    void resize(int width, int height);
    void setDisplayOptions(bool fxaa, int af, bool vsync, int sharpness);
    void setRasterScale(int scale);
    void sendPacket(const uint8_t *data, uint32_t size);
    void sendRegister(uint8_t address, uint64_t value);
    void sendImage(const uint64_t (&registers)[4], const uint8_t *data, uint32_t size);
    void vsync(const GSRegisters &registers);
    bool readFrame(std::vector<uint8_t> &pixels, uint32_t &width, uint32_t &height,
                   int outputWidth = 0, int outputHeight = 0);
}
