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

TEST_CASE("a blur patch makes detail unreadable inside and leaves the rest alone", "[coverup]") {
    media::Image image = stripes(400, 240);
    const media::Image original = image;
    media::blurPatch(image, 0.75, 0.75, 0.25, 0.25);  // the bottom-right corner: x 300 to 400, y 180 to 240

    // Inside, the stripes are gone, right up to the picture's own edges.
    CHECK(contrast(image, 300, 180, 400, 240) <= 4);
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

TEST_CASE("blur patches outside the picture or with no size do nothing", "[coverup]") {
    media::Image image = stripes(64, 64);
    const media::Image original = image;
    media::blurPatch(image, 0.2, 0.2, 0.0, 0.5);
    media::blurPatch(image, 1.5, 0.2, 0.3, 0.3);
    media::blurPatch(image, 0.2, -0.9, 0.3, 0.3);
    CHECK(image.pixels == original.pixels);
    // A rectangle reaching past the edge is clipped, not an error.
    media::blurPatch(image, 0.8, 0.8, 0.9, 0.9);
    CHECK(image.pixels != original.pixels);
}
