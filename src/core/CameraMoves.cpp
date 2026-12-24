#include "core/CameraMoves.hpp"

#include <algorithm>
#include <cmath>

namespace tbr {
namespace {

double smooth(double t) {
    t = std::clamp(t, 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

double settle(double t) {  // fast, then gently to rest
    t = 1.0 - std::clamp(t, 0.0, 1.0);
    return 1.0 - t * t * t;
}

}  // namespace

std::int64_t momentOf(const Clip& clip) {
    if (clip.impact.enabled && clip.impact.atFrame >= 0 && clip.impact.atFrame < clip.durationFrames) return clip.impact.atFrame;
    const std::optional<std::int64_t> blow = hitPlace(clip.hitFrame);
    if (blow && *blow >= 0 && *blow < clip.durationFrames) return *blow;
    return clip.durationFrames / 3;
}

CameraView cameraView(const Clip& clip, std::int64_t frameInClip, double framesPerSecond) {
    CameraView view;
    if (clip.camera.move == CameraMove::Still || clip.durationFrames < 1 || framesPerSecond <= 0.0) return view;
    const double s = std::clamp(clip.camera.strength, 0.25, 2.0);
    const double seconds = static_cast<double>(frameInClip) / framesPerSecond;
    const double t = static_cast<double>(frameInClip) / static_cast<double>(std::max<std::int64_t>(clip.durationFrames - 1, 1));
    double in = 0.0;  // zoom beyond 1
    switch (clip.camera.move) {
        case CameraMove::Still: break;
        case CameraMove::Follow: in = 0.28; break;
        case CameraMove::PushIn: in = 0.30 * smooth(t); break;
        case CameraMove::PullOut: in = 0.34 * (1.0 - smooth(t)); break;
        case CameraMove::SnapZoom: {
            // In over a tenth of a second, a little too far, back, then a slow drift.
            const double since = seconds - static_cast<double>(momentOf(clip)) / framesPerSecond + 0.05;
            if (since > 0.0) in = 0.32 * settle(since / 0.10) + 0.10 * std::exp(-since * 9.0) * std::min(since / 0.10, 1.0) + 0.02 * since;
            break;
        }
        case CameraMove::StepZoom: {
            const double length = static_cast<double>(clip.durationFrames) / framesPerSecond;
            for (int step = 1; step <= 3; ++step) in += 0.14 * settle((seconds - length * step / 4.0) / 0.08);
            break;
        }
        case CameraMove::SweepIn:
            in = 0.36;
            view.asideX = 0.30 * (1.0 - settle(t / 0.5));
            break;
        case CameraMove::Tilt:
            in = 0.14 + 0.12 * smooth(t);
            view.roll = s * 0.075 * (smooth(t) - 0.5);
            break;
        case CameraMove::Handheld:
            // Slow waves that never line up: no jitter.
            in = 0.14;
            view.asideX = s * 0.010 * (std::sin(seconds * 2.1) + 0.6 * std::sin(seconds * 3.7 + 1.3));
            view.asideY = s * 0.009 * (std::sin(seconds * 2.6 + 0.7) + 0.6 * std::sin(seconds * 4.3 + 2.1));
            view.roll = s * 0.007 * std::sin(seconds * 1.7 + 0.4);
            break;
    }
    // Each shot leans, and is swept onto, the other way from the one before it on the same footage.
    if ((clip.sourceIn.ticks() / (kTicksPerSecond / 4)) % 2 != 0 && clip.camera.move != CameraMove::Handheld) view.asideX = -view.asideX, view.roll = -view.roll;
    view.zoom = 1.0 + (clip.camera.move == CameraMove::Handheld || clip.camera.move == CameraMove::Tilt ? std::max(s, 1.0) : s) * in;
    return view;
}

CameraFocus cameraFocus(const Clip& clip, AspectClass aspect, std::int64_t frameInClip) {
    const Framing own = clip.framingFor(aspect);
    const auto at = [&](const Framing& framing) { return CameraFocus{framing.centerXAt(frameInClip), framing.centerY}; };
    const bool placed = !own.follow.empty() || !own.keys.empty() || own.centerX != 0.5 || own.centerY != 0.5;
    if (placed) return at(own);
    if (const auto square = clip.framing.find("1:1"); square != clip.framing.end()) return at(square->second);
    return at(own);
}

Box cameraCrop(const Box& source, const Box& usable, const CameraView& view, const CameraFocus& focus) {
    const double zoom = std::max(view.zoom, 1.0);
    if (zoom <= 1.0) return source;
    Box crop{0, 0, source.width / zoom, source.height / zoom};
    // The framing's own center gives way to the hero as the camera closes in,
    // so a move that starts wide starts exactly on the framing.
    const double toHero = std::clamp((zoom - 1.0) / 0.12, 0.0, 1.0);
    const double heroX = usable.x + (focus.x + view.asideX) * usable.width, heroY = usable.y + (focus.y + view.asideY) * usable.height;
    const double x = source.x + source.width / 2.0 + (heroX - source.x - source.width / 2.0) * toHero;
    const double y = source.y + source.height / 2.0 + (heroY - source.y - source.height / 2.0) * toHero;
    crop.x = std::clamp(x - crop.width / 2.0, usable.x, std::max(usable.x, usable.x + usable.width - crop.width));
    crop.y = std::clamp(y - crop.height / 2.0, usable.y, std::max(usable.y, usable.y + usable.height - crop.height));
    return crop;
}

}  // namespace tbr
