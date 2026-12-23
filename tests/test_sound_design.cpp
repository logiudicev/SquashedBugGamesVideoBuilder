#include "audio/Mastering.hpp"
#include "audio/SfxSynth.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <span>
#include <algorithm>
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

TEST_CASE("a long sound measured piece by piece reads the same as measured whole", "[sound]") {
    // Quiet, loud, silence, loud: what a song's level is taken from (the mix depends on it to the tenth of a decibel).
    std::vector<float> song = sine(-30.0, 6.0);
    const std::vector<float> loud = sine(-12.0, 9.0), gap(static_cast<std::size_t>(48000) * 2 * 3, 0.0f);
    song.insert(song.end(), loud.begin(), loud.end());
    song.insert(song.end(), gap.begin(), gap.end());
    song.insert(song.end(), loud.begin(), loud.end());
    double whole = 0, peak = 0;
    REQUIRE(measureLoudness(song, whole, peak));
    // In pieces of odd sizes, as a file is read.
    LoudnessMeter meter;
    for (std::size_t at = 0, n = 0; at < song.size(); ++n) {
        const std::size_t frames = std::min<std::size_t>((song.size() - at) / 2, 4801 + 977 * (n % 7));
        meter.add(std::span<const float>(song.data() + at, frames * 2));
        at += frames * 2;
    }
    double pieces = 0;
    REQUIRE(meter.loudness(pieces));
    CHECK(pieces == Approx(whole).margin(0.0001));
    // Silence, and nothing at all, have no loudness.
    LoudnessMeter silent;
    silent.add(gap);
    CHECK_FALSE(silent.loudness(pieces));
    LoudnessMeter empty;
    CHECK_FALSE(empty.loudness(pieces));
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
    // A riser's climax goes on the cut, and what rings after it is kept: not the end of its tail.
    const SfxSound riser = prepareRecorded(SfxKind::Riser, recorded);
    const auto riserFrames = static_cast<std::int64_t>(riser.samples.size() / 2);
    CHECK(std::abs(riser.anchor - (loudest + 1200 - (length - riserFrames) / 2)) < 2400);
    CHECK(riser.anchor < riserFrames - 4000);

    // Silence is no sound at all; a very long recording is cut at ten seconds.
    CHECK(prepareRecorded(SfxKind::Impact, std::vector<float>(96000, 0.0f)).samples.empty());
    CHECK(prepareRecorded(SfxKind::Impact, std::vector<float>(static_cast<std::size_t>(48000) * 2 * 15, 0.5f)).samples.size() ==
          static_cast<std::size_t>(48000) * 2 * 10);
}

namespace {

struct Stereo {
    double correlation = 0;  ///< 1: the same in both speakers. 0: unrelated.
    double sideToMid = 0;    ///< Power only one speaker has, over what both share.
    double monoKept = 0;     ///< Power left when the two are added, over their mean power.
};

Stereo stereoOf(const std::vector<float>& s, std::size_t from = 0, std::size_t to = SIZE_MAX) {
    double ll = 0, rr = 0, lr = 0;
    to = std::min(to, s.size() / 2);
    for (std::size_t i = from; i < to; ++i) {
        const double l = s[i * 2], r = s[i * 2 + 1];
        ll += l * l, rr += r * r, lr += l * r;
    }
    Stereo out;
    out.correlation = lr / std::sqrt(ll * rr + 1e-18);
    const double mid = (ll + rr + 2 * lr) / 4, side = (ll + rr - 2 * lr) / 4;
    out.sideToMid = side / (mid + 1e-18);
    out.monoKept = mid / ((ll + rr) / 2 + 1e-18);
    return out;
}

/// Right speaker's share of the power between two frames, 0 to 1.
double rightShare(const std::vector<float>& s, std::size_t from, std::size_t to) {
    double l = 0, r = 0;
    for (std::size_t i = from; i < to; ++i) l += static_cast<double>(s[i * 2]) * s[i * 2], r += static_cast<double>(s[i * 2 + 1]) * s[i * 2 + 1];
    return r / (l + r + 1e-18);
}

/// Power of `s` below (or above) `hertz`, by a simple one-pole split.
double bandPower(const std::vector<float>& s, double hertz, bool above, std::size_t toFrame = SIZE_MAX) {
    double state[2] = {}, sum = 0;
    const double k = 1.0 - std::exp(-2.0 * std::numbers::pi * hertz / 48000.0);
    for (std::size_t i = 0; i < std::min(s.size(), toFrame * 2); ++i) {
        double& low = state[i % 2];
        low += k * (s[i] - low);
        const double v = above ? s[i] - low : low;
        sum += v * v;
    }
    return sum;
}

}  // namespace

