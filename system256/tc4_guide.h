#pragma once
#include <atomic>
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace tc4 {
inline std::atomic<int> musicPercent{100};
inline std::atomic<int> voicePercent{100};
inline std::atomic<bool> guideFocus{true};

// The cabinet has an independent, close speaker. Its PCM bypasses the
// stereo DAC. Fold it into the phantom center only after the main mix.
class GuideSpeaker {
    float envelope = 0;
    float low = 0;
    float presence = 0;
    float focus = 0;

public:
    void mix(int32_t (&stereo)[2], int sample, int volume, bool close) {
        const float x = sample * (volume * .01f);
        // 72 kHz. Keep consonants clear without changing playback speed.
        low += .105f * (x - low);
        presence += .38f * (x - presence);
        const float peak = std::abs(x);
        envelope = std::max(peak, envelope * .99985f);
        const float speech = std::clamp((envelope - 110.f) / 1700.f, 0.f, 1.f);
        focus += ((close ? speech : 0.f) - focus) * (speech > focus ? .003f : .00018f);
        const float bed = 1.f - .25f * focus;
        const float direct = x * (close ? .52f : .28f) + (close ? .10f * (presence - low) : 0.f);
        for (auto &channel : stereo) {
            const float y = channel * bed + direct;
            // Keep normal levels unchanged, soft-limit only coincident peaks.
            const float over = std::abs(y) - 28000.f;
            const float limited = over > 0 ? std::copysign(28000.f + over * 4767.f / (over + 4767.f), y) : y;
            channel = static_cast<int32_t>(std::lrint(limited));
        }
    }
};
}
