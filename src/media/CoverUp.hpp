// Hides part of a picture (a HUD read-out, debug text): the area is filled in
// from the picture around it and softened, so nothing of what was there shows
// through and the eye passes over it.
#pragma once

#include "media/Image.hpp"

namespace tbr::media {

/// The part of the picture that will be shown, as fractions measured from the
/// top-left corner. What lies outside it (a trimmed HUD strip, say) is never
/// used as "surroundings" for a patch.
struct VisibleArea {
    double left = 0.0, top = 0.0, right = 1.0, bottom = 1.0;
};

/// Hides the rectangle given as fractions of the picture (x, y from the top
/// left). Its inside is rebuilt from the pixels just outside its edges, then
/// blurred, fading out a little beyond the rectangle. Rectangles partly or
/// wholly outside the picture are clipped. Where no surroundings are
/// available on any side, the area is heavily blurred instead.
void hidePatch(Image& image, double x, double y, double width, double height, const VisibleArea& visible = {});

}  // namespace tbr::media