TEST_CASE("a whoosh travels the way it is told, and opens outward for a zoom", "[sound][stereo]") {
    const SfxSound right = synthesize(SfxKind::Whoosh, 3, SfxMotion::LeftToRight), left = synthesize(SfxKind::Whoosh, 3, SfxMotion::RightToLeft);
    const std::size_t n = right.samples.size() / 2;
    CHECK(rightShare(right.samples, 0, n / 3) < 0.25);       // it starts on the left
    CHECK(rightShare(right.samples, 2 * n / 3, n) > 0.75);   // and ends on the right
    CHECK(rightShare(left.samples, 0, n / 3) > 0.75);
    CHECK(rightShare(left.samples, 2 * n / 3, n) < 0.25);
    // A zoom opens from the middle: balanced throughout, narrow at first and wide at the end.
    const SfxSound zoom = synthesize(SfxKind::Whoosh, 3, SfxMotion::Outward);
    CHECK(rightShare(zoom.samples, 0, n) == Approx(0.5).margin(0.08));
    CHECK(stereoOf(zoom.samples, 0, n / 3).sideToMid < 0.1);
    CHECK(stereoOf(zoom.samples, 2 * n / 3, n).sideToMid > 0.3);
    // And one that should stay in the middle does.
    CHECK(stereoOf(synthesize(SfxKind::Whoosh, 3, SfxMotion::Center).samples).correlation > 0.999);
    // Left to itself it still moves, one way or the other, the same every time.
    const SfxSound free = synthesize(SfxKind::Whoosh, 3);
    CHECK(std::abs(rightShare(free.samples, 0, n / 3) - 0.5) > 0.25);
    CHECK(synthesize(SfxKind::Whoosh, 3).samples == free.samples);
}

TEST_CASE("an impact hits in the middle and rings out wide; a riser opens up as it climbs", "[sound][stereo]") {
    for (std::uint64_t variation = 0; variation < 8; ++variation) {
        const SfxSound impact = synthesize(SfxKind::Impact, variation);
        const std::size_t n = impact.samples.size() / 2;
        INFO("variation " << variation);
        CHECK(stereoOf(impact.samples, 0, 480).correlation > 0.8);        // the hit itself: central
        // The tail is around you, in what is above the thump (which stays in the middle).
        std::vector<float> upper = impact.samples;
        double low[2] = {};
        for (std::size_t i = 0; i < upper.size(); ++i) {
            low[i % 2] += 0.0322 * (upper[i] - low[i % 2]);  // about 250 Hz
            upper[i] = static_cast<float>(upper[i] - low[i % 2]);
        }
        CHECK(stereoOf(upper, 9600, n).sideToMid > 0.15);
        CHECK(rightShare(impact.samples, 0, n) == Approx(0.5).margin(0.06));
    }
    const SfxSound riser = synthesize(SfxKind::Riser, 2);
    const std::size_t n = riser.samples.size() / 2;
    CHECK(stereoOf(riser.samples, n / 4, n / 2).sideToMid < 0.15);
    CHECK(stereoOf(riser.samples, 3 * n / 4, n).sideToMid > 0.3);
    // It stops a breath before the hit it builds to.
    float last = 0;
    for (std::size_t i = (n - 2400) * 2; i < n * 2; ++i) last = std::max(last, std::abs(riser.samples[i]));
    CHECK(last < 0.01f);
}

