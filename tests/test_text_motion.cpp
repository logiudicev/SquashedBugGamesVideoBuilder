#include "core/TextMotion.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

using namespace tbr;
using Catch::Matchers::WithinAbs;

TEST_CASE("Letters arrive one after another and all land", "[text]") {
    // A short word: letters start 45 ms apart.
    CHECK_THAT(letterGap(5), WithinAbs(0.045, 1e-12));
    CHECK_THAT(lettersLength(5), WithinAbs(0.045 * 4 + 0.30, 1e-12));
    CHECK(letterProgress(0, 5, 0.0) == 0.0);
    CHECK(letterProgress(1, 5, 0.045) == 0.0);  // starts exactly now
    CHECK(letterProgress(0, 5, 0.15) > letterProgress(1, 5, 0.15));
    for (std::size_t i = 0; i < 5; ++i) CHECK(letterProgress(i, 5, lettersLength(5)) == 1.0);
    // Progress never runs backward.
    double last = -1.0;
    for (double t = 0.0; t < 1.0; t += 0.01) {
        const double p = letterProgress(3, 5, t);
        CHECK(p >= last);
        last = p;
    }

    // A long line squeezes the gap so the whole arrival stays short.
    CHECK(lettersLength(200) <= kLettersSpreadLimit + kLetterSeconds + 1e-12);
    CHECK(letterGap(200) < letterGap(5));
    // One letter, or none, still finishes.
    CHECK_THAT(lettersLength(1), WithinAbs(kLetterSeconds, 1e-12));
    CHECK(letterProgress(0, 1, kLetterSeconds) == 1.0);
    CHECK(lettersLength(0) == 0.0);
    CHECK(letterProgress(0, 0, 0.0) == 1.0);
}

TEST_CASE("Text splits into whole characters, not bytes", "[text]") {
    const auto letters = splitLetters("Ok\xC3\xA9\n\xE2\x9C\x93\xF0\x9F\x8E\xAE!");  // "Oké\n✓🎮!"
    REQUIRE(letters.size() == 7);
    CHECK(letters[2] == "\xC3\xA9");
    CHECK(letters[3] == "\n");
    CHECK(letters[4] == "\xE2\x9C\x93");
    CHECK(letters[5] == "\xF0\x9F\x8E\xAE");
    CHECK(letters[6] == "!");
    // A broken sequence does not swallow the next character.
    const auto broken = splitLetters("\xC3" "A");
    REQUIRE(broken.size() == 2);
    CHECK(broken[1] == "A");
}
