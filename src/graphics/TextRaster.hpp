// Turns a line or block of text into coverage masks at an exact pixel size.
//
// Text is rasterised for the output resolution it will be shown at, so a 4K
// export gets glyphs drawn for 4K rather than scaled-up ones. HarfBuzz does
// shaping and kerning; FreeType draws the outlines without hinting, so the
// same text keeps the same shape at every size.
#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace tbr::graphics {

enum class TextAlign { Left, Centre, Right };

struct TextStyle {
    std::filesystem::path font;
    float size = 96.0f;          ///< Pixels per em.
    float tracking = 0.0f;       ///< Extra space between letters, in thousandths of an em.
    float lineSpacing = 1.0f;    ///< Multiplier on the font's own line height.
    float outline = 0.0f;        ///< Outline thickness in pixels, outside the letter shapes.
    float shadowBlur = 0.0f;     ///< Shadow softness in pixels; 0 with no offset means no shadow.
    float shadowOffsetX = 0.0f;  ///< Pixels to the right.
    float shadowOffsetY = 0.0f;  ///< Pixels down.
    int weight = 0;              ///< For variable fonts: 100 to 900. 0 keeps the font's default.
    TextAlign align = TextAlign::Centre;
};

/// Three single-channel masks of identical size. A pixel's value is how much
/// of it is covered (0 to 255). Draw shadow, then outline, then fill.
struct TextBitmap {
    int width = 0;
    int height = 0;
    /// Where the bitmap's top-left corner sits relative to the text block's
    /// top-left corner (negative: outline and shadow extend beyond the block).
    int offsetX = 0;
    int offsetY = 0;
    /// Size of the text block itself: widest line, and line count times line height.
    float blockWidth = 0;
    float blockHeight = 0;
    /// Distance from the block's top to the first baseline.
    float firstBaseline = 0;
    /// Characters the font has no shape for (drawn as its "missing" box).
    int missingGlyphs = 0;
    std::vector<std::uint8_t> fill, outline, shadow;

    [[nodiscard]] bool empty() const { return width == 0 || height == 0; }
};

/// Loads fonts and rasterises text. Keeps fonts open between calls; one
/// instance per thread.
class TextRasterizer {
public:
    TextRasterizer();
    ~TextRasterizer();
    TextRasterizer(const TextRasterizer&) = delete;
    TextRasterizer& operator=(const TextRasterizer&) = delete;

    /// `text` is UTF-8; '\n' starts a new line. Returns an empty bitmap and
    /// sets `error` if the font cannot be used.
    [[nodiscard]] TextBitmap rasterize(std::string_view text, const TextStyle& style, std::string& error);

    /// Width in pixels of one line of text, without drawing it.
    [[nodiscard]] float measure(std::string_view line, const TextStyle& style, std::string& error);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace tbr::graphics
