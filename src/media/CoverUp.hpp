// Hides part of a picture (a HUD read-out, debug text) under a heavy blur
// with a soft edge, so the eye passes over it.
#pragma once

#include "media/Image.hpp"

namespace tbr::media {

/// Blurs the rectangle given as fractions of the picture (x, y from the top
/// left). The blur is strong enough to make text unreadable and fades out
/// just beyond the rectangle's edges. Rectangles partly or wholly outside the
/// picture are clipped.
void blurPatch(Image& image, double x, double y, double width, double height);

}  // namespace tbr::media
