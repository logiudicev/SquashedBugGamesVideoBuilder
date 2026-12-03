// Which part of the timeline is on screen: how far it is zoomed in and how
// far it is scrolled. Pure arithmetic, so it can be tested without a window.
#pragma once

#include <cstdint>

namespace tbr {

struct TimelineView {
    double zoom = 1.0;    ///< 1 = the whole edit fits; 2 = half of it is visible, and so on.
    double scroll = 0.0;  ///< The frame at the left edge.

    /// The most the view may be zoomed in for an edit of `totalFrames`: about
    /// twenty frames across, and never less than the whole edit.
    [[nodiscard]] static double maxZoom(std::int64_t totalFrames);

    /// How many frames are visible.
    [[nodiscard]] double visibleFrames(std::int64_t totalFrames) const;
    /// Where a frame is, as a fraction of the visible width (below 0 or above
    /// 1 when it is off screen).
    [[nodiscard]] double fractionOf(double frame, std::int64_t totalFrames) const;
    /// The frame under a fraction of the visible width.
    [[nodiscard]] double frameAt(double fraction, std::int64_t totalFrames) const;

    /// Zooms by `factor` (above 1 = closer), keeping the frame under
    /// `fraction` of the width where it is: zooming at the mouse pointer.
    void zoomAround(double fraction, double factor, std::int64_t totalFrames);
    /// Scrolls sideways by this many frames.
    void pan(double frames, std::int64_t totalFrames);
    /// Scrolls just far enough that `frame` is visible, with a little room
    /// beyond it. Does nothing if it already is.
    void reveal(double frame, std::int64_t totalFrames);
    /// Shows the whole edit.
    void fit() { zoom = 1.0, scroll = 0.0; }
    /// Brings zoom and scroll back within bounds (after the edit changed length).
    void clamp(std::int64_t totalFrames);
};

}  // namespace tbr
