// Geometry for placing a source picture into an output frame of any shape.
// Pure arithmetic, shared by the renderer and the interface.
#pragma once

#include "core/Project.hpp"

namespace tbr {

struct Box {
    double x = 0, y = 0, width = 0, height = 0;
};

struct FramingResult {
    Box source;      ///< Part of the source picture to show, in source pixels.
    Box target;      ///< Where it goes in the output frame, in output pixels.
    bool background = false;  ///< Fill the rest of the frame with a blurred copy.
    Box backgroundSource;     ///< The part of the source that the blurred copy shows.
};

/// The source picture after the HUD crop: a centered rectangle 1/hudCrop the size.
/// `trim` then removes strips from the edges of that.
[[nodiscard]] Box usableSource(int sourceWidth, int sourceHeight, double hudCrop, const EdgeTrim& trim = {});

/// The largest box of the output's shape inside `bounds`, shrunk by `zoom`
/// and centered on (centerX, centerY) given as fractions of `bounds`, then
/// pushed back inside `bounds` if it sticks out.
[[nodiscard]] Box cropToShape(const Box& bounds, double shapeWidth, double shapeHeight, double zoom, double centerX,
                              double centerY);

/// Works out what to draw where for one clip in one output shape.
[[nodiscard]] FramingResult computeFraming(int sourceWidth, int sourceHeight, double hudCrop, const Framing& framing,
                                           int outputWidth, int outputHeight, const EdgeTrim& trim = {});

}  // namespace tbr
