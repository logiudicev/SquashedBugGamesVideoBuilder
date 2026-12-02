#include "media/CoverUp.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>

using namespace tbr;

namespace {

/// A picture of fine black and white stripes: the hardest thing to hide.
media::Image stripes(int width, int height) {
    media::Image image(width, height);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const std::uint8_t v = (x / 2) % 2 == 0 ? 255 : 0;
            std::uint8_t* p = image.at(x, y);
            p[0] = p[1] = p[2] = v;
            p[3] = 255;
        }
    }
    return image;
}

/// Largest difference between horizontal neighbors inside a box.
int contrast(const media::Image& image, int x0, int y0, int x1, int y1) {
    int most = 0;
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x + 1 < x1; ++x) most = std::max(most, std::abs(image.at(x, y)[0] - image.at(x + 1, y)[0]));
    }
    return most;
}

}  // namespace

TEST_CASE("a patch makes detail unreadable inside and leaves the rest alone", "[coverup]") {
    media::Image image = stripes(400, 240);
    const media::Image original = image;
    media::hidePatch(image, 0.75, 0.75, 0.25, 0.25);  // the bottom-right corner: x 300 to 400, y 180 to 240

    // Inside, the stripes are gone, right up to the picture's own edges.
    // (Neighbors differed by 255 before; what remains is a smooth gradient.)
    CHECK(contrast(image, 300, 180, 400, 240) <= 16);
    // Far away, nothing changed at all.
    for (int y = 0; y < 150; ++y) {
        for (int x = 0; x < 270; ++x) REQUIRE(image.at(x, y)[0] == original.at(x, y)[0]);
    }
    // Alpha is untouched.
    CHECK(image.at(350, 200)[3] == 255);
    // The blur fades in: just outside the rectangle the stripes are softened, not gone.
    const int near = contrast(image, 291, 200, 299, 210);
    CHECK(near > 4);
    CHECK(near < 255);
}

TEST_CASE("patches outside the picture or with no size do nothing", "[coverup]") {
    media::Image image = stripes(64, 64);
    const media::Image original = image;
    media::hidePatch(image, 0.2, 0.2, 0.0, 0.5);
    media::hidePatch(image, 1.5, 0.2, 0.3, 0.3);
    media::hidePatch(image, 0.2, -0.9, 0.3, 0.3);
    CHECK(image.pixels == original.pixels);
    // A rectangle reaching past the edge is clipped, not an error.
    media::hidePatch(image, 0.8, 0.8, 0.9, 0.9);
    CHECK(image.pixels != original.pixels);
}

TEST_CASE("a patch is filled from its surroundings, not from what it hides", "[coverup]") {
    // A dark scene with a bright white panel in it.
    media::Image image(400, 240);
    for (std::size_t i = 0; i < image.pixels.size(); i += 4) {
        image.pixels[i] = 30, image.pixels[i + 1] = 40, image.pixels[i + 2] = 50, image.pixels[i + 3] = 255;
    }
    for (int y = 100; y < 140; ++y) {
        for (int x = 150; x < 250; ++x) image.at(x, y)[0] = image.at(x, y)[1] = image.at(x, y)[2] = 255;
    }
    media::hidePatch(image, 140.0 / 400, 90.0 / 240, 120.0 / 400, 60.0 / 240);
    // Nothing of the white is left: the middle has the scene's own color.
    CHECK(std::abs(image.at(200, 120)[0] - 30) <= 2);
    CHECK(std::abs(image.at(200, 120)[1] - 40) <= 2);
    CHECK(std::abs(image.at(200, 120)[2] - 50) <= 2);
}

TEST_CASE("a trimmed strip next to a patch does not bleed into it", "[coverup]") {
    // The top 40 rows are a bright HUD that will be trimmed away; a patch sits right under it.
    media::Image image(400, 240);
    for (int y = 0; y < 240; ++y) {
        for (int x = 0; x < 400; ++x) {
            std::uint8_t* p = image.at(x, y);
            p[0] = p[1] = p[2] = static_cast<std::uint8_t>(y < 40 ? 255 : 20);
            p[3] = 255;
        }
    }
    const media::Image original = image;
    media::hidePatch(image, 0.1, 40.0 / 240, 0.3, 0.2, {0.0, 40.0 / 240, 1.0, 1.0});
    // The patch stays as dark as the scene, right up to the trim line.
    CHECK(image.at(100, 41)[0] <= 22);
    CHECK(image.at(100, 60)[0] <= 22);
    // And the trimmed strip itself is not touched.
    for (int x = 0; x < 400; ++x) REQUIRE(image.at(x, 39)[0] == original.at(x, 39)[0]);
}
