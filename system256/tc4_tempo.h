#pragma once

#include <SoundTouch.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

// All processing runs on the SPU2 producer. The device callback only reads
// 48 kHz stereo frames from its single-producer/single-consumer ring.
class Tc4Tempo
{
    static constexpr unsigned block = 512;
    soundtouch::SoundTouch stretch;
    std::array<float, 2 * block> work{};
    std::array<int16_t, 2 * block> output{};
    double filtered = target;
    double tempo = 1.0;
    bool primed = false;
    double reserve = 0.0;

public:
    static constexpr unsigned target = 4800; // 100 ms at 48 kHz
    static constexpr unsigned prebuffer = 3840;

    Tc4Tempo()
    {
        stretch.setSampleRate(48000);
        stretch.setChannels(2);
        stretch.setSetting(SETTING_SEQUENCE_MS, 28);
        stretch.setSetting(SETTING_SEEKWINDOW_MS, 12);
        stretch.setSetting(SETTING_OVERLAP_MS, 8);
        stretch.setTempo(1.0);
    }

    void reset()
    {
        stretch.clear();
        stretch.setTempo(1.0);
        filtered = target;
        tempo = 1.0;
        primed = false;
        reserve = 0.0;
    }

    template<class Sink>
    void submit(const int16_t *samples, size_t frames, size_t queued, Sink sink)
    {
        if (queued >= prebuffer - 960)
            primed = true;
        if (primed)
        {
            // Low-pass the sawtooth from callback and overlap-add batches.
            // Keep pitch and sample rate fixed, adjusting only the amount of
            // source audio used per second. Recover faster near an empty ring.
            filtered += 0.19 * (static_cast<double>(queued) - filtered);
            // An abrupt queue dip is a better signal than the moving average
            // during scene loads. Temporarily build up to 15 ms extra audio,
            // then release it over about a second without changing pitch.
            if (queued < 3360)
                reserve = 720.0;
            else
                reserve = std::max(0.0, reserve - frames * 0.015);
            const double error = (filtered - target - reserve) / target;
            double requested = 1.0;
            if (error < -0.07)
                requested += 0.77 * (error + 0.07);
            if (error > 0.07)
                requested += 0.34 * (error - 0.07);
            // The moving average lags sudden frame-time spikes. Start
            // replenishing at 80 ms, before a long frame drains the reserve.
            if (queued < prebuffer)
                requested = std::min(requested, 0.97 - (prebuffer - queued) / 3600.0);
            requested = std::clamp(requested, 0.50, 1.18);
            tempo += (requested - tempo) * (queued < 3840 ? 0.75 : 0.25);
            if (std::abs(tempo - 1.0) < 0.002)
                tempo = 1.0;
            stretch.setTempo(tempo);
        }
        while (frames)
        {
            const unsigned take = static_cast<unsigned>(std::min<size_t>(frames, block));
            for (unsigned i = 0; i < take * 2; ++i)
                work[i] = samples[i] / 32768.0f;
            stretch.putSamples(work.data(), take);
            samples += take * 2;
            frames -= take;
            while (unsigned count = stretch.receiveSamples(work.data(), block))
            {
                for (unsigned i = 0; i < count * 2; ++i)
                    output[i] = static_cast<int16_t>(std::lrint(
                        std::clamp(work[i] * 32768.0f, -32768.0f, 32767.0f)));
                sink(output.data(), count);
            }
        }
    }
};
