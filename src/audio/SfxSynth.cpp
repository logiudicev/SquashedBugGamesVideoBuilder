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

/// A one-pole low-pass, for rolling off a top end or splitting off the bass.
struct LowPass {
    double state = 0;
    double process(double in, double frequency) {
        state += (1.0 - std::exp(-kTwoPi * frequency / kRate)) * (in - state);
        return state;
    }
};

/// Makes whatever is below about 150 Hz the same in both speakers. Bass that
/// differs between them cancels on one speaker and wastes room on two.
void centerTheBass(std::vector<float>& samples) {
    LowPass first, second;
    for (std::size_t i = 0; i + 1 < samples.size(); i += 2) {
        const double side = 0.5 * (static_cast<double>(samples[i]) - samples[i + 1]);
        const double bass = second.process(first.process(side, 190.0), 190.0);
        samples[i] = static_cast<float>(samples[i] - bass);
        samples[i + 1] = static_cast<float>(samples[i + 1] + bass);
    }
}

/// Where a sound that travels is at `t` (0 to 1) of its length: 0 hard
/// left, 1 hard right. Slow at the ends, quickest as it passes the middle.
double travel(double t, bool leftToRight) {
    const double eased = t * t * (3.0 - 2.0 * t);
    return leftToRight ? eased : 1.0 - eased;
}

SfxSound whoosh(Random& random, SfxMotion motion) {
    const double seconds = random.range(0.42, 0.55);
    const auto frames = static_cast<std::int64_t>(seconds * kRate);
    SfxSound sound;
    sound.samples.resize(static_cast<std::size_t>(frames) * 2);
    sound.anchor = frames / 2;
    BandPass air, airSide, body, bodySide;
    LowPass topLeft, topRight;
    const double top = random.range(2600.0, 3800.0);
    const bool leftToRight = motion == SfxMotion::Auto ? random.unit() < 0.5 : motion == SfxMotion::LeftToRight;
    const bool across = motion != SfxMotion::Outward && motion != SfxMotion::Center;
    for (std::int64_t i = 0; i < frames; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(frames);
        // Loudest and brightest in the middle, like something passing by.
        const double swell = std::pow(std::sin(std::numbers::pi * t), 2.2);
        const double frequency = 250.0 + (top - 250.0) * swell;
        // Air on top, and a body under it so it is more than a hiss. Each has
        // a second, unrelated copy: what the two speakers do not share.
        const double same = air.process(random.range(-1.0, 1.0), frequency, 0.6) + 0.65 * body.process(random.range(-1.0, 1.0), 140.0 + 320.0 * swell, 0.8);
        const double other = airSide.process(random.range(-1.0, 1.0), frequency * 1.07, 0.6) + 0.65 * bodySide.process(random.range(-1.0, 1.0), 150.0 + 330.0 * swell, 0.8);
        double left, right;
        if (across) {
            // It crosses from one speaker to the other, with a little of itself left behind for width.
            const double pan = travel(t, leftToRight);
            left = same * std::cos(pan * std::numbers::pi / 2) + 0.35 * other * (1.0 - pan);
            right = same * std::sin(pan * std::numbers::pi / 2) - 0.35 * other * pan;
        } else {
            // It opens from the middle to both sides (a zoom), or stays put.
            const double wide = motion == SfxMotion::Outward ? t * t : 0.0;
            left = same * 0.707 + other * 0.8 * wide;
            right = same * 0.707 - other * 0.8 * wide;
        }
        sound.samples[static_cast<std::size_t>(i) * 2] = static_cast<float>(topLeft.process(left, 6500.0) * swell);
        sound.samples[static_cast<std::size_t>(i) * 2 + 1] = static_cast<float>(topRight.process(right, 6500.0) * swell);
    }
    centerTheBass(sound.samples);
    normalize(sound.samples, 0.7f);
    return sound;
}

