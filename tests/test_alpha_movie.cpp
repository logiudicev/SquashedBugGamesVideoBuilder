// Moving logos with transparency: WebM VP9 alpha, ProRes 4444, animated GIF.
// Each test file is 64 x 48, ten frames at 10 per second, of a red 16 x 16
// square moving 4 pixels right each frame (from x = 0) at y = 16, on nothing.
#include "media/AlphaMovie.hpp"
#include "media/ImageFile.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <string>

using namespace tbr;

namespace {

const std::filesystem::path kData = std::filesystem::path(TBR_SOURCE_DIR) / "tests" / "data";

// Where the square's left edge is in a picture: the first column that is solid and red.
int squareLeft(const media::Image& image) {
    for (int x = 0; x < image.width; ++x) {
        const std::uint8_t* p = image.at(x, 24);
        if (p[3] > 200 && p[0] > 200 && p[1] < 60) return x;
    }
    return -1;
}

}  // namespace

TEST_CASE("moving logos keep their transparency and play in time", "[alpha]") {
    for (const char* name : {"logo_alpha.webm", "logo_alpha.mov", "logo_alpha.gif"}) {
        INFO(name);
        const std::filesystem::path file = kData / name;
        CHECK(media::isMovieFile(file));
        std::string error;
        auto movie = media::AlphaMovie::open(file, error);
        REQUIRE(movie);
        CHECK(error.empty());
        CHECK(movie->width() == 64);
        CHECK(movie->height() == 48);
        CHECK(movie->hasAlpha());
        CHECK(movie->seconds() > 0.9);
        CHECK(movie->seconds() < 1.1);

        media::Image picture;
        REQUIRE(movie->frameAt(0.0, picture).empty());
        REQUIRE(picture.width == 64);
        CHECK(squareLeft(picture) == 0);
        CHECK(picture.at(40, 5)[3] < 10);   // nothing there: see-through
        CHECK(picture.at(8, 24)[3] > 245);  // the square: solid

        REQUIRE(movie->frameAt(0.55, picture).empty());  // frame 5
        CHECK(squareLeft(picture) == 20);
        CHECK(movie->shownTime() > 0.49);
        CHECK(movie->shownTime() < 0.51);
        CHECK(picture.at(2, 24)[3] < 10);  // where the square was

        // Going back starts again from the top.
        REQUIRE(movie->frameAt(0.1, picture).empty());
        CHECK(squareLeft(picture) == 4);

        // Past the end the last frame stays.
        REQUIRE(movie->frameAt(30.0, picture).empty());
        CHECK(squareLeft(picture) == 36);
    }
}

TEST_CASE("a moving logo used as a still is its last frame", "[alpha]") {
    std::string error;
    const media::Image still = media::loadImage(kData / "logo_alpha.webm", error);
    REQUIRE(error.empty());
    REQUIRE(still.width == 64);
    CHECK(squareLeft(still) == 36);
    CHECK(media::hasTransparency(still));
}

TEST_CASE("a file that is not a moving picture is refused with the reason", "[alpha]") {
    std::string error;
    CHECK_FALSE(media::isMovieFile("logo.png"));
    CHECK(media::isMovieFile("Logo.WEBM"));
    CHECK_FALSE(media::AlphaMovie::open(kData / "missing.webm", error));
    CHECK(error.find("missing.webm") != std::string::npos);
}
