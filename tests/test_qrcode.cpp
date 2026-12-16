// The end card's QR codes: the right size, a white quiet zone, the three
// finder squares where scanners look for them, and nothing for text too long
// to encode. (That the rendered codes scan was checked with a decoder on
// rendered end cards; see docs/PROJECT_FORMAT.md for where they appear.)

#include "media/QrCode.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>

using namespace tbr;

namespace {

bool dark(const media::Image& image, int x, int y) { return image.row(y)[x * 4] < 128; }

}  // namespace

TEST_CASE("a QR code has a quiet zone and three finder squares", "[qr]") {
    const std::string url = "https://discord.gg/squashedbug";
    // 30 bytes: version 3 (29 squares), plus four white squares each side.
    REQUIRE(media::qrCodeSize(url) == 37);
    const int scale = 3;
    const media::Image image = media::makeQrCode(url, scale);
    REQUIRE(image.width == 37 * scale);
    REQUIRE(image.height == 37 * scale);
    // The quiet zone is white all round.
    for (int i = 0; i < image.width; ++i) {
        for (int band = 0; band < 4 * scale; ++band) {
            CHECK_FALSE(dark(image, i, band));
            CHECK_FALSE(dark(image, i, image.height - 1 - band));
            CHECK_FALSE(dark(image, band, i));
            CHECK_FALSE(dark(image, image.width - 1 - band, i));
        }
    }
    // A finder square at three corners: dark ring, light ring, dark center.
    const auto finder = [&](int mx, int my) {
        const auto at = [&](int dx, int dy) { return dark(image, (mx + dx) * scale + scale / 2, (my + dy) * scale + scale / 2); };
        CHECK(at(0, 0));
        CHECK(at(6, 6));
        CHECK(at(6, 0));
        CHECK_FALSE(at(1, 1));
        CHECK_FALSE(at(5, 1));
        CHECK(at(3, 3));
        CHECK(at(2, 4));
    };
    finder(4, 4);
    finder(4 + 29 - 7, 4);
    finder(4, 4 + 29 - 7);
}

TEST_CASE("text too long for a QR code gives no code", "[qr]") {
    const std::string huge(4000, 'a');
    CHECK(media::qrCodeSize(huge) == 0);
    CHECK(media::makeQrCode(huge, 2).empty());
    CHECK(media::makeQrCode("", 2).empty());
}

TEST_CASE("a longer address makes a bigger code", "[qr]") {
    const int small = media::qrCodeSize("https://x.io");
    const int large = media::qrCodeSize("https://store.steampowered.com/app/1234560/Titans_Blood_Rage_Definitive_Edition/");
    CHECK(small >= 21 + 8);
    CHECK(large > small);
}
