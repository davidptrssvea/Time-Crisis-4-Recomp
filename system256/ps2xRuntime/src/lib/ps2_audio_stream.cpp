#include "ps2_audio_stream.h"
#include "tc4_tempo.h"

#include "ps2_host_backend.h"
#include "vpn3_desktop.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <chrono>
#include <thread>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

Spu2FrameRing::Spu2FrameRing(size_t capacityFrames, size_t prebufferFrames, size_t maxLatencyFrames,
                             size_t targetLatencyFrames, double maximumSlowdown)
    : m_samples((capacityFrames + 1u) * 2u),
      m_capacity(capacityFrames + 1u),
      m_prebuffer(std::min(prebufferFrames, capacityFrames)),
      m_maxLatency(std::min(maxLatencyFrames, capacityFrames)),
      m_targetLatency(std::min(targetLatencyFrames, capacityFrames)),
      m_maximumSlowdown(std::clamp(maximumSlowdown, 0.0, 0.25))
{
}

size_t Spu2FrameRing::available() const noexcept
{
    const size_t write = m_writeIndex.load(std::memory_order_acquire);
    const size_t read = m_readIndex.load(std::memory_order_acquire);
    return (write + m_capacity - read) % m_capacity;
}

size_t Spu2FrameRing::push(const int16_t *samples, size_t frames)
{
    const size_t write = m_writeIndex.load(std::memory_order_relaxed);
    const size_t read = m_readIndex.load(std::memory_order_acquire);
    const size_t free = m_capacity - 1u - (write + m_capacity - read) % m_capacity;
    const size_t count = std::min(frames, free);
    for (size_t i = 0; i < count;)
    {
        const size_t index = (write + i) % m_capacity;
        const size_t run = std::min(count - i, m_capacity - index);
        std::memcpy(&m_samples[index * 2u], samples + i * 2u, run * 2u * sizeof(int16_t));
        i += run;
    }
    m_writeIndex.store((write + count) % m_capacity, std::memory_order_release);
    return count;
}

size_t Spu2FrameRing::pop(int16_t *out, size_t frames, bool tally)
{
    size_t read = m_readIndex.load(std::memory_order_relaxed);
    const size_t write = m_writeIndex.load(std::memory_order_acquire);
    size_t queued = (write + m_capacity - read) % m_capacity;

    if (m_starving && queued < m_prebuffer)
    {
        std::memset(out, 0, frames * 2u * sizeof(int16_t));
        return 0u;
    }
    m_starving = false;

    // A synchronous IOP transfer before the results can enqueue almost a
    // second of the outgoing scene in a few callbacks. Only the consumer
    // moves the read cursor. Keep one result buffer plus a callback and blend 5 ms
    // of the old tail into it. Other scene loads retain the full reserve.
    const size_t oldRead = read;
    size_t blend = 0;
    const size_t target = Tc4Tempo::resultTarget + frames;
    if (tally && frames && queued > target + Tc4Tempo::resultTarget && !m_targetLatency)
    {
        blend = std::min<size_t>(240, frames);
        m_latencyDroppedFrames.fetch_add(queued - target, std::memory_order_relaxed);
        read = (read + queued - target) % m_capacity;
        queued = target;
    }
    if (queued > m_maxLatency)
    {
        m_latencyDroppedFrames.fetch_add(queued - m_maxLatency, std::memory_order_relaxed);
        read = (read + queued - m_maxLatency) % m_capacity;
        queued = m_maxLatency;
    }

    // Keep a reserve through short dips. A depleted ring cannot compensate
    // for a slowdown after the current callback has already run out of frames.
    double ratio = 1.0;
    if (m_targetLatency != 0u)
    {
        constexpr double kDeadBand = 0.1;
        constexpr double kMaximumSpeedup = 0.05;
        const double deviation = (static_cast<double>(queued) - static_cast<double>(m_targetLatency)) /
                                 static_cast<double>(m_targetLatency);
        if (deviation > kDeadBand || deviation < -kDeadBand)
            ratio = 1.0 + std::clamp(deviation, -1.0, 1.0) *
                (deviation < 0.0 ? m_maximumSlowdown : kMaximumSpeedup);
    }

    size_t produced = 0u;
    double phase = (ratio == 1.0) ? 0.0 : m_phase;
    if (ratio == 1.0)
    {
        // The steady-state path needs only a copy, split if the ring wraps.
        produced = std::min(frames, queued);
        const size_t first = std::min(produced, m_capacity - read);
        std::memcpy(out, m_samples.data() + read * 2u, first * 2u * sizeof(int16_t));
        if (produced > first)
            std::memcpy(out + first * 2u, m_samples.data(), (produced - first) * 2u * sizeof(int16_t));
        for (size_t i = 0; i < blend; ++i)
        {
            const int weight = static_cast<int>(blend - i - 1);
            const size_t src = (oldRead + i) % m_capacity;
            for (size_t ch = 0; ch < 2; ++ch)
            {
                auto &sample = out[i * 2 + ch];
                sample = static_cast<int16_t>(sample + (m_samples[src * 2 + ch] - sample) *
                                              weight / static_cast<int>(blend));
            }
        }
        phase = static_cast<double>(produced);
    }
    else
    {
        while (produced < frames)
        {
            const size_t base = static_cast<size_t>(phase);
            const double frac = phase - static_cast<double>(base);
            if (base >= queued || (frac > 0.0 && base + 1u >= queued))
                break;
            const size_t offset = read + base;
            const size_t index0 = offset < m_capacity ? offset : offset - m_capacity;
            const size_t index1 = index0 + 1u == m_capacity ? 0u : index0 + 1u;
            for (size_t channel = 0; channel < 2u; ++channel)
            {
                const int16_t s0 = m_samples[index0 * 2u + channel];
                const int16_t s1 = (frac > 0.0) ? m_samples[index1 * 2u + channel] : s0;
                out[produced * 2u + channel] = static_cast<int16_t>(std::lrint(s0 + (s1 - s0) * frac));
            }
            ++produced;
            phase += ratio;
        }
    }
    size_t consumed = static_cast<size_t>(phase);
    if (consumed > queued)
        consumed = queued;
    m_phase = (ratio == 1.0) ? 0.0 : phase - static_cast<double>(consumed);
    m_readIndex.store((read + consumed) % m_capacity, std::memory_order_release);

    if (produced < frames)
    {
        std::memset(out + produced * 2u, 0, (frames - produced) * 2u * sizeof(int16_t));
        m_starving = true;
        m_phase = 0.0;
        m_underruns.fetch_add(1u, std::memory_order_relaxed);
    }
    return produced;
}

