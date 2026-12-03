#include "audio/SfxSynth.hpp"

#include "core/Random.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace tbr::audio {
namespace {

constexpr double kRate = 48000.0;
constexpr double kTwoPi = 2.0 * std::numbers::pi;

/// A resonant band-pass filter whose center can move every sample.
struct BandPass {
    double low = 0, band = 0;
    double process(double in, double frequency, double resonance) {
        const double f = 2.0 * std::sin(std::numbers::pi * std::min(frequency, kRate / 6.5) / kRate);
        low += f * band;
        const double high = in - low - resonance * band;
        band += f * high;
        return band;
    }
};

void normalize(std::vector<float>& samples, float peak) {
    float highest = 0;
    for (const float s : samples) highest = std::max(highest, std::fabs(s));
    if (highest > 1e-9f) {
        for (float& s : samples) s *= peak / highest;
    }
}

SfxSound whoosh(Random& random) {
    const double seconds = random.range(0.42, 0.55);
    const auto frames = static_cast<std::int64_t>(seconds * kRate);
    SfxSound sound;
    sound.samples.resize(static_cast<std::size_t>(frames) * 2);
    sound.anchor = frames / 2;
    BandPass left, right;
    const double top = random.range(2600.0, 3800.0);
    const bool leftToRight = random.unit() < 0.5;
    for (std::int64_t i = 0; i < frames; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(frames);
        // Loudest and brightest in the middle, like something passing by.
        const double swell = std::pow(std::sin(std::numbers::pi * t), 2.2);
        const double frequency = 250.0 + (top - 250.0) * swell;
        const double noise = random.range(-1.0, 1.0);
        const double pan = leftToRight ? t : 1.0 - t;
        sound.samples[static_cast<std::size_t>(i) * 2] = static_cast<float>(left.process(noise, frequency, 0.6) * swell * std::cos(pan * std::numbers::pi / 2));
        sound.samples[static_cast<std::size_t>(i) * 2 + 1] = static_cast<float>(right.process(noise, frequency * 1.07, 0.6) * swell * std::sin(pan * std::numbers::pi / 2));
    }
    normalize(sound.samples, 0.7f);
    return sound;
}

SfxSound impact(Random& random) {
    const double seconds = 1.3;
    const auto frames = static_cast<std::int64_t>(seconds * kRate);
    SfxSound sound;
    sound.samples.resize(static_cast<std::size_t>(frames) * 2);
    sound.anchor = 0;
    const double startHz = random.range(105.0, 135.0), endHz = random.range(32.0, 40.0);
    double phase = 0, crackLeft = 0, crackRight = 0;
    for (std::int64_t i = 0; i < frames; ++i) {
        const double t = static_cast<double>(i) / kRate;
        // A sub-bass thump that falls in pitch, under a short burst of noise.
        const double frequency = endHz + (startHz - endHz) * std::exp(-t * 14.0);
        phase += kTwoPi * frequency / kRate;
        const double thump = std::sin(phase) * std::exp(-t * 3.6);
        crackLeft += 0.25 * (random.range(-1.0, 1.0) - crackLeft);
        crackRight += 0.25 * (random.range(-1.0, 1.0) - crackRight);
        const double crack = std::exp(-t * 28.0);
        const double fadeIn = std::min(1.0, t * 2000.0);  // half a millisecond: no click
        const double fadeOut = std::min(1.0, (seconds - t) * 20.0);
        sound.samples[static_cast<std::size_t>(i) * 2] = static_cast<float>(std::tanh(1.6 * (thump + 0.7 * crackLeft * crack)) * fadeIn * fadeOut);
        sound.samples[static_cast<std::size_t>(i) * 2 + 1] = static_cast<float>(std::tanh(1.6 * (thump + 0.7 * crackRight * crack)) * fadeIn * fadeOut);
    }
    normalize(sound.samples, 0.9f);
    return sound;
}

SfxSound riser(Random& random) {
    const double seconds = random.range(1.9, 2.3);
    const auto frames = static_cast<std::int64_t>(seconds * kRate);
    SfxSound sound;
    sound.samples.resize(static_cast<std::size_t>(frames) * 2);
    sound.anchor = frames;
    BandPass left, right;
    double phase = 0;
    const double toneStart = random.range(180.0, 240.0);
    for (std::int64_t i = 0; i < frames; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(frames);
        // Noise and a tone that climb together and swell until they stop dead.
        const double swell = std::pow(t, 2.4);
        const double frequency = 220.0 * std::pow(28.0, t);
        phase += kTwoPi * toneStart * std::pow(8.0, t) / kRate;
        const double tone = 0.25 * std::sin(phase);
        const double noise = random.range(-1.0, 1.0);
        const double end = std::min(1.0, static_cast<double>(frames - i) / 240.0);  // 5 ms release
        sound.samples[static_cast<std::size_t>(i) * 2] = static_cast<float>((left.process(noise, frequency, 0.45) + tone) * swell * end);
        sound.samples[static_cast<std::size_t>(i) * 2 + 1] = static_cast<float>((right.process(noise, frequency * 1.04, 0.45) + tone) * swell * end);
    }
    normalize(sound.samples, 0.6f);
    return sound;
}

}  // namespace

