#include "core/SpeedRamp.hpp"

#include <algorithm>
#include <cmath>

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

ImpactTiming impactTiming(const Clip& clip) {
    ImpactTiming timing;
    if (!clip.impact.enabled || clip.impact.atFrame < 0 || clip.impact.atFrame >= clip.durationFrames) return timing;
    timing.at = clip.impact.atFrame;
    // The freeze and the catching up after it share what is left of the clip.
    timing.hold = std::clamp<std::int64_t>(clip.impact.holdFrames, 0, (clip.durationFrames - timing.at) / 2);
    return timing;
}

ImpactFrame defaultImpact(std::int64_t atFrame, double framesPerSecond) {
    ImpactFrame impact;
    impact.enabled = true;
    impact.atFrame = std::max<std::int64_t>(atFrame, 0);
    impact.holdFrames = std::clamp<std::int64_t>(static_cast<std::int64_t>(framesPerSecond * 0.13 + 0.5), 2, 120);
    return impact;
}

namespace {

/// The speed of the clip's own clock at `offset`: stopped while an impact
/// frame holds, double while it catches up, else 1.
double impactFactor(const ImpactTiming& timing, std::int64_t offset) {
    return timing.holds(offset) ? 0.0 : timing.catchesUp(offset) ? 2.0 : 1.0;
}

}  // namespace

double clipSpeedAt(const Clip& clip, std::int64_t offset) {
    const SpeedRamp& ramp = clip.ramp;
    const double impact = impactFactor(impactTiming(clip), offset);
    if (!ramp.enabled || ramp.slowFrames <= 0) return clip.speed * impact;
    const double slowStart = static_cast<double>(ramp.slowAtFrame) - static_cast<double>(ramp.slowFrames) / 2.0;
    const double slowEnd = slowStart + static_cast<double>(ramp.slowFrames);
    const double n = static_cast<double>(offset) + 0.5;
    // Lead speed, easing down to slow just before the slow section, then
    // easing back up to normal just after it.
    const double intoSlow = smooth((n - (slowStart - kBlendFrames)) / kBlendFrames);
    const double outOfSlow = smooth((n - slowEnd) / kBlendFrames);
    double speed = ramp.leadSpeed + (ramp.slowSpeed - ramp.leadSpeed) * intoSlow;
    speed += (1.0 - speed) * outOfSlow;
    return speed * clip.speed * impact;
}

double clipSourceFrames(const Clip& clip, std::int64_t offset) {
    const ImpactTiming timing = impactTiming(clip);
    if (!clip.ramp.enabled || clip.ramp.slowFrames <= 0) {
        // Stopped at the hit, then twice as fast until it is where it would have been.
        std::int64_t played = offset;
        if (timing.holds(offset)) played = timing.at;
        else if (timing.catchesUp(offset)) played = timing.at + 2 * (offset - timing.at - timing.hold);
        return static_cast<double>(played) * clip.speed;
    }
    double total = 0.0;
    for (std::int64_t i = 0; i < offset; ++i) total += clipSpeedAt(clip, i);
    return total;
}

namespace {

/// The clip without its impact frame: the freeze holds the picture, but does not change where a moment of the footage belongs.
Clip unfrozen(const Clip& clip) {
    Clip plain = clip;
    plain.impact = {};
    return plain;
}

bool ramped(const Clip& clip) { return clip.ramp.enabled && clip.ramp.slowFrames > 0; }

}  // namespace

double clipSourceAt(const Clip& clip, std::int64_t frame) {
    if (!ramped(clip)) return static_cast<double>(frame) * clip.speed;
    const Clip plain = unfrozen(clip);
    const std::int64_t length = std::max<std::int64_t>(plain.durationFrames, 0);
    if (frame < 0) return static_cast<double>(frame) * clipSpeedAt(plain, 0);
    if (frame > length) return clipSourceFrames(plain, length) + static_cast<double>(frame - length) * clipSpeedAt(plain, std::max<std::int64_t>(length - 1, 0));
    return clipSourceFrames(plain, frame);
}

std::int64_t clipFrameAtSource(const Clip& clip, double sourceFrames) {
    if (!ramped(clip)) return std::llround(sourceFrames / std::max(clip.speed, 0.01));
    const Clip plain = unfrozen(clip);
    const std::int64_t length = std::max<std::int64_t>(plain.durationFrames, 0);
    if (sourceFrames < 0.0) return std::llround(sourceFrames / std::max(clipSpeedAt(plain, 0), 0.01));
    // The frame whose place in the footage is nearest.
    double used = 0.0;
    for (std::int64_t frame = 0; frame < length; ++frame) {
        const double step = clipSpeedAt(plain, frame);
        if (sourceFrames < used + step / 2.0) return frame;
        used += step;
    }
    return length + std::llround((sourceFrames - used) / std::max(clipSpeedAt(plain, std::max<std::int64_t>(length - 1, 0)), 0.01));
}

std::int64_t pictureFrame(const Clip& clip, std::int64_t offset) {
    const ImpactTiming timing = impactTiming(clip);
    if (timing.holds(offset)) return timing.at;
    if (timing.catchesUp(offset)) return timing.at + 2 * (offset - timing.at - timing.hold);
    return offset;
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
