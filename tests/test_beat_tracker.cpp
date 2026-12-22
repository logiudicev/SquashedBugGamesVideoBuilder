#include "analysis/BeatTracker.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <numbers>
#include <vector>

using namespace tbr;
using namespace tbr::analysis;
using Catch::Approx;

namespace {

/// A drum pattern at an exact tempo: a low thump on beat one of each bar,
/// lighter ticks on the other beats, hi-hat noise on the off-beats, under a
/// steady tone. `offset` is the time of the first beat.
std::vector<float> drumTrack(double bpm, double seconds, double offset, double quietUntil = 0.0) {
    const int rate = 48000;
    std::vector<float> out(static_cast<std::size_t>(seconds * rate), 0.0f);
    const double beat = 60.0 / bpm;
    std::uint32_t noise = 1;
    for (int n = 0;; ++n) {
        const double time = offset + n * beat * 0.5;  // eighth notes
        const auto start = static_cast<std::size_t>(time * rate);
        if (start >= out.size()) break;
        const bool onBeat = n % 2 == 0, downbeat = n % 8 == 0;
        const double gain = time < quietUntil ? 0.15 : 1.0;
        const int length = rate / 12;
        for (int i = 0; i < length && start + static_cast<std::size_t>(i) < out.size(); ++i) {
            const double t = static_cast<double>(i) / rate;
            const double decay = std::exp(-t * (downbeat ? 25.0 : 60.0));
            double sample;
            if (downbeat) {
                sample = 0.9 * std::sin(2.0 * std::numbers::pi * 60.0 * t);  // kick
            } else if (onBeat) {
                sample = 0.35 * std::sin(2.0 * std::numbers::pi * 220.0 * t);  // snare-ish
            } else {
                noise = noise * 1664525u + 1013904223u;
                sample = 0.12 * (static_cast<double>(noise >> 8) / 8388608.0 - 1.0);  // hat
            }
            out[start + static_cast<std::size_t>(i)] += static_cast<float>(sample * decay * gain);
        }
    }
    for (std::size_t i = 0; i < out.size(); ++i) {
        out[i] += static_cast<float>(0.03 * std::sin(2.0 * std::numbers::pi * 110.0 * static_cast<double>(i) / rate));
    }
    return out;
}

/// Largest distance from any tracked beat (ignoring the first and last few,
/// where the tracker has less to go on) to the nearest true beat.
double worstError(const BeatGrid& grid, double bpm, double offset) {
    const double beat = 60.0 / bpm;
    double worst = 0;
    for (std::size_t i = 4; i + 4 < grid.beats.size(); ++i) {
        const double position = (grid.beats[i].seconds() - offset) / beat;
        worst = std::max(worst, std::fabs(position - std::round(position)) * beat);
    }
    return worst;
}

}  // namespace

TEST_CASE("tempo and beats are found on steady music at several tempos", "[beat]") {
    for (const double bpm : {90.0, 120.0, 128.0, 140.0, 160.0}) {
        const double offset = 0.137;
        const std::vector<float> audio = drumTrack(bpm, 30.0, offset);
        const BeatGrid grid = trackBeats(audio);
        INFO("true tempo " << bpm << ", found " << grid.bpm << ", confidence " << grid.confidence);
        REQUIRE(grid.beats.size() > 20);
        CHECK(grid.bpm == Approx(bpm).epsilon(0.01));
        // Within 15 ms: under one frame at 60 fps.
        CHECK(worstError(grid, bpm, offset) < 0.015);
        CHECK(grid.confidence > 0.3);
        // Nearly every true beat is found, with none added in between.
        const double expected = (30.0 - offset) * bpm / 60.0;
        CHECK(std::fabs(static_cast<double>(grid.beats.size()) - expected) <= 3.0);
        for (std::size_t i = 1; i < grid.beats.size(); ++i) REQUIRE(grid.beats[i] > grid.beats[i - 1]);
    }
}

TEST_CASE("very fast music may be counted in half time, but still on the beat", "[beat]") {
    // 174 BPM can honestly be felt as 87. Either answer is acceptable (the
    // interface offers "double" and "half"); landing between beats is not.
    const double offset = 0.137;
    const BeatGrid grid = trackBeats(drumTrack(174.0, 30.0, offset));
    INFO("found " << grid.bpm);
    REQUIRE(grid.beats.size() > 20);
    const bool full = std::fabs(grid.bpm - 174.0) < 1.8, half = std::fabs(grid.bpm - 87.0) < 0.9;
    CHECK((full || half));
    CHECK(worstError(grid, 174.0, offset) < 0.015);
}

