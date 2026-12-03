#include "core/FrameConform.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <vector>

using namespace tbr;

namespace {

/// Runs the selector the way ConformedVideo does and returns, for each output
/// frame, the index of the source frame shown.
std::vector<int> conform(const std::vector<Time>& source, Rate out, int outputFrames) {
    std::vector<int> shown;
    NearestFrameSelector selector;
    std::size_t next = 0;
    int current = -1;
    for (int i = 0; i < outputFrames; ++i) {
        const Time target = out.timeOf(i);
        while (next < source.size() && selector.wantsNext(target, source[next])) {
            selector.push(source[next]);
            current = static_cast<int>(next++);
        }
        shown.push_back(current);
    }
    return shown;
}

/// The definition, written the slow obvious way: nearest in time, earliest on a tie.
int nearest(const std::vector<Time>& source, Time target) {
    int best = 0;
    for (int i = 1; i < static_cast<int>(source.size()); ++i) {
        const Ticks d = std::llabs(source[i].ticks() - target.ticks());
        const Ticks b = std::llabs(source[best].ticks() - target.ticks());
        if (d < b) best = i;
    }
    return best;
}

std::vector<Time> regular(Rate rate, int count) {
    std::vector<Time> out;
    for (int i = 0; i < count; ++i) out.push_back(rate.timeOf(i));
    return out;
}

}  // namespace

TEST_CASE("matching rates pass every frame through once", "[conform]") {
    const auto shown = conform(regular(rates::fps60, 120), rates::fps60, 120);
    for (int i = 0; i < 120; ++i) REQUIRE(shown[i] == i);
}

TEST_CASE("30 fps on a 60 fps timeline shows each frame exactly twice", "[conform]") {
    const auto shown = conform(regular(rates::fps30, 60), rates::fps60, 120);
    for (int i = 0; i < 120; ++i) REQUIRE(shown[i] == i / 2);
}

TEST_CASE("60 fps on a 30 fps timeline shows every other frame", "[conform]") {
    const auto shown = conform(regular(rates::fps60, 120), rates::fps30, 60);
    for (int i = 0; i < 60; ++i) REQUIRE(shown[i] == i * 2);
}

TEST_CASE("59.94 fps on a 60 fps timeline never skips and repeats one frame in 1000", "[conform]") {
    // 60 fps asks for 1001 pictures in the time 59.94 fps supplies 1000, so
    // exactly one source frame is shown twice in that span and none is lost.
    const auto shown = conform(regular(rates::fps59_94, 1001), rates::fps60, 1001);
    int repeats = 0;
    for (int i = 1; i < 1001; ++i) {
        const int step = shown[i] - shown[i - 1];
        REQUIRE((step == 0 || step == 1));
        repeats += step == 0;
    }
    CHECK(repeats == 1);
}

TEST_CASE("jittered capture timestamps do not cause drops or repeats", "[conform]") {
    // A 60 fps capture whose timestamps wobble by up to 4 ms, as OBS and
    // ShadowPlay recordings do. Every frame must still appear exactly once.
    std::vector<Time> source;
    std::uint32_t state = 12345;
    for (int i = 0; i < 600; ++i) {
        state = state * 1664525u + 1013904223u;
        const double jitterMs = (static_cast<double>(state >> 8) / 16777216.0 - 0.5) * 8.0;
        source.push_back(rates::fps60.timeOf(i) + Time::fromSecondsRounded(jitterMs / 1000.0));
    }
    const auto shown = conform(source, rates::fps60, 600);
    for (int i = 0; i < 600; ++i) REQUIRE(shown[i] == i);
}

TEST_CASE("irregular timestamps follow the nearest-frame definition", "[conform]") {
    std::vector<Time> source;
    std::uint32_t state = 99;
    Time t{};
    for (int i = 0; i < 300; ++i) {
        source.push_back(t);
        state = state * 1664525u + 1013904223u;
        t += Time::fromSecondsRounded(0.004 + static_cast<double>(state >> 8) / 16777216.0 * 0.05);
    }
    const int frames = static_cast<int>(rates::fps60.indexAt(source.back()));
    const auto shown = conform(source, rates::fps60, frames);
    for (int i = 0; i < frames; ++i) REQUIRE(shown[i] == nearest(source, rates::fps60.timeOf(i)));
}

TEST_CASE("the last frame is held after the source ends", "[conform]") {
    const auto shown = conform(regular(rates::fps60, 10), rates::fps60, 20);
    for (int i = 10; i < 20; ++i) REQUIRE(shown[i] == 9);
}
