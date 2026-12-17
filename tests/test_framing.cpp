#include "core/FramingMath.hpp"
#include "core/Project.hpp"

#include <cmath>
#include <vector>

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

TEST_CASE("a followed path is steadied: no overshoot, no lag, never faster than the limit", "[framing][follow]") {
    // The hero jumps from the left third to the right third at point 20 (2 s in, a point every 0.1 s).
    std::vector<double> jump(100, 0.2);
    for (std::size_t i = 20; i < jump.size(); ++i) jump[i] = 0.8;
    const std::vector<double> steady = steadyFollow(jump, 0.1, 0.6);
    REQUIRE(steady.size() == jump.size());
    for (std::size_t i = 1; i < steady.size(); ++i) {
        CHECK(steady[i] >= steady[i - 1] - 1e-9);                 // only ever toward the hero: no overshoot, no bounce
        CHECK(std::fabs(steady[i] - steady[i - 1]) <= 0.06 + 1e-9);  // 0.6 widths a second at most: never a whip
    }
    CHECK(steady.front() > 0.19);
    CHECK(steady.back() > 0.79);
    CHECK(steady.back() < 0.81);
    // Run forward and back, it is centered on the jump instead of trailing it.
    CHECK(std::fabs(steady[20] - 0.5) < 0.12);

    // A twitch from frame to frame is calmed almost away.
    std::vector<double> twitch(100);
    for (std::size_t i = 0; i < twitch.size(); ++i) twitch[i] = i % 2 ? 0.55 : 0.45;
    const std::vector<double> calm = steadyFollow(twitch, 0.1, 0.6);
    for (std::size_t i = 10; i < 90; ++i) CHECK(std::fabs(calm[i] - 0.5) < 0.02);

    CHECK(steadyFollow({0.3}, 0.1).size() == 1);
    CHECK(steadyFollow({}, 0.1).empty());
}

TEST_CASE("places set by hand pan the crop, or correct a followed path", "[framing][keys]") {
    Framing pan;
    pan.centerX = 0.5;
    pan.setKey(60, 0.8);
    pan.setKey(0, 0.2);
    REQUIRE(pan.keys.size() == 2);
    CHECK(pan.keys.front().frame == 0);  // kept in order
    CHECK(pan.centerXAt(0) == 0.2);
    CHECK(std::fabs(pan.centerXAt(30) - 0.5) < 1e-9);
    CHECK(pan.centerXAt(60) == 0.8);
    CHECK(pan.centerXAt(120) == 0.8);  // held after the last
    CHECK(pan.centerXAt(-5) == 0.2);
    double last = 0.0;
    for (std::int64_t f = 0; f <= 60; ++f) {
        CHECK(pan.centerXAt(f) >= last - 1e-12);  // eased, never back and forth
        last = pan.centerXAt(f);
    }
    // Setting near an existing place moves it instead of adding one.
    pan.setKey(62, 0.7, 3);
    CHECK(pan.keys.size() == 2);
    CHECK(pan.keys.back().x == 0.7);
    CHECK(pan.keys.back().frame == 60);

    // With a followed path, a place set by hand moves the path through it.
    Framing followed;
    for (int i = 0; i <= 20; ++i) followed.follow.push_back(0.3 + 0.02 * i);  // 0.3 to 0.7 over 120 frames
    const double before = followed.centerXAt(30);
    followed.setKey(30, before + 0.1);
    CHECK(std::fabs(followed.centerXAt(30) - (before + 0.1)) < 1e-9);
    CHECK(std::fabs(followed.centerXAt(90) - (followed.follow[15] + 0.1)) < 1e-9);  // the same correction, held
    CHECK(followed.centerXAt(119) <= 1.0);
}