TEST_CASE("the downbeat is the beat with the kick drum", "[beat]") {
    const double bpm = 120.0, offset = 0.25;
    const BeatGrid grid = trackBeats(drumTrack(bpm, 30.0, offset));
    REQUIRE(grid.beats.size() > 20);
    // Downbeats fall every two seconds starting at the offset.
    for (std::size_t i = 4; i + 4 < grid.beats.size(); ++i) {
        const double bars = (grid.beats[i].seconds() - offset) / 2.0;
        const bool onBar = std::fabs(bars - std::round(bars)) < 0.02;
        INFO("beat " << i << " at " << grid.beats[i].seconds());
        CHECK(grid.isDownbeat(i) == onBar);
    }
}

TEST_CASE("energy follows the music from a quiet intro to a loud section", "[beat]") {
    const BeatGrid grid = trackBeats(drumTrack(120.0, 40.0, 0.1, /*quietUntil=*/16.0));
    REQUIRE(grid.energy.size() == grid.beats.size());
    double quiet = 0, loud = 0;
    int quietCount = 0, loudCount = 0;
    for (std::size_t i = 0; i < grid.beats.size(); ++i) {
        REQUIRE(grid.energy[i] >= 0.0f);
        REQUIRE(grid.energy[i] <= 1.0f);
        const double t = grid.beats[i].seconds();
        if (t > 2 && t < 14) { quiet += grid.energy[i]; ++quietCount; }
        if (t > 18 && t < 38) { loud += grid.energy[i]; ++loudCount; }
    }
    REQUIRE(quietCount > 0);
    REQUIRE(loudCount > 0);
    CHECK(quiet / quietCount < 0.3);
    CHECK(loud / loudCount > 0.6);
}

TEST_CASE("a supplied tempo is used as given", "[beat]") {
    // Told 87 BPM for an 87 BPM track that detection would fold to 174.
    BeatOptions options;
    options.forcedBpm = 87.0;
    const BeatGrid grid = trackBeats(drumTrack(87.0, 30.0, 0.2), options);
    CHECK(grid.bpm == Approx(87.0).epsilon(0.01));
    CHECK(worstError(grid, 87.0, 0.2) < 0.015);
}

TEST_CASE("silence and very short input give an empty grid, not a crash", "[beat]") {
    CHECK(trackBeats(std::vector<float>(48000 * 10, 0.0f)).beats.empty());
    CHECK(trackBeats(std::vector<float>(100, 0.5f)).beats.empty());
    CHECK(trackBeats({}).beats.empty());
    CHECK(onsetEnvelope(std::vector<float>(1000, 0.0f)).empty());
}

TEST_CASE("a regular grid is exact and never drifts", "[beat]") {
    const BeatGrid grid = regularGrid(128.0, Time::fromSecondsRounded(1.0), Time::fromSeconds(600));
    REQUIRE(grid.beats.size() == 1280);
    // The first downbeat is at 1.0 s; two beats (0.46875 s each) fit before it.
    CHECK(grid.firstDownbeat == 2);
    CHECK(grid.beats[2] == Time::fromSecondsRounded(1.0));
    CHECK(grid.beats[0].seconds() == Approx(0.0625));
    // Ten minutes in, the beat is where arithmetic says, to the tick.
    CHECK(grid.beats[1279] == Time::fromSecondsRounded(1.0) + Time::fromSecondsRounded(1277 * 60.0 / 128.0));
    CHECK(grid.isDownbeat(2));
    CHECK(grid.isDownbeat(6));
    CHECK_FALSE(grid.isDownbeat(3));
    CHECK(regularGrid(0.0, Time{}, Time::fromSeconds(10)).beats.empty());
}

TEST_CASE("tapping gives the tempo, even with one clumsy tap", "[beat]") {
    // 140 BPM: a tap every 0.4286 s. The fifth tap is 80 ms late.
    std::vector<double> taps;
    for (int i = 0; i < 9; ++i) taps.push_back(10.0 + i * 60.0 / 140.0 + (i == 4 ? 0.08 : 0.0));
    CHECK(tempoFromTaps(taps) == Approx(140.0).epsilon(0.005));
    // Too few taps, or nonsense, is no answer.
    CHECK(tempoFromTaps({1.0, 1.5, 2.0}) == 0.0);
    CHECK(tempoFromTaps({1.0, 1.01, 1.02, 1.03, 1.04}) == 0.0);
    CHECK(tempoFromTaps({1.0, 11.0, 21.0, 31.0}) == 0.0);
    CHECK(tempoFromTaps({}) == 0.0);
}

