#include "audio/Mastering.hpp"

#include <ebur128.h>

#include <algorithm>
#include <cmath>
#include <deque>

namespace tbr::audio {
namespace {

constexpr int kRate = 48000;
constexpr int kLookahead = 240;  // 5 ms

double toDb(double linear) { return 20.0 * std::log10(std::max(linear, 1e-12)); }
double fromDb(double db) { return std::pow(10.0, db / 20.0); }

void applyGain(std::vector<float>& stereo, double gain) {
    for (float& sample : stereo) sample = static_cast<float>(sample * gain);
}

}  // namespace

bool measureLoudness(std::span<const float> stereo, double& lufs, double& truePeakDb) {
    lufs = truePeakDb = -200.0;
    const std::size_t frames = stereo.size() / 2;
    if (frames == 0) return false;
    ebur128_state* state = ebur128_init(2, kRate, EBUR128_MODE_I | EBUR128_MODE_TRUE_PEAK);
    if (!state) return false;
    ebur128_add_frames_float(state, stereo.data(), frames);
    double loudness = 0, left = 0, right = 0;
    const bool ok = ebur128_loudness_global(state, &loudness) == EBUR128_SUCCESS &&
                    ebur128_true_peak(state, 0, &left) == EBUR128_SUCCESS &&
                    ebur128_true_peak(state, 1, &right) == EBUR128_SUCCESS;
    ebur128_destroy(&state);
    if (!ok || !std::isfinite(loudness)) return false;  // silence measures as minus infinity
    lufs = loudness;
    truePeakDb = toDb(std::max(left, right));
    return true;
}

LoudnessMeter::LoudnessMeter() : state_(ebur128_init(2, kRate, EBUR128_MODE_I)) {}

LoudnessMeter::~LoudnessMeter() {
    auto* state = static_cast<ebur128_state*>(state_);
    if (state) ebur128_destroy(&state);
}

void LoudnessMeter::add(std::span<const float> stereo) {
    if (state_ && stereo.size() >= 2) ebur128_add_frames_float(static_cast<ebur128_state*>(state_), stereo.data(), stereo.size() / 2);
}

bool LoudnessMeter::loudness(double& lufs) const {
    lufs = -200.0;
    double loudness = 0;
    if (!state_ || ebur128_loudness_global(static_cast<ebur128_state*>(state_), &loudness) != EBUR128_SUCCESS || !std::isfinite(loudness)) return false;
    lufs = loudness;
    return true;
}

double limit(std::vector<float>& stereo, float ceiling) {
    const std::size_t frames = stereo.size() / 2;
    if (frames == 0) return 0.0;
    // 1. The gain each frame needs by itself.
    std::vector<float> gain(frames);
    for (std::size_t i = 0; i < frames; ++i) {
        const float peak = std::max(std::fabs(stereo[i * 2]), std::fabs(stereo[i * 2 + 1]));
        gain[i] = peak > ceiling ? ceiling / peak : 1.0f;
    }
    // 2. Look ahead: each frame takes the lowest gain needed in the next 5 ms,
    //    so the reduction is already in place when a peak arrives.
    std::vector<float> ahead(frames);
    std::deque<std::size_t> window;  // indices with increasing gain
    for (std::size_t i = frames; i-- > 0;) {
        while (!window.empty() && gain[window.back()] >= gain[i]) window.pop_back();
        window.push_back(i);
        while (window.front() > i + kLookahead) window.pop_front();
        ahead[i] = gain[window.front()];
    }
    // 3. Recover slowly (about 80 ms) instead of snapping back, which would
    //    be heard as distortion. The result never exceeds step 2's gain.
    const float release = 1.0f - std::exp(-1.0f / (0.080f * kRate));
    float current = 1.0f, deepest = 1.0f;
    for (std::size_t i = 0; i < frames; ++i) {
        current = std::min(ahead[i], current + (1.0f - current) * release);
        ahead[i] = current;
        deepest = std::min(deepest, current);
    }
    // 4. Smooth the way down over the look-ahead time. An average of values
    //    that are each low enough for this frame is itself low enough.
    double sum = 0;
    for (std::size_t i = 0; i < frames; ++i) {
        sum += ahead[i];
        if (i >= kLookahead) sum -= ahead[i - kLookahead];
        const std::size_t count = std::min<std::size_t>(i + 1, kLookahead);
        const auto smooth = static_cast<float>(sum / static_cast<double>(count));
        stereo[i * 2] *= smooth;
        stereo[i * 2 + 1] *= smooth;
    }
    return toDb(deepest);
}

LoudnessReport master(std::vector<float>& stereo, double targetLufs, double ceilingDbtp) {
    LoudnessReport report;
    double lufs = 0, peak = 0;
    if (!measureLoudness(stereo, lufs, peak)) return report;
    report.measured = true;
    report.inputLufs = lufs;
    report.gainDb = targetLufs - lufs;
    applyGain(stereo, fromDb(report.gainDb));

    // Peaks between samples can exceed the samples themselves, so limit a
    // little below the ceiling, then measure the true peak and correct.
    const auto sampleCeiling = static_cast<float>(fromDb(ceilingDbtp - 0.5));
    constexpr int kPasses = 6;
    for (int pass = 0; pass < kPasses; ++pass) {
        report.limitedDb = std::min(report.limitedDb, limit(stereo, sampleCeiling));
        if (!measureLoudness(stereo, lufs, peak)) break;
        // Limiting lowers the loudness a little: make it up and limit again,
        // until the result is within a tenth of a unit or stops improving.
        const double shortfall = targetLufs - lufs;
        if (shortfall < 0.1 || pass + 1 == kPasses) break;
        applyGain(stereo, fromDb(std::min(shortfall, 6.0)));
    }
    if (measureLoudness(stereo, lufs, peak) && peak > ceilingDbtp) {
        applyGain(stereo, fromDb(ceilingDbtp - peak - 0.01));
        (void)measureLoudness(stereo, lufs, peak);
    }
    report.outputLufs = lufs;
    report.truePeakDb = peak;
    return report;
}

}  // namespace tbr::audio
