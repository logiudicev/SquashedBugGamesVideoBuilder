#include "core/Time.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace tbr;

TEST_CASE("frame and sample periods are whole ticks", "[time]") {
    CHECK(rates::fps60.period().ticks() == 11'760'000);
    CHECK(rates::fps59_94.period().ticks() == 11'771'760);
    CHECK(rates::fps23_976.period().ticks() == 29'429'400);
    CHECK(rates::audio48k.period().ticks() == 14'700);
    CHECK(rates::audio44k1.period().ticks() == 16'000);
}

TEST_CASE("rates that cannot be represented exactly are rejected", "[time]") {
    CHECK_FALSE(Rate{0, 1}.valid());
    CHECK_FALSE(Rate{60, 0}.exact());
    CHECK_FALSE(Rate{1'000'000'007, 1}.exact());
    CHECK(Rate{120, 2}.reduced() == rates::fps60);
}

TEST_CASE("an hour of 59.94 fps video lines up with 48 kHz audio exactly", "[time]") {
    // One 59.94 fps frame is 800.8 samples, so picture and sound share a
    // boundary every 5 frames (4004 samples). An hour in, that still holds
    // to the tick: 215,785 frames are exactly 172,800,628 samples.
    const std::int64_t frames = 215'785;
    const Time end = rates::fps59_94.timeOf(frames);
    CHECK(end.ticks() == frames * 11'771'760);
    CHECK(rates::audio48k.indexAt(end) == 172'800'628);
    CHECK(rates::audio48k.timeOf(172'800'628) == end);
    // A single frame is not a whole number of samples, and we can tell.
    const Time oneFrame = rates::fps59_94.period();
    CHECK(rates::audio48k.snapDown(oneFrame) != oneFrame);
    CHECK(rates::audio48k.indexAt(oneFrame) == 800);
}

TEST_CASE("frame index round-trips for every frame of a ten minute timeline", "[time]") {
    for (const Rate rate : {rates::fps24, rates::fps29_97, rates::fps60, rates::fps59_94}) {
        const std::int64_t count = rate.indexAt(Time::fromSeconds(600));
        for (std::int64_t frame = 0; frame <= count; ++frame) {
            const Time start = rate.timeOf(frame);
            REQUIRE(rate.indexAt(start) == frame);
            REQUIRE(rate.indexAt(start + rate.period() - Time{1}) == frame);
        }
    }
}

TEST_CASE("snapping and negative times", "[time]") {
    const Rate fps = rates::fps60;
    const Time frame = fps.period();
    CHECK(fps.indexAt(Time{-1}) == -1);
    CHECK(fps.indexAt(-frame) == -1);
    CHECK(fps.indexAt(-frame - Time{1}) == -2);
    CHECK(fps.snapDown(frame * 3 + Time{5}) == frame * 3);
    CHECK(fps.snapNearest(frame * 3 + Time{frame.ticks() / 2 - 1}) == frame * 3);
    CHECK(fps.snapNearest(frame * 3 + Time{frame.ticks() / 2}) == frame * 4);
    CHECK(fps.snapNearest(Time{-1}) == Time{0});
    CHECK(floorDiv(-7, 2) == -4);
    CHECK(floorDiv(7, 2) == 3);
    CHECK(floorDiv(-8, 2) == -4);
}

TEST_CASE("seconds conversion", "[time]") {
    CHECK(Time::fromSeconds(2).ticks() == 2 * kTicksPerSecond);
    CHECK(Time::fromSecondsRounded(0.5).ticks() == kTicksPerSecond / 2);
    CHECK(Time::fromSecondsRounded(-0.5).ticks() == -kTicksPerSecond / 2);
    CHECK(Time::fromSeconds(3).seconds() == 3.0);
}