TEST_CASE("every effect survives one speaker, and keeps its bass in the middle", "[sound][stereo]") {
    for (const SfxKind kind : {SfxKind::Whoosh, SfxKind::Impact, SfxKind::Riser}) {
        for (const SfxMotion motion : {SfxMotion::Auto, SfxMotion::LeftToRight, SfxMotion::RightToLeft, SfxMotion::Outward, SfxMotion::Center}) {
            for (std::uint64_t variation = 0; variation < 4; ++variation) {
                const SfxSound sound = synthesize(kind, variation, motion);
                INFO(static_cast<int>(kind) << " motion " << static_cast<int>(motion) << " variation " << variation);
                // Added together, as a phone plays it, at least half the power is still there.
                CHECK(stereoOf(sound.samples).monoKept > 0.5);
                // Below 150 Hz the speakers agree.
                // Below about 80 Hz the speakers agree, wherever there is bass to speak of.
                std::vector<float> low = sound.samples;
                double state[4][2] = {};
                for (std::size_t i = 0; i < low.size(); ++i) {
                    double v = low[i];
                    for (auto& stage : state) {
                        stage[i % 2] += 0.0104 * (v - stage[i % 2]);
                        v = stage[i % 2];
                    }
                    low[i] = static_cast<float>(v);
                }
                double bass = 0, all = 0;
                for (std::size_t i = 0; i < low.size(); ++i) bass += static_cast<double>(low[i]) * low[i], all += static_cast<double>(sound.samples[i]) * sound.samples[i];
                if (bass > 0.02 * all) CHECK(stereoOf(low).correlation > 0.95);
                float peak = 0;
                for (const float v : sound.samples) peak = std::max(peak, std::abs(v));
                CHECK(peak <= 0.95f);
            }
        }
    }
}

TEST_CASE("impacts are heard on small speakers, and are not all one sound", "[sound]") {
    for (std::uint64_t variation = 0; variation < 4; ++variation) {
        const SfxSound impact = synthesize(SfxKind::Impact, variation);
        INFO("variation " << variation);
        // In the first 150 ms, a good part of it is above 250 Hz, where a phone can play it.
        const double high = bandPower(impact.samples, 250.0, true, 7200), all = bandPower(impact.samples, 250.0, true, 7200) + bandPower(impact.samples, 250.0, false, 7200);
        CHECK(high / all > (variation == 0 ? 0.08 : 0.2));
        // And the deep thump is still there.
        CHECK(bandPower(impact.samples, 120.0, false) / (bandPower(impact.samples, 120.0, false) + bandPower(impact.samples, 120.0, true)) > 0.15);
    }
    // The four kinds differ in where their sound is.
    std::vector<double> brightness;
    for (std::uint64_t variation = 0; variation < 4; ++variation) {
        const SfxSound impact = synthesize(SfxKind::Impact, variation);
        brightness.push_back(bandPower(impact.samples, 1500.0, true) / bandPower(impact.samples, 1500.0, false));
    }
    std::sort(brightness.begin(), brightness.end());
    CHECK(brightness.back() > 1.5 * brightness.front());
}

TEST_CASE("a riser is heard well before its end", "[sound]") {
    const SfxSound riser = synthesize(SfxKind::Riser, 1);
    const std::size_t n = riser.samples.size() / 2;
    const auto power = [&](std::size_t a, std::size_t b) {
        double sum = 0;
        for (std::size_t i = a * 2; i < b * 2; ++i) sum += static_cast<double>(riser.samples[i]) * riser.samples[i];
        return sum / static_cast<double>(b - a);
    };
    // Half way through it is within 14 dB of its last half second, not 30 dB under it.
    CHECK(power(n / 2 - 4800, n / 2 + 4800) > power(n - 24000, n - 3600) / 25.0);
}
