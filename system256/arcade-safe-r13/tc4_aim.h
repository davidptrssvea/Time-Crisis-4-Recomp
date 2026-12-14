#pragma once
#include "runtime/vpn3_aim.h"
#include "tc4_wide.h"
namespace tc4wide {
inline float aimHalfWidth(float width) { return width * horizontalScale; }
inline vpn3::Aim sample(vpn3::Point p, vpn3::Viewport viewport, vpn3::Point warp, vpn3::Point offset, bool wide) {
    if (wide) offset.x *= horizontalScale;
    return vpn3::sample_aim(p,{1,1},viewport,0.,warp,offset);
}
// The TC4 decoder truncates 639 - rawX * 640 / 65536 and rawY * 448 / 65536.
// Encode the centre of each bin to avoid a left bias and use only valid bins.
inline uint16_t wideX(double x) {
    const int bin=std::clamp(int(std::lround(640*x)),2,638);
    return uint16_t((638.5-bin)*65536./640.);
}
inline uint16_t wideY(double y) {
    const int bin=std::clamp(int(std::lround(448*y)),0,447);
    return uint16_t((bin+.5)*65536./448.);
}
}
