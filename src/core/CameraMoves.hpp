// What a shot's camera move does on each frame: how far in it is, which way
// it leans, and where in the picture it looks.
#pragma once

#include "core/FramingMath.hpp"
#include "core/Project.hpp"

namespace tbr {

struct CameraView {
    double zoom = 1.0;     ///< Times the framing's own.
    double asideX = 0.0;   ///< Beside the hero, in widths of the picture.
    double asideY = 0.0;
    double roll = 0.0;     ///< Radians, clockwise.
};

/// The camera at `frameInClip` of a shot (the frame whose picture is shown).
[[nodiscard]] CameraView cameraView(const Clip& clip, std::int64_t frameInClip, double framesPerSecond);

/// Where the hero is at that frame, as parts of the usable picture. A shape
/// that shows the whole width keeps no path of its own, so the square one's is
/// used unless the framing was placed by hand.
struct CameraFocus {
    double x = 0.5, y = 0.5;
};
[[nodiscard]] CameraFocus cameraFocus(const Clip& clip, AspectClass aspect, std::int64_t frameInClip);

/// `source`, the part of the picture the framing shows, as the camera sees
/// it: closer, around the focus, never past the edges of `usable`.
[[nodiscard]] Box cameraCrop(const Box& source, const Box& usable, const CameraView& view, const CameraFocus& focus);

/// The moment a snap zoom or shockwave lands: the blow, or a third of the way in.
[[nodiscard]] std::int64_t momentOf(const Clip& clip);

}  // namespace tbr