SfxSound impact(Random& random, std::uint64_t variation, SfxMotion motion) {
    const double seconds = 1.3;
    const auto frames = static_cast<std::int64_t>(seconds * kRate);
    SfxSound sound;
    sound.samples.resize(static_cast<std::size_t>(frames) * 2);
    sound.anchor = 0;
    // Four kinds, so a trailer's hits are not one thud played seven times:
    // a boom (long and deep), a slam (body and snap), metal (a ring of
    // partials that are not in tune, as struck steel is), a crunch (two
    // bursts a moment apart).
    const int family = static_cast<int>(variation % 4);
    const double sub = family == 0 ? 1.0 : family == 1 ? 0.8 : family == 2 ? 0.7 : 0.75;
    const double bodyLevel = family == 0 ? 0.9 : family == 1 ? 2.0 : family == 2 ? 0.9 : 1.6;
    const double crackLevel = family == 0 ? 0.4 : family == 1 ? 0.8 : family == 2 ? 0.5 : 0.9;
    const double ringLevel = family == 2 ? 0.9 : 0.0;
    const double subDecay = family == 0 ? 3.0 : 4.2;
    const double startHz = random.range(105.0, 135.0), endHz = random.range(32.0, 40.0);
    const double bodyHz = random.range(420.0, 760.0), crackHz = random.range(3200.0, 4800.0);
    // Struck steel: partials at ratios no string or pipe has.
    const double ringHz = random.range(310.0, 420.0);
    constexpr double kPartials[5] = {1.0, 1.59, 2.31, 3.14, 4.02};
    double ringPhase[5] = {}, ringDetune[5];
    for (double& detune : ringDetune) detune = random.range(0.994, 1.006);
    const bool center = motion == SfxMotion::Center;
    const double width = center ? 0.0 : 1.0;
    BandPass bodyLeft, bodyRight, crackLeft, crackRight, tailLeft, tailRight;
    double phase = 0;
    for (std::int64_t i = 0; i < frames; ++i) {
        const double t = static_cast<double>(i) / kRate;
        // A sub-bass thump that falls in pitch: the same in both speakers.
        const double frequency = endHz + (startHz - endHz) * std::exp(-t * 14.0);
        phase += kTwoPi * frequency / kRate;
        const double thump = sub * std::sin(phase) * std::exp(-t * subDecay);
        // What small speakers play: a body of noise, and a crack on top. A
        // crunch has a second burst 25 ms after the first.
        const double again = family == 3 && t >= 0.025 ? std::exp(-(t - 0.025) * 30.0) : 0.0;
        const double bodyShape = std::exp(-t * 7.0) + 0.8 * again * std::exp(-t * 2.0);
        const double crackShape = std::exp(-t * 45.0) + 0.9 * again;
        const double noiseLeft = random.range(-1.0, 1.0), noiseRight = random.range(-1.0, 1.0);
        const double shared = 0.5 * (noiseLeft + noiseRight);
        // Mostly shared at the hit, so it lands in the middle; unrelated in
        // the tail, so it rings out wide, like a hit in a big room.
        const double apart = width * std::min(1.0, 0.25 + t * 5.0);
        const double inLeft = shared + apart * (noiseLeft - shared), inRight = shared + apart * (noiseRight - shared);
        const double bodyL = bodyLeft.process(inLeft, bodyHz, 1.1) * bodyShape, bodyR = bodyRight.process(inRight, bodyHz * 1.04, 1.1) * bodyShape;
        const double crackL = crackLeft.process(inLeft, crackHz, 0.9) * crackShape, crackR = crackRight.process(inRight, crackHz * 1.05, 0.9) * crackShape;
        const double tail = std::exp(-t * 3.2) * std::min(1.0, t * 40.0) * 0.5 * width;
        const double tailL = tailLeft.process(noiseLeft, 900.0, 1.3) * tail, tailR = tailRight.process(noiseRight, 1000.0, 1.3) * tail;
        double ringL = 0, ringR = 0;
        if (ringLevel > 0.0) {
            for (int p = 0; p < 5; ++p) {
                ringPhase[p] += kTwoPi * ringHz * kPartials[p] / kRate;
                const double partial = std::exp(-t * (4.0 + 2.2 * p)) / (1.0 + 0.6 * p);
                // Each partial a little to one side of the last: the ring has width, the hit stays central.
                const double side = width * (p % 2 == 0 ? 0.35 : -0.35);
                ringL += std::sin(ringPhase[p]) * partial * (1.0 - side);
                ringR += std::sin(ringPhase[p] * ringDetune[p]) * partial * (1.0 + side);
            }
        }
        const double fadeIn = std::min(1.0, t * 2000.0);  // half a millisecond: no click
        const double fadeOut = std::min(1.0, (seconds - t) * 20.0);
        const double left = thump + bodyLevel * bodyL + crackLevel * crackL + tailL + ringLevel * 0.35 * ringL;
        const double right = thump + bodyLevel * bodyR + crackLevel * crackR + tailR + ringLevel * 0.35 * ringR;
        sound.samples[static_cast<std::size_t>(i) * 2] = static_cast<float>(std::tanh(1.1 * left) * fadeIn * fadeOut);
        sound.samples[static_cast<std::size_t>(i) * 2 + 1] = static_cast<float>(std::tanh(1.1 * right) * fadeIn * fadeOut);
    }
    centerTheBass(sound.samples);
    normalize(sound.samples, 0.9f);
    return sound;
}