SfxSound synthesize(SfxKind kind, std::uint64_t variation) {
    Random random(variation * 0x9E3779B97F4A7C15ull + static_cast<std::uint64_t>(kind) + 1);
    switch (kind) {
        case SfxKind::Whoosh: return whoosh(random);
        case SfxKind::Riser: return riser(random);
        case SfxKind::Impact:
        default: return impact(random);
    }
}

SfxSound prepareRecorded(SfxKind kind, std::vector<float> samples) {
    SfxSound sound;
    const auto frames = static_cast<std::int64_t>(samples.size() / 2);
    const auto level = [&](std::int64_t frame) {
        return std::max(std::abs(samples[static_cast<std::size_t>(frame) * 2]), std::abs(samples[static_cast<std::size_t>(frame) * 2 + 1]));
    };
    float peak = 0.0f;
    for (std::int64_t i = 0; i < frames; ++i) peak = std::max(peak, level(i));
    if (peak < 1e-4f) return sound;

    // Cut silence: anything more than 50 dB under the peak.
    const float floor = peak * 0.003f;
    std::int64_t first = 0, last = frames - 1;
    while (first < last && level(first) < floor) ++first;
    while (last > first && level(last) < floor) --last;
    const std::int64_t maxFrames = 48000 * 10;
    const std::int64_t count = std::min(last - first + 1, maxFrames);

    // The built-in effects peak at about 0.8 of full scale.
    const float gain = 0.8f / peak;
    sound.samples.resize(static_cast<std::size_t>(count) * 2);
    for (std::int64_t i = 0; i < count; ++i) {
        // A few milliseconds of fade at both ends, so a hard cut cannot click.
        const std::int64_t edge = std::min(i, count - 1 - i);
        const float fade = std::min(1.0f, static_cast<float>(edge) / 96.0f);
        for (std::size_t c = 0; c < 2; ++c) {
            sound.samples[static_cast<std::size_t>(i) * 2 + c] = samples[static_cast<std::size_t>(first + i) * 2 + c] * gain * fade;
        }
    }
    switch (kind) {
        case SfxKind::Impact: sound.anchor = 0; break;
        case SfxKind::Riser: sound.anchor = count; break;
        case SfxKind::Whoosh: {
            std::int64_t loudest = 0;
            float best = 0.0f;
            for (std::int64_t i = 0; i < count; ++i) {
                if (level(first + i) > best) best = level(first + i), loudest = i;
            }
            sound.anchor = loudest;
            break;
        }
    }
    return sound;
}

const char* sfxFilePrefix(SfxKind kind) {
    switch (kind) {
        case SfxKind::Whoosh: return "whoosh";
        case SfxKind::Impact: return "impact";
        case SfxKind::Riser: return "riser";
    }
    return "";
}

}  // namespace tbr::audio
