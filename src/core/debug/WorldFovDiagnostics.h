#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>

namespace tacz::debug::fov {
struct Projection {
    double vertical=0, horizontal=0, aspect=0;
};
// Standard perspective scale only. Reject orthographic/degenerate inputs at the caller.
inline std::optional<Projection> fovFromProjection(double p00, double p11) {
    if (!std::isfinite(p00) || !std::isfinite(p11) || p00<=0 || p11<=0) return {};
    constexpr double degrees=180.0/3.14159265358979323846;
    return Projection{2*std::atan(1/p11)*degrees,2*std::atan(1/p00)*degrees,p11/p00};
}
inline std::optional<double> magnification(double hip, double ads) {
    if (!std::isfinite(hip) || !std::isfinite(ads) || hip<=0 || hip>=180 || ads<=0 || ads>=180) return {};
    constexpr double halfRadians=3.14159265358979323846/360.0;
    return std::tan(hip*halfRadians)/std::tan(ads*halfRadians);
}
struct CallWindow {
    std::optional<double> since;
    uint64_t calls=0, frames=0, frameCalls=0, maxFrameCalls=0, lastFrame=0;
    // Independent instance per variable; counts include the sample that closes the window.
    bool sample(double now, uint64_t frame) {
        if (!since || now<*since) { *this={}; since=now; }
        if (!frames || frame!=lastFrame) { ++frames; frameCalls=0; lastFrame=frame; }
        ++calls; ++frameCalls; maxFrameCalls=std::max(maxFrameCalls,frameCalls);
        return now-*since>=1.0;
    }
    void restart(double now) { since=now; calls=frames=frameCalls=maxFrameCalls=0; }
};
struct StableEndpoint {
    int endpoint=-1;
    bool emitted=false;
    std::optional<double> since, last;
    // A gap > .5s cannot prove continuous endpoint observation. Re-arm after gaps.
    std::optional<int> sample(double now, float progress) {
        int next=progress==0 ? 0 : progress==1 ? 1 : -1;
        if (!last || now<*last || now-*last>.5 || next!=endpoint) {
            endpoint=next; emitted=false; since=now;
        }
        last=now;
        if (next<0 || emitted || !since || now-*since<=.5) return {};
        emitted=true;
        return next;
    }
};
} // namespace tacz::debug::fov
