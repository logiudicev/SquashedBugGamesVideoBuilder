#include "audio/Mastering.hpp"
#include "audio/SfxSynth.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <numbers>

using namespace tbr;
using namespace tbr::audio;
using Catch::Approx;

namespace {

std::vector<float> sine(double peakDb, double seconds, double hz = 1000.0) {
    const double peak = std::pow(10.0, peakDb / 20.0);
    std::vector<float> out;
    for (int i = 0; i < static_cast<int>(seconds * 48000); ++i) {
        const auto v = static_cast<float>(peak * std::sin(2.0 * std::numbers::pi * hz * i / 48000.0));
        out.push_back(v);
        out.push_back(v);
    }
    return out;
}

float samplePeak(const std::vector<float>& samples) {
    float peak = 0;
    for (const float s : samples) peak = std::max(peak, std::fabs(s));
    return peak;
}

double energy(const std::vector<float>& samples, std::size_t fromFrame, std::size_t toFrame) {
    double sum = 0;
    for (std::size_t i = fromFrame * 2; i < std::min(toFrame * 2, samples.size()); ++i) sum += static_cast<double>(samples[i]) * samples[i];
    return sum;
}

}  // namespace

TEST_CASE("loudness is measured to the broadcast standard", "[sound]") {
    // The standard's own reference: a 1 kHz stereo sine peaking at -23 dBFS reads -23 LUFS.
    double lufs = 0, peak = 0;
    REQUIRE(measureLoudness(sine(-23.0, 5.0), lufs, peak));
    CHECK(lufs == Approx(-23.0).margin(0.1));
    CHECK(peak == Approx(-23.0).margin(0.1));
    CHECK_FALSE(measureLoudness(std::vector<float>(96000, 0.0f), lufs, peak));
    CHECK_FALSE(measureLoudness({}, lufs, peak));
}

TEST_CASE("mastering lands on the target loudness under the peak ceiling", "[sound]") {
    // Quiet material is raised.
    std::vector<float> quiet = sine(-40.0, 6.0);
    const LoudnessReport raised = master(quiet);
    REQUIRE(raised.measured);
    CHECK(raised.inputLufs == Approx(-40.0).margin(0.2));
    CHECK(raised.outputLufs == Approx(-14.0).margin(0.2));
    CHECK(raised.truePeakDb <= -1.0);
    CHECK(raised.gainDb == Approx(26.0).margin(0.3));

    // Loud material is lowered, untouched by the limiter.
    std::vector<float> loud = sine(-3.0, 6.0);
    const LoudnessReport lowered = master(loud);
    CHECK(lowered.outputLufs == Approx(-14.0).margin(0.2));
    CHECK(lowered.limitedDb == Approx(0.0).margin(0.01));

    // A quiet bed with very short, very tall spikes (too brief to count as
    // loud): raising the bed to the target would push the spikes far over
    // full scale, so the limiter must hold them. The measurement afterwards
    // proves it did.
    std::vector<float> spiky = sine(-30.0, 8.0, 220.0);
    for (std::size_t burst = 0; burst < 16; ++burst) {
        const std::size_t at = (burst * 24000 + 5000) * 2;
        for (std::size_t i = 0; i < 48 * 2; ++i) spiky[at + i] = (i / 2) % 24 < 12 ? 0.9f : -0.9f;
    }
    const LoudnessReport limited = master(spiky);
    CHECK(limited.truePeakDb <= -1.0);
    CHECK(limited.limitedDb < -1.0);
    CHECK(limited.outputLufs <= -13.8);
    CHECK(limited.outputLufs >= -17.0);  // still close to the target despite the limiting
    double lufs = 0, peak = 0;
    REQUIRE(measureLoudness(spiky, lufs, peak));
    CHECK(peak <= -1.0 + 0.05);
    CHECK(lufs == Approx(limited.outputLufs).margin(0.05));

    // Silence is left alone.
    std::vector<float> silence(96000, 0.0f);
    CHECK_FALSE(master(silence).measured);
    CHECK(samplePeak(silence) == 0.0f);
}

TEST_CASE("the limiter never lets a sample past the ceiling and leaves quiet sound alone", "[sound]") {
    std::vector<float> audio = sine(-20.0, 1.0);
    const std::vector<float> original = audio;
    CHECK(limit(audio, 0.5f) == Approx(0.0).margin(1e-6));
    CHECK(audio == original);

    for (std::size_t i = 20000; i < 20200; ++i) audio[i] = 1.5f;  // a short overload
    const double reduction = limit(audio, 0.5f);
    CHECK(reduction < -9.0);
    CHECK(samplePeak(audio) <= 0.5f + 1e-6f);
    // Well away from the overload the sound is back to what it was.
    CHECK(audio[90000] == Approx(original[90000]).margin(1e-3));
    CHECK(audio[2000] == original[2000]);
}

