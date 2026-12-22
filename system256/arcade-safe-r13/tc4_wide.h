#pragma once
#include <atomic>
#include <cstdint>

namespace tc4wide {
// World projection and presentation are independent on pre-rendered screens.
// Read on the graphics thread for both aspect ratios.
inline std::atomic<int> bloom{0};
inline std::atomic<bool> requested{false}, active{false};
inline std::atomic<uint64_t> tick{0}, cameraFrame{0}, epoch{0};
inline constexpr float horizontalScale = 0.75f;
// The final encounter has its own phase. Both camera and presentation must
// agree about this or the aspect and aim will alternate every frame.
inline constexpr bool gameView(uint32_t stage,uint32_t area,uint32_t phase){
    return (stage && phase==1) || (stage==3 && area==3 && phase==2);
}
inline void setActive(bool on){
    if (active.exchange(on) != on) epoch.fetch_add(1);
}
enum class Media : int { none, tutorial, airport };
inline std::atomic<Media> media{Media::none};
inline std::atomic<uint64_t> menuUntil{0};
inline bool menu(){
    const auto now=tick.load(std::memory_order_relaxed);
    return requested.load() && now && now<=menuUntil.load() && !active.load();
}
inline bool wideOutput(){
    return active.load() || (requested.load() && (menu() || media.load()!=Media::none));
}
inline std::atomic<bool> hasSolo{false};
inline double menuX(double x) {
    // Only the Solo panel expands. Map its wider button back to the cabinet.
    constexpr double left=200./640., right=230./640.;
    const double scale=hasSolo.load()?1.5:.75;
    const double a=left*scale, b=.25+right*.75;
    // The guest hit box ends inside the rounded rim. Keep clicks on the rim in the button.
    if(x<=a) return x/scale < .215 ? x/scale : .215;
    if(x>=b) return (x-.25)/.75;
    return left+(x-a)*(right-left)/(b-a);
}
inline float aspect(){
    return wideOutput() ? 16.0f/9.0f : 4.0f/3.0f;
}
}
