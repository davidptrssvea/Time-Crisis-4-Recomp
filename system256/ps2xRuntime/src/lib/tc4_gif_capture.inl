#pragma once

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <mutex>

namespace tc4_gif_capture
{
    inline std::atomic<bool> recording{false};
    inline std::mutex fileMutex;
    inline FILE *file = nullptr;
    inline uint64_t openFrame = 0;
    inline uint32_t bytesWritten = 0;
    constexpr uint32_t maxBytesPerFrame = 48u * 1024u * 1024u;

    inline std::atomic<uint64_t> uploadFrame{0};
    inline FILE *uploadFile = nullptr;
    inline uint64_t uploadBytes = 0;

    inline void setUploadFrame(uint64_t frame)
    {
        if (frame == 0 && uploadFrame.exchange(0, std::memory_order_relaxed) != 0)
        {
            std::lock_guard lock(fileMutex);
            if (uploadFile)
                std::fclose(uploadFile);
            uploadFile = nullptr;
        }
        else if (frame != 0)
            uploadFrame.store(frame, std::memory_order_relaxed);
    }

    inline void recordUpload(uint32_t base, uint32_t width, uint32_t format, uint32_t x, uint32_t y,
                             uint32_t pixelsWide, uint32_t pixelsHigh, const uint8_t *data, uint32_t size)
    {
        if (uploadFrame.load(std::memory_order_relaxed) == 0 || base < 0x2000u || base > 0x39ffu)
            return;

        std::lock_guard lock(fileMutex);
        const uint64_t frame = uploadFrame.load(std::memory_order_relaxed);
        const uint32_t copySize = base == 0x2c40u && format == 0u ? 0u : size;
        const uint32_t header[] = {static_cast<uint32_t>(frame), base, width, format, x, y,
                                   pixelsWide, pixelsHigh, size, copySize};
        if (frame == 0 || uploadBytes + sizeof(header) + copySize > 96ull * 1024u * 1024u)
            return;
        if (!uploadFile)
            uploadFile = std::fopen("street-uploads.bin", uploadBytes ? "ab" : "wb");
        if (!uploadFile)
            return;
        std::fwrite(header, sizeof(header), 1, uploadFile);
        if (copySize != 0)
            std::fwrite(data, 1, copySize, uploadFile);
        uploadBytes += sizeof(header) + copySize;
    }

    inline void setFrame(uint64_t frame, bool capture)
    {
        if ((!capture && openFrame == 0) || (capture && frame == openFrame))
            return;

        std::lock_guard lock(fileMutex);
        recording.store(false, std::memory_order_relaxed);
        if (file)
            std::fclose(file);
        file = nullptr;
        openFrame = capture ? frame : 0;
        bytesWritten = 0;
        if (capture)
        {
            char name[64];
            std::snprintf(name, sizeof(name), "gif-frame-%llu.bin", static_cast<unsigned long long>(frame));
            file = std::fopen(name, "wb");
            recording.store(file != nullptr, std::memory_order_release);
        }
    }

    inline void record(uint32_t stream, const uint8_t *data, uint32_t size)
    {
        if (!recording.load(std::memory_order_acquire))
            return;
        std::lock_guard lock(fileMutex);
        const uint32_t header[] = {stream, size};
        if (!file || size + static_cast<uint64_t>(sizeof(header)) > maxBytesPerFrame - bytesWritten)
            return;
        std::fwrite(header, sizeof(header), 1, file);
        std::fwrite(data, 1, size, file);
        bytesWritten += sizeof(header) + size;
    }
}
