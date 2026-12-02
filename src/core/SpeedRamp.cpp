#include "core/SpeedRamp.hpp"

#include <algorithm>

namespace tbr {
namespace {

/// Frames over which one speed blends into the next, so the change is felt
/// as a ramp and not as a jump.
constexpr double kBlendFrames = 6.0;

double smooth(double t) {
    t = std::clamp(t, 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

}  // namespace

double clipSpeedAt(const Clip& clip, std::int64_t offset) {
    const SpeedRamp& ramp = clip.ramp;
    if (!ramp.enabled || ramp.slowFrames <= 0) return clip.speed;
    const double slowStart = static_cast<double>(ramp.slowAtFrame) - static_cast<double>(ramp.slowFrames) / 2.0;
    const double slowEnd = slowStart + static_cast<double>(ramp.slowFrames);
    const double n = static_cast<double>(offset) + 0.5;
    // Lead speed, easing down to slow just before the slow section, then
    // easing back up to normal just after it.
    const double intoSlow = smooth((n - (slowStart - kBlendFrames)) / kBlendFrames);
    const double outOfSlow = smooth((n - slowEnd) / kBlendFrames);
    double speed = ramp.leadSpeed + (ramp.slowSpeed - ramp.leadSpeed) * intoSlow;
    speed += (1.0 - speed) * outOfSlow;
    return speed * clip.speed;
}

double clipSourceFrames(const Clip& clip, std::int64_t offset) {
    if (!clip.ramp.enabled || clip.ramp.slowFrames <= 0) return static_cast<double>(offset) * clip.speed;
    double total = 0.0;
    for (std::int64_t i = 0; i < offset; ++i) total += clipSpeedAt(clip, i);
    return total;
}

SpeedRamp defaultRamp(std::int64_t durationFrames) {
    SpeedRamp ramp;
    ramp.enabled = true;
    ramp.slowAtFrame = durationFrames * 45 / 100;
    ramp.slowFrames = std::max<std::int64_t>(2, durationFrames * 2 / 5);
    ramp.slowSpeed = 0.4;
    ramp.leadSpeed = 1.5;
    return ramp;
}

}  // namespace tbr
