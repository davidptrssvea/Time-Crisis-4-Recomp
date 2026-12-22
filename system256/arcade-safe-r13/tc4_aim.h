#pragma once
#include "runtime/vpn3_aim.h"
#include "tc4_wide.h"
namespace tc4wide {
inline float aimHalfWidth(float width) { return width * horizontalScale(); }
inline vpn3::Aim sample(vpn3::Point p, vpn3::Viewport viewport, vpn3::Point warp, vpn3::Point offset, bool wide) {
    if (wide) {
        // With no pillarboxes a confined pointer cannot leave the image.
        // Reserve only the horizontal edge bins that wideX already clamps.
        // Use the physical position before CRT warp or calibration trim.
        if (viewport.width>0 && viewport.height>0 && std::isfinite(p.x) && std::isfinite(p.y)) {
            const double x=(p.x-viewport.x)/viewport.width;
            if (x<=2./640. || x>=638./640.) {
                return {p,{x<.5?0.:1.,(p.y-viewport.y)/viewport.height},
                        vpn3::offscreen_camera,vpn3::offscreen_camera,false};
            }
        }
        offset.x *= horizontalScale();
    }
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