TEST_CASE("the bar lines can be moved without moving the beats", "[beat]") {
    BeatGrid grid = regularGrid(120.0, Time::fromSecondsRounded(0.0), Time::fromSeconds(20));
    const auto beats = grid.beats;
    REQUIRE(grid.isDownbeat(0));
    shiftDownbeat(grid, 1);
    CHECK(grid.beats == beats);
    CHECK_FALSE(grid.isDownbeat(0));
    CHECK(grid.isDownbeat(1));
    CHECK(grid.isDownbeat(5));
    shiftDownbeat(grid, 3);
    CHECK(grid.isDownbeat(0));
}

namespace {

/// A regular 120 BPM grid whose bars have the given levels, in runs of {bars, level}.
analysis::BeatGrid gridOfParts(std::initializer_list<std::pair<int, float>> runs) {
    int bars = 0;
    for (const auto& run : runs) bars += run.first;
    analysis::BeatGrid grid = analysis::regularGrid(120.0, Time{}, Time::fromSecondsRounded(bars * 2.0));
    std::size_t beat = 0;
    for (const auto& [count, level] : runs) {
        for (int i = 0; i < count * 4 && beat < grid.energy.size(); ++i) grid.energy[beat++] = level;
    }
    return grid;
}

}  // namespace

TEST_CASE("the parts of the music are found: quiet, the build, and each drop on its bar line", "[beat][parts]") {
    using analysis::MusicPart;
    // A quiet introduction, a verse, the first drop, a breakdown, the second drop.
    analysis::BeatGrid grid = gridOfParts({{8, 0.1f}, {8, 0.5f}, {16, 1.0f}, {8, 0.2f}, {16, 0.95f}});
    analysis::findParts(grid);
    REQUIRE(grid.parts.size() == grid.beats.size());
    CHECK(grid.drops() == std::vector<std::size_t>{16 * 4, 40 * 4});
    CHECK(grid.parts[0] == MusicPart::Quiet);
    CHECK(grid.parts[10 * 4] == MusicPart::Steady);
    // The four bars before each drop build to it, whatever they were.
    CHECK(grid.parts[12 * 4] == MusicPart::Build);
    CHECK(grid.parts[16 * 4 - 1] == MusicPart::Build);
    CHECK(grid.parts[16 * 4] == MusicPart::Drop);
    CHECK(grid.parts[31 * 4 + 3] == MusicPart::Drop);
    CHECK(grid.parts[33 * 4] == MusicPart::Quiet);
    CHECK(grid.parts[39 * 4] == MusicPart::Build);
    CHECK(grid.parts.back() == MusicPart::Drop);
}

TEST_CASE("music at one level has no drop, and neither has a slow swell", "[beat][parts]") {
    analysis::BeatGrid flat = gridOfParts({{40, 0.8f}});
    analysis::findParts(flat);
    CHECK(flat.drops().empty());
    CHECK(std::all_of(flat.parts.begin(), flat.parts.end(), [](analysis::MusicPart p) { return p == analysis::MusicPart::Steady; }));

    // Rising a little every bar: no bar line where it kicks in.
    analysis::BeatGrid swell = analysis::regularGrid(120.0, Time{}, Time::fromSecondsRounded(80.0));
    for (std::size_t i = 0; i < swell.energy.size(); ++i) swell.energy[i] = static_cast<float>(i) / static_cast<float>(swell.energy.size());
    analysis::findParts(swell);
    CHECK(swell.drops().empty());

    // Too short to have parts, and a grid with no energy: nothing found, no crash.
    analysis::BeatGrid brief = gridOfParts({{2, 0.1f}, {3, 1.0f}});
    analysis::findParts(brief);
    CHECK(brief.drops().empty());
    analysis::BeatGrid bare;
    analysis::findParts(bare);
    CHECK(bare.parts.empty());
}

TEST_CASE("moving the bar lines moves the parts with them", "[beat][parts]") {
    analysis::BeatGrid grid = gridOfParts({{8, 0.2f}, {16, 1.0f}});
    analysis::findParts(grid);
    REQUIRE(grid.drops() == std::vector<std::size_t>{32});
    analysis::shiftDownbeat(grid, 1);
    // The level steps at beat 32; the nearest bar line is now beat 33.
    REQUIRE(grid.drops().size() == 1);
    CHECK(grid.drops().front() % 4 == 1);
    CHECK(std::llabs(static_cast<long long>(grid.drops().front()) - 32) <= 3);
}
