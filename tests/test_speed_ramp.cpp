#include "core/SpeedRamp.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

using namespace tbr;
using Catch::Approx;

TEST_CASE("without a ramp a clip plays at its one speed", "[ramp]") {
    Clip clip;
    clip.durationFrames = 120;
    clip.speed = 0.5;
    CHECK(clipSpeedAt(clip, 0) == 0.5);
    CHECK(clipSpeedAt(clip, 119) == 0.5);
    CHECK(clipSourceFrames(clip, 60) == 30.0);
}

TEST_CASE("a ramp runs fast, slows through the moment, and returns to normal", "[ramp]") {
    Clip clip;
    clip.durationFrames = 120;
    clip.ramp = defaultRamp(120);
    CHECK(clip.ramp.slowAtFrame == 54);
    CHECK(clip.ramp.slowFrames == 48);
    // Slow section: frames 30 to 78.
    CHECK(clipSpeedAt(clip, 0) == Approx(1.5));
    CHECK(clipSpeedAt(clip, 15) == Approx(1.5));
    CHECK(clipSpeedAt(clip, 40) == Approx(0.4));
    CHECK(clipSpeedAt(clip, 70) == Approx(0.4));
    CHECK(clipSpeedAt(clip, 100) == Approx(1.0));
    CHECK(clipSpeedAt(clip, 119) == Approx(1.0));
    // The speed never jumps: neighbouring frames differ by a small step.
    for (int i = 1; i < 120; ++i) {
        REQUIRE(std::abs(clipSpeedAt(clip, i) - clipSpeedAt(clip, i - 1)) < 0.3);
        REQUIRE(clipSpeedAt(clip, i) > 0.0);
    }
    // The source position always moves forward, and adds up as expected:
    // roughly 27 fast frames, 48 slow ones and 39 at normal speed.
    double previous = -1;
    for (int i = 0; i <= 120; ++i) {
        const double at = clipSourceFrames(clip, i);
        REQUIRE(at > previous);
        previous = at;
    }
    CHECK(clipSourceFrames(clip, 120) == Approx(27 * 1.5 + 48 * 0.4 + 39 * 1.0 + 6 * 0.9).margin(6.0));
    // The clip's own speed multiplies the whole ramp.
    Clip half = clip;
    half.speed = 0.5;
    CHECK(clipSourceFrames(half, 120) == Approx(clipSourceFrames(clip, 120) * 0.5));
}