void Spu2FrameRing::discard()
{
    m_readIndex.store(m_writeIndex.load(std::memory_order_acquire), std::memory_order_release);
    m_phase = 0.0;
    m_starving = true;
}

namespace
{
    constexpr unsigned int kSpu2SampleRate = 48000u;
    // 250 ms of headroom, 40 ms to (re)start, playback rate held around 100 ms of queue, and never more
    // than 200 ms behind the game. The rate correction handles drift between the IOP and host device.
    constexpr size_t kRingFrames = kSpu2SampleRate / 4u;
    constexpr size_t kPrebufferFrames = kSpu2SampleRate / 25u;
    constexpr size_t kTargetLatencyFrames = kSpu2SampleRate / 10u;
    constexpr size_t kMaxLatencyFrames = kSpu2SampleRate / 5u;

    // raylib audio callbacks carry no user pointer.
    std::atomic<Spu2FrameRing *> g_activeRing{nullptr};
    std::atomic<uint64_t> g_deviceFrames{0};
    std::atomic<bool> g_spu2Paused{false};
    std::atomic<bool> g_tc4Results{false};
    std::atomic<unsigned> g_pauseGeneration{0};

    std::atomic<int> &masterVolume()
    {
        static std::atomic<int> percent{vpn3::setting("VPN3_VOLUME_MASTER", 100, 0, 400)};
        return percent;
    }

#if !defined(PLATFORM_VITA)
    void fillHostAudio(void *buffer, unsigned int frames)
    {
        Spu2FrameRing *ring = g_activeRing.load(std::memory_order_acquire);
        const bool paused = g_spu2Paused.load(std::memory_order_acquire);
        if (!ring || paused)
        {
            if (ring)
                ring->discard();
            std::memset(buffer, 0, static_cast<size_t>(frames) * 2u * sizeof(int16_t));
            return;
        }
        ring->pop(static_cast<int16_t *>(buffer), frames, g_tc4Results.load(std::memory_order_relaxed));
        g_deviceFrames.fetch_add(frames, std::memory_order_relaxed);
    }
#endif
}

void spu2AudioSetMasterVolume(int percent)
{
    masterVolume().store(percent, std::memory_order_relaxed);
}

void tc4SetResultsAudio(bool active)
{
    g_tc4Results.store(active, std::memory_order_relaxed);
}

void spu2AudioSetPaused(bool paused)
{
    g_spu2Paused.store(paused, std::memory_order_release);
    if (paused)
        g_pauseGeneration.fetch_add(1, std::memory_order_release);
}

namespace
{
    std::atomic<uint64_t> g_pushedFrames{0};
}

uint64_t spu2AudioPushedFrames()
{
    return g_pushedFrames.load(std::memory_order_relaxed);
}

uint64_t spu2AudioUnderruns()
{
    const Spu2FrameRing *ring = g_activeRing.load(std::memory_order_acquire);
    return ring ? ring->underruns() : 0u;
}