SfxSound riser(Random& random, SfxMotion motion) {
    const double seconds = random.range(1.9, 2.3);
    const auto frames = static_cast<std::int64_t>(seconds * kRate);
    SfxSound sound;
    sound.samples.resize(static_cast<std::size_t>(frames) * 2);
    sound.anchor = frames;
    BandPass same, left, right;
    double phase = 0, lowPhase = 0;
    const double toneStart = random.range(180.0, 240.0);
    // It stops dead a breath before the hit it builds to: the gap is what makes the hit land.
    const auto breath = static_cast<std::int64_t>(0.07 * kRate);
    const double widest = motion == SfxMotion::Center ? 0.0 : 1.0;
    for (std::int64_t i = 0; i < frames; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(frames);
        // Noise and two tones an octave apart that climb together and swell.
        // Heard from early on, not only in its last moment.
        const double swell = std::pow(t, 1.3);
        const double frequency = 220.0 * std::pow(28.0, t);
        phase += kTwoPi * toneStart * std::pow(8.0, t) / kRate;
        lowPhase += kTwoPi * 0.5 * toneStart * std::pow(8.0, t) / kRate;
        const double tone = 0.25 * std::sin(phase) + 0.3 * std::sin(lowPhase);
        const double noiseLeft = random.range(-1.0, 1.0), noiseRight = random.range(-1.0, 1.0);
        const double middle = same.process(0.5 * (noiseLeft + noiseRight), frequency, 0.45);
        // It starts as a point in the middle and opens until it is all around.
        const double wide = widest * t;
        const double end = std::clamp(static_cast<double>(frames - breath - i) / 240.0, 0.0, 1.0);  // 5 ms release
        const double l = (1.0 - wide) * 1.4 * middle + wide * left.process(noiseLeft, frequency, 0.45) + tone;
        const double r = (1.0 - wide) * 1.4 * middle + wide * right.process(noiseRight, frequency * 1.04, 0.45) + tone;
        sound.samples[static_cast<std::size_t>(i) * 2] = static_cast<float>(l * swell * end);
        sound.samples[static_cast<std::size_t>(i) * 2 + 1] = static_cast<float>(r * swell * end);
    }
    centerTheBass(sound.samples);
    normalize(sound.samples, 0.6f);
    return sound;
}

}  // namespace

SfxSound synthesize(SfxKind kind, std::uint64_t variation, SfxMotion motion) {
    Random random(variation * 0x9E3779B97F4A7C15ull + static_cast<std::uint64_t>(kind) + 1);
    switch (kind) {
        case SfxKind::Whoosh: return whoosh(random, motion);
        case SfxKind::Riser: return riser(random, motion);
        case SfxKind::Impact:
        default: return impact(random, variation, motion);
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
    std::int64_t count = std::min(last - first + 1, maxFrames);
    std::int64_t riserAnchor = -1;
    if (kind == SfxKind::Riser) {
        // A riser belongs with its climax on the cut, not the end of its
        // tail: the end of its loudest twentieth of a second. Up to nine and
        // a half seconds before it are kept, and up to three of tail after.
        constexpr std::int64_t kWindow = 2400;
        double sum = 0, best = -1;
        std::int64_t climax = last + 1;
        for (std::int64_t i = first; i <= last; ++i) {
            sum += static_cast<double>(level(i)) * level(i);
            if (i - first >= kWindow) sum -= static_cast<double>(level(i - kWindow)) * level(i - kWindow);
            if (sum > best * 1.0001) best = sum, climax = i + 1;
        }
        const std::int64_t from = std::max(first, climax - 48000 * 19 / 2);
        const std::int64_t to = std::min(last + 1, climax + 48000 * 3);
        riserAnchor = climax - from;
        first = from;
        count = to - from;
    }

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
        case SfxKind::Riser: sound.anchor = riserAnchor; break;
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
