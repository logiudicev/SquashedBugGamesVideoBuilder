#include "audio/AudioOutput.hpp"

#include <catch2/catch_test_macros.hpp>

#include <vector>

using tbr::audio::AudioOutput;

TEST_CASE("the preview sound queue delivers frames in order and keeps count", "[audio]") {
    AudioOutput output;  // no device: the test plays the device's part itself
    std::vector<float> in;
    for (int i = 0; i < 1000; ++i) {
        in.push_back(static_cast<float>(i));
        in.push_back(static_cast<float>(-i));
    }
    CHECK(output.push(in) == 1000);
    CHECK(output.queued() == 1000);

    std::vector<float> out(600 * 2, 99.0f);
    output.render(out.data(), 600);
    CHECK(output.played() == 600);
    CHECK(output.queued() == 400);
    CHECK(out[0] == 0.0f);
    CHECK(out[599 * 2] == 599.0f);
    CHECK(out[599 * 2 + 1] == -599.0f);

    // Asking for more than is queued gives the rest, then silence, and the
    // clock counts only what was real.
    output.render(out.data(), 600);
    CHECK(output.played() == 1000);
    CHECK(out[399 * 2] == 999.0f);
    CHECK(out[400 * 2] == 0.0f);
    CHECK(out[599 * 2 + 1] == 0.0f);

    // The queue wraps around its end without losing or reordering anything.
    for (int round = 0; round < 200; ++round) {
        REQUIRE(output.push(in) == 1000);
        std::vector<float> chunk(1000 * 2);
        output.render(chunk.data(), 1000);
        REQUIRE(chunk[0] == 0.0f);
        REQUIRE(chunk[999 * 2] == 999.0f);
    }
    CHECK(output.played() == 201000);

    // A full queue refuses the excess rather than overwriting unplayed sound.
    std::size_t accepted = 0;
    for (int i = 0; i < 100; ++i) accepted += output.push(in);
    CHECK(accepted == 47999);
    output.clear();
    CHECK(output.queued() == 0);
    CHECK(output.played() == 0);

    output.setVolume(0.5f);
    CHECK(output.push(std::vector<float>{0.8f, -0.4f}) == 1);
    output.render(out.data(), 1);
    CHECK(out[0] == 0.4f);
    CHECK(out[1] == -0.2f);
}

TEST_CASE("running dry while playing counts as a gap; stopping on purpose does not", "[audio]") {
    tbr::audio::AudioOutput output;  // not started: the test plays the device's part
    std::vector<float> sound(960 * 2, 0.25f), out(480 * 2);
    REQUIRE(output.push(sound) == 960);
    output.render(out.data(), 480);
    output.render(out.data(), 480);
    CHECK(output.underruns() == 0);
    output.render(out.data(), 480);  // nothing left: the listener hears a gap
    CHECK(output.underruns() == 1);
    output.render(out.data(), 480);  // still dry: the same gap, not a new one
    CHECK(output.underruns() == 1);

    REQUIRE(output.push(sound) == 960);
    output.render(out.data(), 480);
    output.clear();                  // paused
    output.render(out.data(), 480);
    CHECK(output.underruns() == 1);
}