uint64_t spu2AudioLatencyDroppedFrames()
{
    const Spu2FrameRing *ring = g_activeRing.load(std::memory_order_acquire);
    return ring ? ring->latencyDroppedFrames() : 0u;
}

struct Spu2AudioOutput::Impl
{
    const bool tc4 = std::getenv("TC4_SUPER_SYSTEM256") && !std::getenv("TC4_TEST_BASELINE_AUDIO");
    // Disable variable-rate resampling when the producer controls tempo.
    // A synchronous IOP load can render the entire outgoing fade at once.
    // Keep room for it while the game thread starts the next scene. The
    // normal tempo target and prebuffer are unchanged.
    static constexpr size_t normalLimit = 6240; // 130 ms at 48 kHz
    static constexpr size_t burstLimit = normalLimit + kSpu2SampleRate;
    Spu2FrameRing ring{tc4 ? burstLimit + 1024 : kRingFrames, tc4 ? Tc4Tempo::prebuffer : kPrebufferFrames,
                       tc4 ? burstLimit : kMaxLatencyFrames, tc4 ? 0u : kTargetLatencyFrames};
    std::unique_ptr<Tc4Tempo> tempo;
    unsigned pauseGeneration = 0;
    std::vector<int16_t> masterBuffer;
    // Pace only a producer that outruns the device during a loading burst.
    // The device callback never waits. If a device stops consuming audio,
    // disable pacing until its frame counter advances again.
    uint64_t stalledAt = UINT64_MAX;
    void queueTc4(const int16_t *pcm, size_t count)
    {
        const auto deviceFrames = [] { return g_deviceFrames.load(std::memory_order_relaxed); };
        if (ring.available() + count > normalLimit && !g_spu2Paused.load(std::memory_order_acquire))
        {
            // Once the queue is full, further digital silence during loading
            // needs no extra wall time. Leave the existing audio tail intact.
            if (std::all_of(pcm, pcm + count * 2, [](int16_t v) { return v == 0; }))
                return;
            // Drain the fade over the following silent loading frames.
            // Backpressure is needed only if we exceed even the burst reserve.
            if (ring.available() + count > burstLimit && deviceFrames() != stalledAt)
            {
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(40);
                while (ring.available() + count > burstLimit && !g_spu2Paused.load(std::memory_order_acquire))
                {
                    if (std::chrono::steady_clock::now() >= deadline)
                    {
                        stalledAt = deviceFrames();
                        break;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
            }
        }
        ring.push(pcm, count);
    }

    bool started = false;
    bool unavailable = false;
#if !defined(PLATFORM_VITA)
    AudioStream stream{};
#endif

    void start()
    {
#if defined(PLATFORM_VITA)
        unavailable = true;
#else
        // The device is opened with the window; until then audio is dropped, like on a muted TV.
        if (!IsAudioDeviceReady())
            return;
        stream = LoadAudioStream(kSpu2SampleRate, 16u, 2u);
        if (!IsAudioStreamValid(stream))
        {
            unavailable = true;
            return;
        }
        if (tc4)
        {
            tempo = std::make_unique<Tc4Tempo>();
            std::fprintf(stderr, "[TC4 audio] 48000 Hz stereo, pitch-preserving tempo control, target %u frames\n", Tc4Tempo::target);
        }
        g_activeRing.store(&ring, std::memory_order_release);
        SetAudioStreamCallback(stream, &fillHostAudio);
        PlayAudioStream(stream);
        started = true;
#endif
    }

    ~Impl()
    {
#if !defined(PLATFORM_VITA)
        if (started)
        {
            StopAudioStream(stream);
            g_activeRing.store(nullptr, std::memory_order_release);
            UnloadAudioStream(stream);
        }
#endif
    }
};

Spu2AudioOutput::Spu2AudioOutput() : m_impl(std::make_unique<Impl>())
{
}

Spu2AudioOutput::~Spu2AudioOutput() = default;

namespace
{
    // PS2X_AUDIO_CAPTURE=<file.wav> records the SPU2 mix as the runtime produces it, independent
    // of the host device, so audio regressions can be compared offline.
    class Spu2WavCapture
    {
    public:
        explicit Spu2WavCapture(const char *variable = "PS2X_AUDIO_CAPTURE")
        {
            const char *path = std::getenv(variable);
            if (!path || !*path)
                return;
            m_file = std::fopen(path, "wb");
            if (!m_file)
            {
                std::fprintf(stderr, "[audio] PS2X_AUDIO_CAPTURE: cannot open '%s' for writing\n", path);
                return;
            }
            writeHeader();
        }

        ~Spu2WavCapture()
        {
            if (m_file)
                std::fclose(m_file);
        }

        void append(const int16_t *samples, size_t frames)
        {
            if (!m_file || frames == 0u)
                return;
            std::fwrite(samples, sizeof(int16_t) * 2u, frames, m_file);
            m_dataBytes += static_cast<uint32_t>(frames * sizeof(int16_t) * 2u);
            // Keep the header valid so a killed process still leaves a playable file.
            writeHeader();
            std::fseek(m_file, 0, SEEK_END);
        }

    private:
        static void put32(uint8_t *p, uint32_t v)
        {
            p[0] = static_cast<uint8_t>(v);
            p[1] = static_cast<uint8_t>(v >> 8u);
            p[2] = static_cast<uint8_t>(v >> 16u);
            p[3] = static_cast<uint8_t>(v >> 24u);
        }

        void writeHeader()
        {
            uint8_t h[44] = {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ',
                             16, 0, 0, 0, 1, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 4, 0, 16, 0,
                             'd', 'a', 't', 'a', 0, 0, 0, 0};
            put32(h + 4, 36u + m_dataBytes);
            put32(h + 24, kSpu2SampleRate);
            put32(h + 28, kSpu2SampleRate * 4u);
            put32(h + 40, m_dataBytes);
            std::fseek(m_file, 0, SEEK_SET);
            std::fwrite(h, 1, sizeof(h), m_file);
        }

        std::FILE *m_file = nullptr;
        uint32_t m_dataBytes = 0u;
    };
}

void Spu2AudioOutput::submit(const int16_t *samples, size_t frames)
{
    // A chapter load runs the guest while host output is paused. Never
    // feed transition samples into the tempo filter or the device queue.
    if (g_spu2Paused.load(std::memory_order_acquire)) return;
    const int masterPercent = masterVolume().load(std::memory_order_relaxed);
    if (masterPercent != 100 && frames != 0u)
    {
        auto &mix = m_impl->masterBuffer;
        mix.resize(frames * 2u);
        const float masterGain = static_cast<float>(masterPercent) / 100.0f;
        constexpr float knee = 26000.0f;
        constexpr float headroom = 6100.0f;
        for (size_t sample = 0; sample < mix.size(); sample += 2u)
        {
            const float left = samples[sample] * masterGain;
            const float right = samples[sample + 1u] * masterGain;
            const float peak = std::max(std::abs(left), std::abs(right));
            float scale = 1.0f;
            if (masterGain > 1.0f && peak > knee)
            {
                // Compress only the top of the range. Share the gain so a loud
                // transient on either channel preserves the stereo balance.
                const float excess = peak - knee;
                scale = (knee + headroom * excess / (headroom + excess)) / peak;
            }
            mix[sample] = static_cast<int16_t>(std::lrint(left * scale));
            mix[sample + 1u] = static_cast<int16_t>(std::lrint(right * scale));
        }
        samples = mix.data();
    }

    static Spu2WavCapture capture;
    capture.append(samples, frames);
    if (!m_impl->started && !m_impl->unavailable)
    {
        // TC4 boots with a long silent SPU stream and irregular IOP timing.
        // Start on the first audible block, keeping that entire block.
        if (m_impl->tc4 && (!frames || std::all_of(samples, samples + frames * 2,
                                                  [](int16_t v) { return v == 0; })))
            return;
        m_impl->start();
    }
    if (m_impl->started)
    {
        g_pushedFrames.fetch_add(frames, std::memory_order_relaxed);
        if (!m_impl->tempo)
        {
            m_impl->ring.push(samples, frames);
            return;
        }
        const unsigned generation = g_pauseGeneration.load(std::memory_order_acquire);
        if (generation != m_impl->pauseGeneration)
        {
            m_impl->tempo->reset();
            m_impl->pauseGeneration = generation;
        }
        // Optional QA recording after tempo correction but before the device.
        static Spu2WavCapture processed("TC4_TEST_OUTPUT_WAV");
        static std::FILE *trace = std::getenv("TC4_TEST_QUEUE") ? std::fopen("queue.tsv", "wb") : nullptr;
        const auto queued = m_impl->ring.available();
        if (trace)
            std::fprintf(trace, "%llu\t%zu\t%zu\t%llu\t%llu\n",
                         static_cast<unsigned long long>(g_deviceFrames.load(std::memory_order_relaxed)), frames, queued,
                         static_cast<unsigned long long>(m_impl->ring.underruns()),
                         static_cast<unsigned long long>(m_impl->ring.latencyDroppedFrames()));
        m_impl->tempo->submit(samples, frames, queued,
            [&](const int16_t *pcm, size_t count) {
                m_impl->queueTc4(pcm, count);
                processed.append(pcm, count);
            }, g_tc4Results.load(std::memory_order_relaxed));
    }
}
