#include "core/FramingMath.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

using namespace tbr;
using Catch::Approx;

TEST_CASE("fill: same shape shows everything", "[framing]") {
    const FramingResult r = computeFraming(1920, 1080, 1.0, Framing{}, 3840, 2160);
    CHECK(r.source.x == 0);
    CHECK(r.source.y == 0);
    CHECK(r.source.width == 1920);
    CHECK(r.source.height == 1080);
    CHECK(r.target.width == 3840);
    CHECK(r.target.height == 2160);
    CHECK_FALSE(r.background);
}

TEST_CASE("fill: landscape into vertical crops the sides around the chosen center", "[framing]") {
    Framing framing;
    FramingResult r = computeFraming(1920, 1080, 1.0, framing, 1080, 1920);
    CHECK(r.source.height == 1080);
    CHECK(r.source.width == Approx(607.5));
    CHECK(r.source.x == Approx(656.25));

    framing.centerX = 0.75;
    r = computeFraming(1920, 1080, 1.0, framing, 1080, 1920);
    CHECK(r.source.x == Approx(1440 - 303.75));

    // A center at the very edge is pushed back so nothing outside the picture shows.
    framing.centerX = 1.0;
    r = computeFraming(1920, 1080, 1.0, framing, 1080, 1920);
    CHECK(r.source.x + r.source.width == Approx(1920));
    framing.centerX = 0.0;
    r = computeFraming(1920, 1080, 1.0, framing, 1080, 1920);
    CHECK(r.source.x == Approx(0));
}

TEST_CASE("fill: zoom crops further and keeps the output shape", "[framing]") {
    Framing framing;
    framing.zoom = 2.0;
    const FramingResult r = computeFraming(1920, 1080, 1.0, framing, 2160, 2160);
    CHECK(r.source.width == Approx(540));
    CHECK(r.source.height == Approx(540));
    CHECK(r.source.x == Approx(690));
    CHECK(r.source.y == Approx(270));
}

TEST_CASE("the HUD crop removes an equal margin on every side", "[framing]") {
    const Box usable = usableSource(1920, 1080, 1.1);
    CHECK(usable.width == Approx(1920 / 1.1));
    CHECK(usable.x == Approx((1920 - 1920 / 1.1) / 2));
    const FramingResult r = computeFraming(1920, 1080, 1.1, Framing{}, 1920, 1080);
    CHECK(r.source.x == Approx(usable.x));
    CHECK(r.source.width == Approx(usable.width));
    // Out-of-range values are limited rather than trusted.
    CHECK(usableSource(1920, 1080, 5.0).width == Approx(1920 / 1.15));
    CHECK(usableSource(1920, 1080, 0.5).width == 1920);
}

TEST_CASE("fit: the whole picture, centered, with or without a blurred background", "[framing]") {
    Framing framing;
    framing.mode = FramingMode::Fit;
    FramingResult r = computeFraming(1920, 1080, 1.0, framing, 1080, 1920);
    CHECK(r.source.width == 1920);
    CHECK(r.target.width == 1080);
    CHECK(r.target.height == Approx(607.5));
    CHECK(r.target.y == Approx(656.25));
    CHECK_FALSE(r.background);

    framing.mode = FramingMode::BlurFit;
    r = computeFraming(1920, 1080, 1.0, framing, 1080, 1920);
    CHECK(r.background);
    CHECK(r.backgroundSource.width == Approx(607.5));
    CHECK(r.backgroundSource.height == 1080);

    // When the shapes match there are no bars, so no background is drawn.
    r = computeFraming(1920, 1080, 1.0, framing, 3840, 2160);
    CHECK_FALSE(r.background);
    CHECK(r.target.width == 3840);
}

TEST_CASE("fit with zoom enlarges the picture and crops what leaves the frame", "[framing]") {
    Framing framing;
    framing.mode = FramingMode::BlurFit;
    framing.zoom = 1.5;
    const FramingResult r = computeFraming(1920, 1080, 1.0, framing, 1080, 1920);
    // 607.5 px tall becomes 911.25; the width would be 1620 but the frame is 1080.
    CHECK(r.target.height == Approx(911.25));
    CHECK(r.target.width == 1080);
    CHECK(r.target.x == 0);
    CHECK(r.source.height == 1080);
    CHECK(r.source.width == Approx(1280));
    CHECK(r.source.x == Approx(320));
    // The scale is the same in both directions: no stretching.
    CHECK(r.target.width / r.source.width == Approx(r.target.height / r.source.height));
    CHECK(r.background);
}

TEST_CASE("trimming an edge hides a HUD by enlarging what is left", "[framing]") {
    EdgeTrim trim;
    trim.top = 0.15;
    // 16:9 into 16:9: the top 15 % goes, and so does 7.5 % from each side to keep the shape.
    FramingResult r = computeFraming(1920, 1080, 1.0, Framing{}, 1920, 1080, trim);
    CHECK(r.source.y == Approx(162));
    CHECK(r.source.height == Approx(918));
    CHECK(r.source.width == Approx(1632));
    CHECK(r.source.x == Approx(144));
    CHECK(r.target.width == 1920);
    // Vertical: the full remaining height is used and nothing above it is shown.
    r = computeFraming(1920, 1080, 1.0, Framing{}, 1080, 1920, trim);
    CHECK(r.source.y == Approx(162));
    CHECK(r.source.height == Approx(918));
    // Fit modes show only the trimmed picture too.
    Framing fit;
    fit.mode = FramingMode::BlurFit;
    r = computeFraming(1920, 1080, 1.0, fit, 1080, 1920, trim);
    CHECK(r.source.y == Approx(162));
    CHECK(r.backgroundSource.y >= 162 - 1e-9);
    // All four edges, with out-of-range values limited.
    trim = {0.1, 0.1, 0.2, 0.9};
    const Box box = usableSource(1000, 1000, 1.0, trim);
    CHECK(box.x == Approx(200));
    CHECK(box.y == Approx(100));
    CHECK(box.width == Approx(450));
    CHECK(box.height == Approx(800));
}
