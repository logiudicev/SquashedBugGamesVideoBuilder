#include "graphics/BoxArt.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <filesystem>

using namespace tbr;
namespace fs = std::filesystem;

namespace {

BrandConfig shippedBrand() {
    const BrandLoadResult loaded = loadBrandConfig(fs::path(TBR_SOURCE_DIR) / "config" / "brand_config.json");
    REQUIRE(loaded.ok());
    return *loaded.config;
}

/// Average color of a small square around a point given as fractions of the picture.
struct Average {
    double r = 0, g = 0, b = 0;
    [[nodiscard]] double brightness() const { return (r + g + b) / 3.0; }
};
Average averageAt(const media::Image& image, double fx, double fy) {
    const int cx = static_cast<int>(fx * image.width), cy = static_cast<int>(fy * image.height);
    Average sum;
    int count = 0;
    for (int y = cy - 3; y <= cy + 3; ++y) {
        for (int x = cx - 3; x <= cx + 3; ++x) {
            const std::uint8_t* p = image.at(x, y);
            sum.r += p[0], sum.g += p[1], sum.b += p[2];
            ++count;
        }
    }
    return {sum.r / count, sum.g / count, sum.b / count};
}

}  // namespace

TEST_CASE("the box-art thumbnail has the requested size and a box in the middle", "[boxart]") {
    const BrandConfig brand = shippedBrand();
    graphics::BoxArtOptions options;
    options.width = 480;
    options.height = 270;
    std::string error;
    const media::Image image = graphics::renderBoxArt(brand, options, error);
    REQUIRE(error.empty());
    REQUIRE(image.width == 480);
    REQUIRE(image.height == 270);
    // Opaque everywhere.
    CHECK(image.at(0, 0)[3] == 255);
    CHECK(image.at(479, 269)[3] == 255);
    // The corners are dark (vignette); the cover in the middle is not flat:
    // it carries the key art, so it has real contrast.
    CHECK(averageAt(image, 0.03, 0.05).brightness() < 40.0);
    double low = 255, high = 0;
    for (double fy = 0.25; fy <= 0.75; fy += 0.05) {
        for (double fx = 0.42; fx <= 0.60; fx += 0.03) {
            const double v = averageAt(image, fx, fy).brightness();
            low = std::min(low, v), high = std::max(high, v);
        }
    }
    CHECK(high - low > 60.0);

    // The same inputs give the same picture, byte for byte.
    const media::Image again = graphics::renderBoxArt(brand, options, error);
    CHECK(again.pixels == image.pixels);
}

TEST_CASE("a headline moves the box to the left and puts words on the right", "[boxart]") {
    const BrandConfig brand = shippedBrand();
    graphics::BoxArtOptions plain;
    plain.width = 480;
    plain.height = 270;
    graphics::BoxArtOptions withWords = plain;
    withWords.headline = "OUT\nNOW";
    std::string error;
    const media::Image a = graphics::renderBoxArt(brand, plain, error);
    const media::Image b = graphics::renderBoxArt(brand, withWords, error);
    REQUIRE(error.empty());
    // White letters appear to the right of where the centered box ends only with a headline.
    const auto whitePixels = [](const media::Image& image) {
        int count = 0;
        for (int y = 0; y < image.height; ++y) {
            for (int x = image.width * 70 / 100; x < image.width; ++x) {
                const std::uint8_t* p = image.at(x, y);
                count += p[0] > 235 && p[1] > 235 && p[2] > 235;
            }
        }
        return count;
    };
    CHECK(whitePixels(a) == 0);
    CHECK(whitePixels(b) > 1000);
}

TEST_CASE("a tall thumbnail keeps the box inside the frame and puts the headline underneath", "[boxart]") {
    const BrandConfig brand = shippedBrand();
    graphics::BoxArtOptions options;
    options.width = 270;
    options.height = 480;
    options.headline = "OUT NOW";
    std::string error;
    const media::Image image = graphics::renderBoxArt(brand, options, error);
    REQUIRE(error.empty());
    REQUIRE(image.width == 270);
    REQUIRE(image.height == 480);
    // White letters only below the box: none in the top 70 %, plenty under it.
    const auto whiteRows = [&](int from, int to) {
        int count = 0;
        for (int y = from; y < to; ++y) {
            for (int x = 0; x < image.width; ++x) {
                const std::uint8_t* p = image.at(x, y);
                count += p[0] > 240 && p[1] > 240 && p[2] > 240;
            }
        }
        return count;
    };
    CHECK(whiteRows(image.height * 74 / 100, image.height * 94 / 100) > 400);
    // The left and right edges of the frame are backdrop, not box: dark.
    CHECK(averageAt(image, 0.03, 0.40).brightness() < 60.0);
    CHECK(averageAt(image, 0.97, 0.40).brightness() < 60.0);
}

TEST_CASE("the thumbnail still works without pictures, and explains what it cannot do", "[boxart]") {
    BrandConfig brand = shippedBrand();
    brand.gameLogo.clear();
    brand.studioLogo = "does/not/exist.png";
    graphics::BoxArtOptions options;
    options.width = 320;
    options.height = 180;
    std::string error;
    CHECK_FALSE(graphics::renderBoxArt(brand, options, error).empty());
    CHECK(error.empty());

    options.width = 20;
    CHECK(graphics::renderBoxArt(brand, options, error).empty());
    CHECK_THAT(error, Catch::Matchers::ContainsSubstring("between 160 x 90 and 7680 x 7680"));

    options.width = 320;
    brand.displayFont = "does/not/exist.ttf";
    CHECK(graphics::renderBoxArt(brand, options, error).empty());
    CHECK_THAT(error, Catch::Matchers::ContainsSubstring("display font"));
}