TEST_CASE("synthesized effects have the right shape and are repeatable", "[sound]") {
    const SfxSound whoosh = synthesize(SfxKind::Whoosh, 1), impact = synthesize(SfxKind::Impact, 1), riser = synthesize(SfxKind::Riser, 1);
    for (const SfxSound* sound : {&whoosh, &impact, &riser}) {
        REQUIRE(sound->frames() > 4800);
        CHECK(samplePeak(sound->samples) <= 0.95f);
        CHECK(samplePeak(sound->samples) > 0.4f);
        // No click at either end.
        CHECK(std::fabs(sound->samples[0]) < 0.02f);
        CHECK(std::fabs(sound->samples[sound->samples.size() - 2]) < 0.05f);
    }
    const auto n = [](const SfxSound& s) { return static_cast<std::size_t>(s.frames()); };
    // A whoosh peaks in the middle, where its anchor is.
    CHECK(whoosh.anchor == whoosh.frames() / 2);
    CHECK(energy(whoosh.samples, n(whoosh) / 3, 2 * n(whoosh) / 3) > 3.0 * energy(whoosh.samples, 0, n(whoosh) / 6));
    // An impact hits at once and dies away.
    CHECK(impact.anchor == 0);
    CHECK(energy(impact.samples, 0, n(impact) / 4) > 5.0 * energy(impact.samples, 3 * n(impact) / 4, n(impact)));
    // A riser grows to its end, where its anchor is.
    CHECK(riser.anchor == riser.frames());
    CHECK(energy(riser.samples, 3 * n(riser) / 4, n(riser)) > 8.0 * energy(riser.samples, 0, n(riser) / 4));

    CHECK(synthesize(SfxKind::Impact, 1).samples == impact.samples);
    CHECK(synthesize(SfxKind::Impact, 2).samples != impact.samples);
}

TEST_CASE("a recorded sound is trimmed, leveled and anchored for its kind", "[sound]") {
    // Half a second of silence, a burst that swells to its loudest at 0.3 s
    // and dies away by 0.5 s, then more silence.
    std::vector<float> recorded(static_cast<std::size_t>(48000) * 2 * 2, 0.0f);
    const int start = 24000, length = 24000, loudest = 14400;
    for (int i = 0; i < length; ++i) {
        const double envelope = i < loudest ? static_cast<double>(i) / loudest : 1.0 - static_cast<double>(i - loudest) / (length - loudest);
        const auto v = static_cast<float>(0.25 * envelope * std::sin(2.0 * std::numbers::pi * 440.0 * i / 48000.0));
        recorded[static_cast<std::size_t>(start + i) * 2] = v;
        recorded[static_cast<std::size_t>(start + i) * 2 + 1] = v;
    }

    const SfxSound whoosh = prepareRecorded(SfxKind::Whoosh, recorded);
    const auto frames = static_cast<std::int64_t>(whoosh.samples.size() / 2);
    // The silence is gone, give or take the quiet head and tail of the burst.
    CHECK(frames > 20000);
    CHECK(frames <= length);
    float peak = 0.0f;
    for (const float v : whoosh.samples) peak = std::max(peak, std::abs(v));
    CHECK(peak == Approx(0.8f).margin(0.01f));
    // The whoosh lands on its loudest moment, 0.3 s into the burst.
    CHECK(std::abs(whoosh.anchor - (loudest - (length - frames) / 2)) < 2400);
    CHECK(whoosh.samples.front() == 0.0f);

    CHECK(prepareRecorded(SfxKind::Impact, recorded).anchor == 0);
    const SfxSound riser = prepareRecorded(SfxKind::Riser, recorded);
    CHECK(riser.anchor == static_cast<std::int64_t>(riser.samples.size() / 2));

    // Silence is no sound at all; a very long recording is cut at ten seconds.
    CHECK(prepareRecorded(SfxKind::Impact, std::vector<float>(96000, 0.0f)).samples.empty());
    CHECK(prepareRecorded(SfxKind::Impact, std::vector<float>(static_cast<std::size_t>(48000) * 2 * 15, 0.5f)).samples.size() ==
          static_cast<std::size_t>(48000) * 2 * 10);
}
