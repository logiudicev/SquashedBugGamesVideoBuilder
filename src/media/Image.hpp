// A plain 8-bit RGBA picture in memory, and conversion from decoded frames.
// This is the CPU path, used for stills, thumbnails, tests and simple
// transcodes. The GPU compositor converts on the graphics card instead.
#pragma once

#include "media/FFmpeg.hpp"
#include "media/MediaInfo.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace tbr::media {

/// Rows run top to bottom, pixels are R, G, B, A bytes, alpha is straight.
/// Values are display-referred (what a BT.709 or sRGB screen shows).
struct Image {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> pixels;

    Image() = default;
    Image(int w, int h) : width(w), height(h), pixels(static_cast<std::size_t>(w) * h * 4, 0) {}

    [[nodiscard]] bool empty() const { return pixels.empty(); }
    [[nodiscard]] std::uint8_t* row(int y) { return pixels.data() + static_cast<std::size_t>(y) * width * 4; }
    [[nodiscard]] const std::uint8_t* row(int y) const {
        return pixels.data() + static_cast<std::size_t>(y) * width * 4;
    }
    [[nodiscard]] std::uint8_t* at(int x, int y) { return row(y) + static_cast<std::size_t>(x) * 4; }
    [[nodiscard]] const std::uint8_t* at(int x, int y) const { return row(y) + static_cast<std::size_t>(x) * 4; }

    /// Sets every pixel to opaque black.
    void clearBlack();
};

/// True if any pixel is noticeably see-through: a cut-out rather than a
/// whole picture.
[[nodiscard]] bool hasTransparency(const Image& image);

/// Fades the picture out toward its edges over `fraction` of its shorter
/// side, smoothly, so a whole picture (not a cut-out) sits softly over footage.
void featherEdges(Image& image, double fraction);

enum class ScaleFilter {
    Smooth,      ///< Lanczos: for ordinary footage.
    PixelSharp,  ///< Nearest neighbor: for pixel art.
    Fast,        ///< Bilinear, speed over exactness: for the live preview only.
};

/// How a source frame should be interpreted. Filled from MediaInfo, so that
/// untagged files follow the documented guessing rule and overrides apply.
struct ColorInterpretation {
    ColorMatrix matrix = ColorMatrix::BT709;
    ColorRange range = ColorRange::Limited;
};

/// Converts decoded frames to RGBA at a chosen size. Keeps its scaler between
/// calls, so reuse one converter per source.
class FrameConverter {
public:
    FrameConverter();
    ~FrameConverter();
    FrameConverter(const FrameConverter&) = delete;
    FrameConverter& operator=(const FrameConverter&) = delete;

    /// Scales the whole of `frame` to `width` x `height` and writes it into
    /// `out` at (`x`, `y`). `out` must already be large enough. Returns an
    /// empty string, or the reason for failure.
    [[nodiscard]] std::string convert(AVFrame* frame, ColorInterpretation color, ScaleFilter filter, Image& out,
                                      int x, int y, int width, int height);

private:
    SwsPtr scaler_;
    FramePtr scaled_;
};

/// The largest rectangle with the source's shape that fits inside the target,
/// centered. Sizes are rounded to even numbers so that it stays centered exactly.
struct FitRect {
    int x = 0, y = 0, width = 0, height = 0;
};
[[nodiscard]] FitRect fitInside(int sourceWidth, int sourceHeight, int targetWidth, int targetHeight);

}  // namespace tbr::media
