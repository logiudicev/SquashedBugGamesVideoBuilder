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

TEST_CASE("an impact frame stops the picture on the hit, then catches up by the time it lets go", "[ramp][impact]") {
    Clip clip;
    clip.durationFrames = 120;
    clip.impact = defaultImpact(40, 60.0);
    REQUIRE(clip.impact.enabled);
    CHECK(clip.impact.holdFrames == 8);  // about an eighth of a second
    const ImpactTiming timing = impactTiming(clip);
    CHECK(timing.at == 40);
    CHECK(timing.hold == 8);

    // Up to the hit: as any clip.
    CHECK(clipSourceFrames(clip, 0) == 0.0);
    CHECK(clipSourceFrames(clip, 40) == 40.0);
    // Frozen for eight frames.
    for (std::int64_t f = 40; f < 48; ++f) {
        CHECK(timing.holds(f));
        CHECK(clipSourceFrames(clip, f) == 40.0);
        CHECK(clipSpeedAt(clip, f) == 0.0);
    }
    // Then twice as fast for eight more, and back where it would have been.
    CHECK(timing.catchesUp(48));
    CHECK(clipSpeedAt(clip, 48) == 2.0);
    CHECK(clipSourceFrames(clip, 52) == 48.0);
    CHECK(clipSourceFrames(clip, 56) == 56.0);
    CHECK_FALSE(timing.catchesUp(56));
    CHECK(clipSpeedAt(clip, 56) == 1.0);
    CHECK(clipSourceFrames(clip, 120) == 120.0);  // the shot uses the same footage as without it
    // The picture never runs backwards.
    for (std::int64_t f = 1; f <= 120; ++f) CHECK(clipSourceFrames(clip, f) >= clipSourceFrames(clip, f - 1));

    // At another speed the footage scales with it.
    clip.speed = 0.5;
    CHECK(clipSourceFrames(clip, 44) == 20.0);
    CHECK(clipSourceFrames(clip, 120) == 60.0);
}

TEST_CASE("an impact frame is fitted to its clip, and gone when the clip is too short for it", "[ramp][impact]") {
    Clip clip;
    clip.durationFrames = 50;
    clip.impact = defaultImpact(40, 60.0);  // only ten frames left: five to freeze, five to catch up
    CHECK(impactTiming(clip).hold == 5);
    CHECK(clipSourceFrames(clip, 50) == 50.0);
    clip.durationFrames = 40;  // trimmed to before the hit
    CHECK(impactTiming(clip).hold == 0);
    CHECK(clipSourceFrames(clip, 40) == 40.0);
    clip.impact.enabled = false;
    clip.durationFrames = 120;
    CHECK(impactTiming(clip).hold == 0);
    CHECK(clipSpeedAt(clip, 42) == 1.0);

    // With slow motion in the same clip both apply: stopped is stopped.
    clip.impact = defaultImpact(90, 60.0);
    clip.ramp = defaultRamp(120);
    CHECK(clipSpeedAt(clip, 92) == 0.0);
    CHECK(clipSourceFrames(clip, 95) == clipSourceFrames(clip, 90));
}

TEST_CASE("what follows the picture stands still with it during a freeze on a hit", "[ramp][impact]") {
    Clip clip;
    clip.durationFrames = 120;
    // Without a freeze: every frame is its own picture.
    for (const std::int64_t f : {0, 40, 47, 119}) CHECK(pictureFrame(clip, f) == f);
    clip.impact = defaultImpact(40, 60.0);  // frozen for frames 40 to 47, catching up until 56
    CHECK(pictureFrame(clip, 39) == 39);
    for (std::int64_t f = 40; f < 48; ++f) CHECK(pictureFrame(clip, f) == 40);
    CHECK(pictureFrame(clip, 48) == 40);
    CHECK(pictureFrame(clip, 52) == 48);
    CHECK(pictureFrame(clip, 56) == 56);
    CHECK(pictureFrame(clip, 100) == 100);
    // It is the picture's own frame at every moment.
    for (std::int64_t f = 0; f < 120; ++f) CHECK(static_cast<double>(pictureFrame(clip, f)) == clipSourceFrames(clip, f));
}

TEST_CASE("a moment of the footage is found in a clip at any speed and through slow motion", "[ramp]") {
    Clip clip;
    clip.durationFrames = 120;
    // Normal speed: the frame is the moment, also before the start and past the end.
    for (const std::int64_t f : {-30, 0, 17, 120, 400}) {
        CHECK(clipSourceAt(clip, f) == static_cast<double>(f));
        CHECK(clipFrameAtSource(clip, static_cast<double>(f)) == f);
    }
    // Half speed: every frame of footage is two of the clip.
    clip.speed = 0.5;
    CHECK(clipSourceAt(clip, 40) == 20.0);
    CHECK(clipFrameAtSource(clip, 20.0) == 40);
    CHECK(clipFrameAtSource(clip, -5.0) == -10);
    // An impact frame holds the picture but does not move the moments.
    clip.speed = 1.0;
    clip.impact = defaultImpact(40, 60.0);
    CHECK(clipSourceAt(clip, 44) == 44.0);
    CHECK(clipFrameAtSource(clip, 44.0) == 44);
    // Slow motion: there and back gives the same frame, for every frame of the clip and beyond both ends.
    clip.impact = {};
    clip.ramp = defaultRamp(120);
    for (std::int64_t f = -20; f <= 150; ++f) {
        INFO("frame " << f);
        CHECK(clipFrameAtSource(clip, clipSourceAt(clip, f)) == f);
    }
    for (std::int64_t f = 0; f <= 120; ++f) CHECK(clipSourceAt(clip, f) == Approx(clipSourceFrames(clip, f)));
}
