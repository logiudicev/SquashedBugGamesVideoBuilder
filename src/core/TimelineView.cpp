#include "core/TimelineView.hpp"

#include <algorithm>

namespace tbr {

double TimelineView::maxZoom(std::int64_t totalFrames) {
    return std::max(1.0, static_cast<double>(std::max<std::int64_t>(totalFrames, 1)) / 20.0);
}

double TimelineView::visibleFrames(std::int64_t totalFrames) const {
    return static_cast<double>(std::max<std::int64_t>(totalFrames, 1)) / std::max(zoom, 1.0);
}

double TimelineView::fractionOf(double frame, std::int64_t totalFrames) const {
    return (frame - scroll) / visibleFrames(totalFrames);
}

double TimelineView::frameAt(double fraction, std::int64_t totalFrames) const {
    return scroll + fraction * visibleFrames(totalFrames);
}

void TimelineView::zoomAround(double fraction, double factor, std::int64_t totalFrames) {
    const double anchor = frameAt(fraction, totalFrames);
    zoom = std::clamp(zoom * factor, 1.0, maxZoom(totalFrames));
    scroll = anchor - fraction * visibleFrames(totalFrames);
    clamp(totalFrames);
}

void TimelineView::pan(double frames, std::int64_t totalFrames) {
    scroll += frames;
    clamp(totalFrames);
}

void TimelineView::reveal(double frame, std::int64_t totalFrames) {
    const double visible = visibleFrames(totalFrames);
    const double room = visible * 0.1;
    if (frame < scroll) {
        scroll = frame - room;
    } else if (frame > scroll + visible) {
        scroll = frame - visible + room;
    }
    clamp(totalFrames);
}

void TimelineView::clamp(std::int64_t totalFrames) {
    zoom = std::clamp(zoom, 1.0, maxZoom(totalFrames));
    const auto total = static_cast<double>(std::max<std::int64_t>(totalFrames, 1));
    scroll = std::clamp(scroll, 0.0, total - visibleFrames(totalFrames));
}

}  // namespace tbr
