#include "runtime/gs/gs_kzgs_backend.h"
#include "runtime/ps2_memory.h"
#include "runtime/vpn3_aspect.h"
#include "runtime/vpn3_resolution.h"
#include "kzgs.h"
#include "vpn3_lightgun_frame.h"

#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace ps2x::hardware_gs
{
    namespace
    {
        alignas(16) std::array<uint8_t, 0x2000> privilegedRegisters{};
        std::atomic<uint64_t> renderedFrames{0u};
        std::atomic<uint64_t> gsIdleMicroseconds{0u};
        std::atomic<uint64_t> gsQueueWaitMicroseconds{0u};
        std::atomic<uint64_t> gsRingWaitMicroseconds{0u};
        bool profileGs = false;
        KzgsConfig config;
        // A TC4 scene sends several MiB per frame. Group complete tags to
        // avoid waking the GS consumer on every small group of primitives.
        constexpr uint32_t kPacketBatchBytes = 256u * 1024u;
        alignas(16) thread_local std::array<uint8_t, kPacketBatchBytes> packetBatch;
        thread_local uint32_t batchedBytes = 0u;
        thread_local bool batchPackets = false;
        const char *scanoutTestFile = nullptr;
        std::atomic<bool> ignoreScanMask{false};
        std::array<std::atomic<unsigned>, 4> scanMasks{};

        void traceRenderer(int event, uint32_t idleMicroseconds)
        {
            if (event == 4)
                renderedFrames.fetch_add(1u, std::memory_order_relaxed);
            if (!profileGs)
                return;
            using Clock = std::chrono::steady_clock;
            thread_local Clock::time_point queueStart;
            thread_local Clock::time_point ringStart;
            if (event == 2)
                gsIdleMicroseconds.fetch_add(idleMicroseconds, std::memory_order_relaxed);
            else if (event == 5)
                queueStart = Clock::now();
            else if (event == 7)
                ringStart = Clock::now();
            else if (event == 6 || event == 8)
            {
                auto &total = event == 6 ? gsQueueWaitMicroseconds : gsRingWaitMicroseconds;
                const auto start = event == 6 ? queueStart : ringStart;
                const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start);
                total.fetch_add(elapsed.count(), std::memory_order_relaxed);
            }
        }

        const uint8_t *inspectScanMask(const uint8_t *source, uint32_t size)
        {
            thread_local std::vector<uint8_t> adjusted;
            bool copying = false;
            const bool ignore = ignoreScanMask.load(std::memory_order_relaxed);
            uint32_t offset = 0;
            while (size - offset >= 16u)
            {
                uint64_t header, registers;
                std::memcpy(&header, source + offset, 8);
                std::memcpy(&registers, source + offset + 8u, 8);
                offset += 16u;
                const uint32_t loops = header & 0x7fffu;
                const uint32_t format = (header >> 58u) & 3u;
                const uint32_t encodedRegisters = header >> 60u;
                const uint32_t count = encodedRegisters ? encodedRegisters : 16u;
                const uint32_t bytes = format == 0u ? loops * count * 16u :
                    format == 1u ? ((loops * count + 1u) / 2u) * 16u : loops * 16u;
                if (bytes > size - offset)
                    break;
                if (format == 0u)
                {
                    for (uint32_t item = 0; item < count; ++item)
                    {
                        if (((registers >> (item * 4u)) & 0xfu) != 0xeu)
                            continue;
                        for (uint32_t slot = offset + item * 16u; slot < offset + bytes; slot += count * 16u)
                        {
                            if ((source[slot + 8u] & 0x7fu) != 0x22u)
                                continue;
                            const unsigned mask = source[slot] & 3u;
                            scanMasks[mask].fetch_add(1, std::memory_order_relaxed);
                            if (ignore && mask != 0u)
                            {
                                if (!copying)
                                {
                                    adjusted.assign(source, source + size);
                                    copying = true;
                                }
                                adjusted[slot] &= 0xfcu;
                            }
                        }
                    }
                }
                offset += bytes;
            }
            return copying ? adjusted.data() : source;
        }

        void flushPacketBatch()
        {
            if (batchedBytes == 0u)
                return;
            kzgsGifTransfer(3, packetBatch.data(), batchedBytes / 16u);
            batchedBytes = 0u;
        }

        bool isCompleteGifSequence(const uint8_t *data, uint32_t size)
        {
            uint32_t remaining = size / 16u;
            while (remaining > 0u)
            {
                uint64_t tag;
                std::memcpy(&tag, data, sizeof(tag));
                const uint32_t loops = tag & 0x7fffu;
                const uint32_t format = (tag >> 58u) & 3u;
                const uint32_t registerCount = tag >> 60u;
                const uint32_t registers = registerCount ? registerCount : 16u;
                uint32_t payload = loops;
                if (format == 0u)
                    payload = loops * registers;
                else if (format == 1u)
                    payload = (loops * registers + 1u) / 2u;
                if (payload >= remaining)
                    return false;
                remaining -= payload + 1u;
                data += (payload + 1u) * 16u;
            }
            return true;
        }

        void storeRegister(uint32_t offset, uint64_t value)
        {
            std::memcpy(privilegedRegisters.data() + offset, &value, sizeof(value));
        }
    }

    bool open(void *window)
    {
        if (!std::getenv("PS2X_KZGS"))
            return false;
        privilegedRegisters.fill(0u);
        renderedFrames.store(0u, std::memory_order_relaxed);
        profileGs = std::getenv("TC4_SUPER_SYSTEM256") && std::getenv("PS2X_PERF_LOG");
        gsIdleMicroseconds.store(0u, std::memory_order_relaxed);
        gsQueueWaitMicroseconds.store(0u, std::memory_order_relaxed);
        gsRingWaitMicroseconds.store(0u, std::memory_order_relaxed);
        config = KzgsConfig{};
        scanoutTestFile = std::getenv("VPN3_HIDDEN_PROBE") && std::getenv("TC4_SUPER_SYSTEM256")
            ? std::getenv("TC4_TEST_SCANOUT_FILE") : nullptr;
        if (std::getenv("TC4_TEST_GS_SOFTWARE"))
            config.renderer = KzgsRenderer::Software;
        const float aspect = vpn3::selectedAspect();
        if (aspect == 16.0f / 9.0f)
            config.aspect = KzgsAspect::Ratio16_9;
        vpn3::lightgunAspectWidth().store(aspect == 16.0f / 9.0f ? 16 : aspect == 14.0f / 9.0f ? 14 : 4,
                                         std::memory_order_relaxed);
        const char *vsync = std::getenv("VPN3_VSYNC");
        config.vsync = vsync && std::string_view(vsync) == "1";
        config.disableShaderCache = true;
        if (const char *cache = std::getenv("PS2X_KZGS_CACHE"); cache && *cache)
        {
            config.cacheDir = cache;
            config.disableShaderCache = false;
        }
        config.halfPixelOffset = 0;
        config.nativeScaling = 0;
        config.vertexShaderExpand = false;
        const char* latency = std::getenv("TC4_LOW_LATENCY");
        // Two local swap chains share a GPU. Preserve late gun sampling
        // without serializing both cabinets on a one-frame present queue.
        const bool local = std::getenv("TC4_LINK_LOCAL") != nullptr;
        const bool low = latency && std::string_view(latency) == "1";
        config.maxQueuedFrames = low && !local ? 1 : 2;
        if (low && local)
            std::fprintf(stderr, "[GS] Local Low Latency: late gun sampling, two-frame queue\n");
        const vpn3::Resolution &resolution = vpn3::selectedResolution();
        config.upscale = vpn3::rasterForSession(resolution);
        config.casSharpness = vpn3::sharpness();
        if (const char *aa = std::getenv("VPN3_AA"))
            config.fxaa = std::string_view(aa) == "fxaa";
        if (const char *af = std::getenv("VPN3_AF"))
        {
            int level = 0;
            const char *end = af + std::strlen(af);
            const auto result = std::from_chars(af, end, level);
            if (result.ec == std::errc{} && result.ptr == end &&
                (level == 2 || level == 4 || level == 8 || level == 16))
                config.anisotropy = level;
        }
        if (std::getenv("VPN3_HIDDEN_PROBE") && !std::getenv("VPN3_RESOLUTION"))
        {
            const char *scale = std::getenv("VPN3_TEST_RENDER_SCALE");
            if (scale && scale[0] >= '1' && scale[0] <= '3' && scale[1] == '\0')
            {
                config.upscale = scale[0] - '0';
                std::fprintf(stderr, "[GS] hidden render scale %dx\n", config.upscale);
            }
        }
        if (const char *resources = std::getenv("PS2X_KZGS_RESOURCES"))
            config.resourcesDir = resources;
        kzgsSetLogCallback([](int, const char *line)
                           { std::fprintf(stderr, "[GS] %s\n", line); });
        kzgsSetTraceHook(traceRenderer);
        std::string error;
        if (!kzgsOpen(window, config, privilegedRegisters.data(), &error))
        {
            std::fprintf(stderr, "[GS] Direct3D 11 initialization failed: %s\n", error.c_str());
            return false;
        }
        kzgsSetWideRatio(aspect == 14.0f / 9.0f ? aspect : 0.0f);
        std::fprintf(stderr, "[GS] Direct3D 11 enabled (internal raster scale %dx)\n", config.upscale);
        std::fprintf(stderr, "[GS] AA=%s AF=%d CAS=%d\n", config.fxaa ? "FXAA" : "off", config.anisotropy, config.casSharpness);
        std::fprintf(stderr, "[GS] VSync %s\n", config.vsync ? "on" : "off");
        return true;
    }

    void close() { kzgsClose(); }
    bool active() { return kzgsIsOpen(); }
    uint64_t completedFrames() { return renderedFrames.load(std::memory_order_relaxed); }
    void resize(int width, int height) { kzgsResize(width, height); }

    void setDisplayOptions(bool fxaa, int af, bool vsync, int sharpness)
    {
        if (config.fxaa == fxaa && config.anisotropy == af && config.vsync == vsync && config.casSharpness == sharpness)
            return;
        config.fxaa = fxaa;
        config.anisotropy = af;
        config.vsync = vsync;
        config.casSharpness = sharpness;
        kzgsUpdateConfig(config);
    }

    void setRasterScale(int scale)
    {
        if (config.upscale != scale)
        {
            config.upscale = scale;
            kzgsUpdateConfig(config);
        }
    }

    ScopedPacketBatch::ScopedPacketBatch()
    {
        // The worker is the ordered producer for the entire job. Flush before
        // reporting DMA completion so the EE cannot overtake the submitted data.
        static const bool enabled = std::getenv("TC4_SUPER_SYSTEM256") && !std::getenv("TC4_TEST_UNBATCHED_GIF");
        batchPackets = enabled && active();
    }

    ScopedPacketBatch::~ScopedPacketBatch()
    {
        flushPacketBatch();
        batchPackets = false;
    }

    void sendPacket(const uint8_t *data, uint32_t size)
    {
        if (size < 16u || (size & 15u) != 0u)
            return;
        if (scanoutTestFile)
            data = inspectScanMask(data, size);
        // KzGS's path 3 consumes successive complete tags in one call. An
        // incomplete packet still needs its own call to reset the GIF parser.
        if (batchPackets && size <= kPacketBatchBytes && isCompleteGifSequence(data, size))
        {
            if (size > kPacketBatchBytes - batchedBytes)
                flushPacketBatch();
            std::memcpy(packetBatch.data() + batchedBytes, data, size);
            batchedBytes += size;
            return;
        }
        flushPacketBatch();
        kzgsGifTransfer(3, data, size / 16u);
    }

    void sendRegister(uint8_t address, uint64_t value)
    {
        const uint64_t packet[] = {0x1000000000008001ull, 0x0Eu, value, address};
        sendPacket(reinterpret_cast<const uint8_t *>(packet), sizeof(packet));
    }

    void sendImage(const uint64_t (&registers)[4], const uint8_t *data, uint32_t size)
    {
        if (!data || size == 0u || (size & 15u) != 0u || size / 16u > 0x7FFFu)
            return;
        const uint64_t header[] = {
            0x1000000000000004ull, 0x0Eu, registers[0], 0x50u,
            registers[1], 0x51u, registers[2], 0x52u, registers[3], 0x53u,
            (2ull << 58u) | 0x8000u | (size / 16u), 0u};
        thread_local std::vector<uint8_t> packet;
        packet.resize(sizeof(header) + size);
        std::memcpy(packet.data(), header, sizeof(header));
        std::memcpy(packet.data() + sizeof(header), data, size);
        sendPacket(packet.data(), static_cast<uint32_t>(packet.size()));
    }

    void vsync(const GSRegisters &registers)
    {
        if (!active())
            return;
        // libgraph's ResetGraph stub leaves the CRT timings unset. Provide the
        // Export board's NTSC defaults so frame mode reads 224 source lines.
        constexpr uint64_t ntscSmode1 = 0x0000000740834504ull;
        constexpr uint64_t ntscSyncv = 0x00C7800601A01801ull;
        uint64_t smode1 = registers.smode1 ? registers.smode1 : ntscSmode1;
        uint64_t smode2 = registers.smode2;
        uint64_t srfsh = registers.srfsh;
        uint64_t synch1 = registers.synch1;
        uint64_t synch2 = registers.synch2;
        uint64_t dispfb1 = registers.dispfb1;
        uint64_t display1 = registers.display1;
        if (scanoutTestFile)
        {
            static std::string mode;
            const uint64_t frame = registers.vsyncTick.load(std::memory_order_relaxed);
            if (frame % 30u == 0u)
            {
                std::ifstream input(scanoutTestFile);
                std::string next;
                input >> next;
                if (next != mode)
                {
                    mode = std::move(next);
                    ignoreScanMask.store(mode == "mask-off", std::memory_order_relaxed);
                    // Clear any mask latched before the diagnostic was activated.
                    if (mode == "mask-off")
                        sendRegister(0x22u, 0u);
                    KzgsConfig testConfig = config;
                    if (mode == "bob")
                        testConfig.interlaceMode = 4;
                    else if (mode == "weave")
                        testConfig.interlaceMode = 2;
                    else if (mode == "progressive")
                        testConfig.interlaceMode = 1;
                    else if (mode == "software")
                        testConfig.renderer = KzgsRenderer::Software;
                    else if (mode == "dx12")
                        testConfig.renderer = KzgsRenderer::D3D12;
                    else if (mode == "no-antiblur")
                        testConfig.pcrtcAntiBlur = false;
                    kzgsUpdateConfig(testConfig);
                    std::fprintf(stderr, "[TC4 scanout] frame %llu mode %s\n",
                                 static_cast<unsigned long long>(frame), mode.c_str());
                }
            }
            if (mode == "arcade-timings")
            {
                // Match the NTSC timing and inactive readout circuit from the reference System 256 state.
                smode1 = 0x0000000740814504ull;
                srfsh = 8u;
                synch1 = 0x0007f5b61f06f040ull;
                synch2 = 0x0033a4d8u;
                if ((registers.pmode & 3u) == 2u)
                    dispfb1 = display1 = 0u;
            }
            if (frame % 180u == 0u)
            {
                std::array<unsigned, 4> counts;
                for (unsigned index = 0; index < counts.size(); ++index)
                    counts[index] = scanMasks[index].exchange(0, std::memory_order_relaxed);
                std::fprintf(stderr, "[TC4 scanout] frame %llu SMODE2=%llx PMODE=%llx FBP=%llx/%llx SCANMSK=%u/%u/%u/%u\n",
                             static_cast<unsigned long long>(frame), static_cast<unsigned long long>(smode2),
                             static_cast<unsigned long long>(registers.pmode), static_cast<unsigned long long>(registers.dispfb1),
                             static_cast<unsigned long long>(registers.dispfb2), counts[0], counts[1], counts[2], counts[3]);
            }
        }
        const uint64_t display[] = {
            registers.pmode, smode1, smode2, srfsh, synch1, synch2,
            registers.syncv ? registers.syncv : ntscSyncv, dispfb1,
            display1, registers.dispfb2, registers.display2, registers.extbuf,
            registers.extdata, registers.extwrite, registers.bgcolor};
        for (uint32_t index = 0u; index < std::size(display); ++index)
            storeRegister(index * 16u, display[index]);
        const uint64_t csr = registers.csr.load(std::memory_order_relaxed);
        storeRegister(0x1000u, csr);
        storeRegister(0x1010u, registers.imr);
        storeRegister(0x1040u, registers.busdir);
        storeRegister(0x1080u, registers.siglblid);
        kzgsVsync((csr & 0x2000u) == 0u ? 1 : 0, true, vpn3::selectedAspect() == 14.0f / 9.0f);
        if (profileGs)
        {
            const auto frame = registers.vsyncTick.load(std::memory_order_relaxed);
            if (frame % 300u == 0u)
                std::fprintf(stderr, "[TC4 GS perf] frame=%llu idle_ms=%.2f queue_wait_ms=%.2f ring_wait_ms=%.2f\n",
                             static_cast<unsigned long long>(frame), gsIdleMicroseconds.exchange(0u) / 1000.0,
                             gsQueueWaitMicroseconds.exchange(0u) / 1000.0, gsRingWaitMicroseconds.exchange(0u) / 1000.0);
        }
    }

    bool readFrame(std::vector<uint8_t> &pixels, uint32_t &width, uint32_t &height,
                   int outputWidth, int outputHeight)
    {
        int w = 0;
        int h = 0;
        if (!kzgsReadback(pixels, w, h, outputWidth, outputHeight) || w <= 0 || h <= 0)
            return false;
        width = static_cast<uint32_t>(w);
        height = static_cast<uint32_t>(h);
        return true;
    }
}
