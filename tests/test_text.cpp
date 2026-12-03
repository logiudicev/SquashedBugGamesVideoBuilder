#include "graphics/TextRaster.hpp"
#include "media/ImageFile.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cstdlib>
#include <filesystem>
#include <numeric>

using namespace tbr;
using namespace tbr::graphics;
using Catch::Approx;
namespace fs = std::filesystem;

namespace {

const fs::path kFonts = fs::path(TBR_SOURCE_DIR) / "assets" / "fonts";

TextStyle anton(float size) {
    TextStyle style;
    style.font = kFonts / "Anton" / "Anton-Regular.ttf";
    style.size = size;
    return style;
}

/// Bounding box of the non-zero pixels: left, top, right, bottom (exclusive).
struct Box {
    int left = 0, top = 0, right = 0, bottom = 0;
    [[nodiscard]] int width() const { return right - left; }
    [[nodiscard]] int height() const { return bottom - top; }
};
Box inkBox(const std::vector<std::uint8_t>& mask, int width, int height) {
    Box box{width, height, 0, 0};
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            if (mask[static_cast<std::size_t>(y) * width + x] > 0) {
                box.left = std::min(box.left, x);
                box.right = std::max(box.right, x + 1);
                box.top = std::min(box.top, y);
                box.bottom = std::max(box.bottom, y + 1);
            }
        }
    }
    return box;
}

long long sum(const std::vector<std::uint8_t>& mask) { return std::accumulate(mask.begin(), mask.end(), 0LL); }

}  // namespace

TEST_CASE("text is drawn, measured and deterministic", "[text]") {
    TextRasterizer rasterizer;
    std::string error;
    const TextBitmap bitmap = rasterizer.rasterize("TITANS", anton(200), error);
    INFO(error);
    REQUIRE_FALSE(bitmap.empty());
    CHECK(bitmap.missingGlyphs == 0);
    CHECK(sum(bitmap.fill) > 0);
    CHECK(sum(bitmap.outline) == 0);
    CHECK(sum(bitmap.shadow) == 0);
    CHECK(bitmap.blockWidth == Approx(rasterizer.measure("TITANS", anton(200), error)));

    // The ink lies inside the bitmap with room to spare, and near the block.
    const Box ink = inkBox(bitmap.fill, bitmap.width, bitmap.height);
    CHECK(ink.left > 0);
    CHECK(ink.top > 0);
    CHECK(ink.right < bitmap.width);
    CHECK(ink.bottom < bitmap.height);
    CHECK(std::abs(ink.width() - static_cast<int>(bitmap.blockWidth)) < 30);
    // Capital letters of a 200 px font are roughly 140 to 180 px tall.
    CHECK(ink.height() > 120);
    CHECK(ink.height() < 200);

    const TextBitmap again = rasterizer.rasterize("TITANS", anton(200), error);
    CHECK(again.fill == bitmap.fill);
}

TEST_CASE("text scales exactly with size, so 4K is 1080p doubled", "[text]") {
    TextRasterizer rasterizer;
    std::string error;
    const float small = rasterizer.measure("WISHLIST NOW ON STEAM", anton(60), error);
    const float large = rasterizer.measure("WISHLIST NOW ON STEAM", anton(120), error);
    CHECK(large == Approx(small * 2.0f).epsilon(0.002));
}

TEST_CASE("kerning and tracking change the width", "[text]") {
    TextRasterizer rasterizer;
    std::string error;
    TextStyle style;
    style.font = kFonts / "Montserrat" / "Montserrat-Black.ttf";
    style.size = 100;
    // "AV" is the classic kerning pair: together they are narrower than apart.
    const float together = rasterizer.measure("AV", style, error);
    const float apart = rasterizer.measure("A", style, error) + rasterizer.measure("V", style, error);
    INFO(error);
    CHECK(together < apart - 1.0f);

    TextStyle tracked = style;
    tracked.tracking = 100;  // a tenth of an em between letters
    CHECK(rasterizer.measure("ABC", tracked, error) == Approx(rasterizer.measure("ABC", style, error) + 20.0f));
}

