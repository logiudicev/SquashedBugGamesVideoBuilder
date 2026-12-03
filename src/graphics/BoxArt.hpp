// A promotional thumbnail: the game as a classic big-box PC release, standing
// at an angle on a floor in the brand's colors. Built entirely from the brand
// profile (key art, studio logo, colors, fonts), so every project gets one
// without any design work.
//
// The picture is drawn on the CPU in linear light and supersampled, so it is
// identical on every machine and needs no graphics card.
#pragma once

#include "core/BrandConfig.hpp"
#include "media/Image.hpp"

#include <string>

namespace tbr::graphics {

struct BoxArtOptions {
    int width = 1280;   ///< 1280 x 720 is what YouTube asks for.
    int height = 720;
    /// Optional words beside the box, e.g. "OUT NOW". '\n' starts a new line.
    std::string headline;
    /// How far the box is turned away from the viewer, in degrees. Positive
    /// shows its left side (the spine).
    double turnDegrees = 32.0;
    /// How far the camera looks down on the box, in degrees.
    double tiltDegrees = 14.0;
};

/// Draws the thumbnail. Missing pictures are not fatal: without key art the
/// cover is set in type, and without a studio logo the name is used. Returns
/// an empty image and sets `error` only when nothing sensible can be drawn
/// (a bad size, or no usable display font).
[[nodiscard]] media::Image renderBoxArt(const BrandConfig& brand, const BoxArtOptions& options, std::string& error);

}  // namespace tbr::graphics
