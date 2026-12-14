#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>
#include <vector>

namespace tc4
{
    // Streaming 72 -> 48 kHz stereo. Two fractional-delay low-pass filters
    // produce samples 1.5 input frames apart for each three frames consumed.
    class SpuRate
    {
        static constexpr unsigned taps = 64;
        using Stereo = std::array<float, 2>;
        std::array<std::array<float, taps>, 2> kernel{};
        std::array<Stereo, taps * 2> history{};
        unsigned head = 0;
        unsigned pending = 0;
        std::vector<int16_t> output;

    public:
        static constexpr unsigned sourceHz = 72000;

        SpuRate()
        {
            constexpr double pi = 3.14159265358979323846;
            constexpr double bandwidth = 2.0 * 21200.0 / sourceHz;
            for (unsigned phase = 0; phase < 2; ++phase)
            {
                double sum = 0;
                for (unsigned i = 0; i < taps; ++i)
                {
                    const double x = double(i) - taps / 2 + phase * 1.5;
                    const double w = pi * x / (taps / 2);
                    const double window = 0.42 + 0.5 * std::cos(w) + 0.08 * std::cos(2 * w);
                    const double sinc = x == 0 ? bandwidth : std::sin(pi * bandwidth * x) / (pi * x);
                    kernel[phase][i] = static_cast<float>(window * sinc);
                    sum += window * sinc;
                }
                for (auto &k : kernel[phase])
                    k = static_cast<float>(k / sum);
            }
        }

        void reset()
        {
            head = pending = 0;
            history = {};
            output.clear();
        }

        const std::vector<int16_t> &convert(std::span<const int16_t> stereo)
        {
            output.clear();
            output.reserve((stereo.size() / 2 + pending) / 3 * 4);
            for (size_t i = 0; i + 1 < stereo.size(); i += 2)
            {
                // Mirror the ring so a filter always has a contiguous history.
                head = (head + taps - 1) % taps;
                history[head] = history[head + taps] = {float(stereo[i]), float(stereo[i + 1])};
                if (++pending != 3)
                    continue;
                pending = 0;
                for (const auto &filter : kernel)
                {
                    Stereo mix{};
                    for (unsigned k = 0; k < taps; ++k)
                    {
                        mix[0] += history[head + k][0] * filter[k];
                        mix[1] += history[head + k][1] * filter[k];
                    }
                    for (float sample : mix)
                        output.push_back(static_cast<int16_t>(std::clamp(std::lrint(sample), -32768L, 32767L)));
                }
            }
            return output;
        }
    };
}