TEST_CASE("outline and shadow extend the letter shapes", "[text]") {
    TextRasterizer rasterizer;
    std::string error;
    TextStyle style = anton(160);
    style.outline = 8;
    style.shadowBlur = 12;
    style.shadowOffsetX = 10;
    style.shadowOffsetY = 14;
    const TextBitmap bitmap = rasterizer.rasterize("RAGE", style, error);
    REQUIRE_FALSE(bitmap.empty());
    const Box fill = inkBox(bitmap.fill, bitmap.width, bitmap.height);
    const Box outline = inkBox(bitmap.outline, bitmap.width, bitmap.height);
    const Box shadow = inkBox(bitmap.shadow, bitmap.width, bitmap.height);
    // The outline grows the shape by its thickness on every side.
    CHECK(std::abs((fill.left - outline.left) - 8) <= 1);
    CHECK(std::abs((outline.right - fill.right) - 8) <= 1);
    CHECK(std::abs((fill.top - outline.top) - 8) <= 1);
    CHECK(std::abs((outline.bottom - fill.bottom) - 8) <= 1);
    // Every filled pixel is also inside the outline mask.
    for (std::size_t i = 0; i < bitmap.fill.size(); ++i) REQUIRE(bitmap.outline[i] >= bitmap.fill[i]);
    // The shadow is offset down and right, soft, and not clipped by the bitmap edge.
    CHECK(shadow.right > outline.right);
    CHECK(shadow.bottom > outline.bottom);
    CHECK(shadow.right < bitmap.width);
    CHECK(shadow.bottom < bitmap.height);
    // Blurring spreads the coverage without creating or losing much of it.
    CHECK(static_cast<double>(sum(bitmap.shadow)) == Approx(static_cast<double>(sum(bitmap.outline))).epsilon(0.02));
}

TEST_CASE("multiple lines, alignment and variable font weight", "[text]") {
    TextRasterizer rasterizer;
    std::string error;
    TextStyle style = anton(80);
    style.align = TextAlign::Left;
    const TextBitmap left = rasterizer.rasterize("BLOOD\nRAGE IS HERE", style, error);
    style.align = TextAlign::Right;
    const TextBitmap right = rasterizer.rasterize("BLOOD\nRAGE IS HERE", style, error);
    const TextBitmap single = rasterizer.rasterize("BLOOD", anton(80), error);
    CHECK(left.blockHeight > single.blockHeight * 1.8f);
    CHECK(left.blockWidth == right.blockWidth);
    // The short first line hugs the left edge in one and the right edge in the other.
    const int rows = left.height / 2;
    const Box leftTop = inkBox({left.fill.begin(), left.fill.begin() + static_cast<std::ptrdiff_t>(left.width) * rows}, left.width, rows);
    const Box rightTop = inkBox({right.fill.begin(), right.fill.begin() + static_cast<std::ptrdiff_t>(right.width) * rows}, right.width, rows);
    CHECK(leftTop.left < rightTop.left - 50);

    TextStyle light;
    light.font = kFonts / "Oswald" / "Oswald-Variable.ttf";
    light.size = 100;
    light.weight = 200;
    TextStyle bold = light;
    bold.weight = 700;
    const TextBitmap thin = rasterizer.rasterize("TITANS", light, error);
    const TextBitmap heavy = rasterizer.rasterize("TITANS", bold, error);
    INFO(error);
    CHECK(sum(heavy.fill) > sum(thin.fill) * 13 / 10);
}

TEST_CASE("font problems are reported, not crashed on", "[text]") {
    TextRasterizer rasterizer;
    std::string error;
    TextStyle style;
    CHECK(rasterizer.rasterize("X", style, error).empty());
    CHECK_THAT(error, Catch::Matchers::ContainsSubstring("no font"));
    style.font = kFonts / "missing.ttf";
    CHECK(rasterizer.rasterize("X", style, error).empty());
    CHECK_THAT(error, Catch::Matchers::ContainsSubstring("cannot load"));
    TextStyle huge = anton(100000);
    CHECK(rasterizer.rasterize("X", huge, error).empty());
    // Characters the font lacks are counted so the interface can warn.
    const TextBitmap cjk = rasterizer.rasterize("\xE6\x97\xA5\xE6\x9C\xAC", anton(64), error);
    CHECK(cjk.missingGlyphs == 2);
    // An empty string is a valid, blank bitmap.
    const TextBitmap blank = rasterizer.rasterize("", anton(64), error);
    CHECK(sum(blank.fill) == 0);
}

TEST_CASE("PNG files round-trip exactly, with alpha", "[image]") {
    media::Image image(64, 48);
    for (int y = 0; y < 48; ++y) {
        for (int x = 0; x < 64; ++x) {
            std::uint8_t* p = image.at(x, y);
            p[0] = static_cast<std::uint8_t>(x * 4);
            p[1] = static_cast<std::uint8_t>(y * 5);
            p[2] = static_cast<std::uint8_t>(x + y);
            p[3] = static_cast<std::uint8_t>(255 - x * 3);
        }
    }
    const fs::path file = fs::temp_directory_path() / ("tbr_png_test_" + std::to_string(std::rand()) + ".png");
    REQUIRE(media::savePng(image, file).empty());
    std::string error;
    const media::Image loaded = media::loadImage(file, error);
    INFO(error);
    REQUIRE(loaded.width == 64);
    REQUIRE(loaded.height == 48);
    CHECK(loaded.pixels == image.pixels);
    fs::remove(file);
    CHECK(media::loadImage(file, error).empty());
    CHECK_THAT(error, Catch::Matchers::ContainsSubstring("cannot open"));
}
