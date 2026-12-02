#include "analysis/BeatTracker.hpp"

#include <kiss_fftr.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <numeric>

namespace tbr::analysis {
namespace {

constexpr int kSampleRate = 48000;
constexpr int kHop = kSampleRate / kEnvelopeRate;  // 480 samples = 10 ms
constexpr int kWindow = 2048;
// An onset reaches full strength in the envelope once it sits near the
// middle of the analysis window. Calibrated against drum tracks with known
// beat times (see the tests), which hold the result to a few milliseconds.
constexpr double kEnvelopeDelaySeconds = 0.0227;

double envelopeTime(double index) { return index / kEnvelopeRate + kEnvelopeDelaySeconds; }

/// Autocorrelation of the envelope at a (fractional) lag, by linear interpolation.
double correlationAt(const std::vector<float>& correlation, double lag) {
    const auto low = static_cast<std::size_t>(lag);
    if (low + 1 >= correlation.size()) return 0.0;
    const double t = lag - static_cast<double>(low);
    return correlation[low] * (1.0 - t) + correlation[low + 1] * t;
}

struct Tempo {
    double period = 0.0;  ///< Envelope frames per beat.
    double confidence = 0.0;
};

Tempo estimateTempo(const std::vector<float>& envelope, const BeatOptions& options) {
    Tempo tempo;
    const double minLag = 60.0 * kEnvelopeRate / options.maxBpm, maxLag = 60.0 * kEnvelopeRate / options.minBpm;
    const auto size = envelope.size();
    const auto maxNeeded = static_cast<std::size_t>(maxLag * 4.0) + 2;
    if (size < maxNeeded + 8) return tempo;

    std::vector<float> correlation(maxNeeded, 0.0f);
    for (std::size_t lag = 0; lag < maxNeeded; ++lag) {
        double sum = 0;
        for (std::size_t i = lag; i < size; ++i) sum += static_cast<double>(envelope[i]) * envelope[i - lag];
        correlation[lag] = static_cast<float>(sum / static_cast<double>(size - lag));
    }
    if (correlation[0] <= 0.0f) return tempo;

    // Score each candidate period by the correlation at the period and at
    // two, three and four times it (a true beat repeats at its multiples),
    // with a gentle preference for tempos near 120 BPM.
    double best = -1.0, second = -1.0, bestLag = 0.0;
    for (double lag = minLag; lag <= maxLag; lag += 0.05) {
        double score = 0;
        for (int multiple = 1; multiple <= 4; ++multiple) score += correlationAt(correlation, lag * multiple) / multiple;
        const double octaves = std::log2((60.0 * kEnvelopeRate / lag) / 120.0);
        score *= std::exp(-0.5 * octaves * octaves / (0.9 * 0.9));
        if (score > best) {
            // Only a clearly different tempo counts as the runner-up.
            if (std::fabs(lag - bestLag) > bestLag * 0.08) second = best;
            best = score;
            bestLag = lag;
        } else if (score > second && std::fabs(lag - bestLag) > bestLag * 0.08) {
            second = score;
        }
    }
    if (best <= 0.0) return tempo;
    tempo.period = bestLag;
    const double peak = correlationAt(correlation, bestLag) / correlation[0];
    const double margin = second > 0.0 ? 1.0 - second / best : 1.0;
    tempo.confidence = std::clamp(peak * 1.5, 0.0, 1.0) * std::clamp(0.5 + margin * 2.0, 0.0, 1.0);
    return tempo;
}

/// Dynamic-programming beat tracking (after Ellis, 2007): choose the sequence
/// of beat times that lands on strong onsets while keeping a steady period.
std::vector<double> trackWithPeriod(const std::vector<float>& envelope, double period) {
    const auto size = static_cast<int>(envelope.size());
    const double tightness = 400.0;
    std::vector<float> score(envelope.size());
    std::vector<int> previous(envelope.size(), -1);
    const int nearest = std::max(1, static_cast<int>(std::lround(period * 0.5)));
    const int farthest = static_cast<int>(std::lround(period * 2.0));
    for (int t = 0; t < size; ++t) {
        float bestScore = 0.0f;
        int bestIndex = -1;
        for (int back = nearest; back <= farthest && back <= t; ++back) {
            const double deviation = std::log(static_cast<double>(back) / period);
            const float candidate = score[static_cast<std::size_t>(t - back)] - static_cast<float>(tightness * deviation * deviation);
            if (bestIndex < 0 || candidate > bestScore) {
                bestScore = candidate;
                bestIndex = t - back;
            }
        }
        score[static_cast<std::size_t>(t)] = envelope[static_cast<std::size_t>(t)] + (bestIndex >= 0 ? std::max(bestScore, 0.0f) : 0.0f);
        previous[static_cast<std::size_t>(t)] = bestIndex >= 0 && bestScore > 0.0f ? bestIndex : -1;
    }
    // Start from the best score in the final beat period and walk backwards.
    int last = size - 1;
    for (int t = std::max(0, size - static_cast<int>(period) - 1); t < size; ++t) {
        if (score[static_cast<std::size_t>(t)] > score[static_cast<std::size_t>(last)]) last = t;
    }
    std::vector<double> beats;
    for (int t = last; t >= 0; t = previous[static_cast<std::size_t>(t)]) {
        // Refine to a fraction of a frame from the shape of the peak.
        double position = t;
        if (t > 0 && t + 1 < size) {
            const double a = envelope[static_cast<std::size_t>(t - 1)], b = envelope[static_cast<std::size_t>(t)],
                         c = envelope[static_cast<std::size_t>(t + 1)];
            const double curve = a - 2.0 * b + c;
            if (curve < -1e-9 && b >= a && b >= c) position += std::clamp(0.5 * (a - c) / curve, -0.5, 0.5);
        }
        beats.push_back(position);
        if (previous[static_cast<std::size_t>(t)] < 0) break;
    }
    std::reverse(beats.begin(), beats.end());
    return beats;
}

/// Mean absolute level in a short window after each beat, for energy and for
/// telling downbeats (usually the heaviest beat of the bar) from the others.
std::vector<float> levelAtBeats(std::span<const float> mono, const std::vector<Time>& beats, double seconds, bool lowOnly) {
    std::vector<float> levels;
    const auto length = static_cast<std::int64_t>(seconds * kSampleRate);
    for (const Time beat : beats) {
        const std::int64_t start = std::clamp<std::int64_t>(rates::audio48k.indexAt(beat), 0, static_cast<std::int64_t>(mono.size()));
        const std::int64_t end = std::min<std::int64_t>(start + length, static_cast<std::int64_t>(mono.size()));
        double sum = 0, state = 0;
        for (std::int64_t i = start; i < end; ++i) {
            double sample = mono[static_cast<std::size_t>(i)];
            if (lowOnly) {
                // One-pole low-pass at roughly 150 Hz: kick drum and bass.
                state += 0.0195 * (sample - state);
                sample = state;
            }
            sum += std::fabs(sample);
        }
        levels.push_back(end > start ? static_cast<float>(sum / static_cast<double>(end - start)) : 0.0f);
    }
    return levels;
}

void finishGrid(BeatGrid& grid, std::span<const float> mono) {
    if (grid.beats.empty()) return;
    // Downbeat: the position in the bar (0 to 3) whose beats carry the most bass.
    const std::vector<float> bass = levelAtBeats(mono, grid.beats, 0.12, true);
    double bestSum = -1.0;
    for (int phase = 0; phase < 4; ++phase) {
        double sum = 0;
        int count = 0;
        for (std::size_t i = static_cast<std::size_t>(phase); i < bass.size(); i += 4) {
            sum += bass[i];
            ++count;
        }
        if (count > 0 && sum / count > bestSum) {
            bestSum = sum / count;
            grid.firstDownbeat = phase;
        }
    }
    // Energy: level over the beat, smoothed across a bar, scaled to 0..1.
    const double beatSeconds = grid.bpm > 0 ? 60.0 / grid.bpm : 0.5;
    const std::vector<float> level = levelAtBeats(mono, grid.beats, beatSeconds, false);
    grid.energy.resize(level.size());
    for (std::size_t i = 0; i < level.size(); ++i) {
        const std::size_t from = i >= 2 ? i - 2 : 0, to = std::min(level.size(), i + 3);
        grid.energy[i] = std::accumulate(level.begin() + static_cast<std::ptrdiff_t>(from), level.begin() + static_cast<std::ptrdiff_t>(to), 0.0f) /
                         static_cast<float>(to - from);
    }
    const auto [low, high] = std::minmax_element(grid.energy.begin(), grid.energy.end());
    const float floor = *low, range = *high - *low;
    for (float& value : grid.energy) value = range > 1e-9f ? (value - floor) / range : 0.5f;
}

}  // namespace

std::vector<float> onsetEnvelope(std::span<const float> mono) {
    std::vector<float> envelope;
    if (mono.size() < static_cast<std::size_t>(kWindow)) return envelope;
    kiss_fftr_cfg fft = kiss_fftr_alloc(kWindow, 0, nullptr, nullptr);
    if (!fft) return envelope;

    std::vector<float> window(kWindow), frame(kWindow);
    for (int i = 0; i < kWindow; ++i) {
        window[static_cast<std::size_t>(i)] = static_cast<float>(0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * i / (kWindow - 1)));
    }
    const int bins = kWindow / 2 + 1;
    std::vector<kiss_fft_cpx> spectrum(static_cast<std::size_t>(bins));
    std::vector<float> magnitude(static_cast<std::size_t>(bins)), previous(static_cast<std::size_t>(bins), 0.0f);

    const std::size_t frames = (mono.size() - kWindow) / kHop + 1;
    envelope.reserve(frames);
    for (std::size_t f = 0; f < frames; ++f) {
        const float* in = mono.data() + f * kHop;
        for (int i = 0; i < kWindow; ++i) frame[static_cast<std::size_t>(i)] = in[i] * window[static_cast<std::size_t>(i)];
        kiss_fftr(fft, frame.data(), spectrum.data());
        // Spectral flux on log-compressed magnitudes: how much louder each
        // frequency became since the previous frame, summed over frequencies.
        float flux = 0.0f;
        for (int b = 0; b < bins; ++b) {
            const auto index = static_cast<std::size_t>(b);
            magnitude[index] = std::log1p(100.0f * std::hypot(spectrum[index].r, spectrum[index].i) / (kWindow / 2));
            const float rise = magnitude[index] - previous[index];
            if (rise > 0.0f) flux += rise;
        }
        previous.swap(magnitude);
        envelope.push_back(flux);
    }
    kiss_fftr_free(fft);

    // Remove the slowly varying level so quiet and loud passages count alike.
    const int half = kEnvelopeRate / 2;
    std::vector<float> flattened(envelope.size());
    double sum = 0;
    int count = 0;
    const auto size = static_cast<int>(envelope.size());
    for (int i = 0; i < std::min(half, size); ++i) {
        sum += envelope[static_cast<std::size_t>(i)];
        ++count;
    }
    for (int i = 0; i < size; ++i) {
        if (i + half < size) {
            sum += envelope[static_cast<std::size_t>(i + half)];
            ++count;
        }
        if (i - half - 1 >= 0) {
            sum -= envelope[static_cast<std::size_t>(i - half - 1)];
            --count;
        }
        flattened[static_cast<std::size_t>(i)] = std::max(0.0f, envelope[static_cast<std::size_t>(i)] - static_cast<float>(sum / count));
    }
    double squares = 0;
    for (const float v : flattened) squares += static_cast<double>(v) * v;
    const auto rms = static_cast<float>(std::sqrt(squares / static_cast<double>(std::max<std::size_t>(flattened.size(), 1))));
    if (rms > 1e-9f) {
        for (float& v : flattened) v /= rms;
    }
    return flattened;
}

BeatGrid trackBeats(std::span<const float> mono, const BeatOptions& options) {
    BeatGrid grid;
    const std::vector<float> envelope = onsetEnvelope(mono);
    if (envelope.empty()) return grid;

    Tempo tempo;
    if (options.forcedBpm > 0.0) {
        tempo.period = 60.0 * kEnvelopeRate / options.forcedBpm;
        tempo.confidence = 1.0;
    } else {
        tempo = estimateTempo(envelope, options);
    }
    if (tempo.period <= 0.0) return grid;

    const std::vector<double> positions = trackWithPeriod(envelope, tempo.period);
    if (positions.size() < 2) return grid;
    for (const double position : positions) grid.beats.push_back(Time::fromSecondsRounded(envelopeTime(position)));

    // The tracker can lock onto a subdivision instead of the beat (bright
    // hi-hats between the drums). The beat is where the bass is: try the
    // tracked positions shifted by a quarter, a half and three quarters of a
    // beat, and move to a shift that carries clearly more low end.
    {
        const auto shifted = [&](double fraction) {
            std::vector<Time> out;
            for (std::size_t i = 0; i + 1 < grid.beats.size(); ++i) {
                const double span = static_cast<double>((grid.beats[i + 1] - grid.beats[i]).ticks());
                out.push_back(grid.beats[i] + Time{static_cast<Ticks>(std::llround(span * fraction))});
            }
            return out;
        };
        const auto bass = [&](const std::vector<Time>& times) {
            const std::vector<float> levels = levelAtBeats(mono, times, 0.08, true);
            return levels.empty() ? 0.0 : std::accumulate(levels.begin(), levels.end(), 0.0) / static_cast<double>(levels.size());
        };
        double best = bass(grid.beats) * 1.3;  // the tracked phase wins unless clearly beaten
        std::vector<Time> replacement;
        for (const double fraction : {0.25, 0.5, 0.75}) {
            std::vector<Time> candidate = shifted(fraction);
            const double level = bass(candidate);
            if (level > best) {
                best = level;
                replacement = std::move(candidate);
            }
        }
        if (!replacement.empty()) grid.beats = std::move(replacement);
    }

    // Report the tempo actually found between the tracked beats.
    const double span = (grid.beats.back() - grid.beats.front()).seconds();
    grid.bpm = span > 0 ? 60.0 * static_cast<double>(grid.beats.size() - 1) / span : 60.0 * kEnvelopeRate / tempo.period;
    grid.confidence = tempo.confidence;
    finishGrid(grid, mono);
    return grid;
}

BeatGrid regularGrid(double bpm, Time firstDownbeat, Time length) {
    BeatGrid grid;
    if (!(bpm > 0.0) || length <= Time{}) return grid;
    grid.bpm = bpm;
    grid.confidence = 1.0;
    const double beat = 60.0 / bpm;
    // Walk back from the first downbeat to the first beat at or after zero.
    const auto before = static_cast<std::int64_t>(std::floor(firstDownbeat.seconds() / beat + 1e-9));
    for (std::int64_t i = -before;; ++i) {
        // Each beat is computed from the start, so rounding never accumulates.
        const Time t = firstDownbeat + Time::fromSecondsRounded(static_cast<double>(i) * beat);
        if (t >= length) break;
        if (t >= Time{}) grid.beats.push_back(t);
    }
    grid.firstDownbeat = static_cast<int>(before % 4);
    grid.energy.assign(grid.beats.size(), 0.5f);
    return grid;
}

double tempoFromTaps(const std::vector<double>& tapSeconds) {
    if (tapSeconds.size() < 4) return 0.0;
    std::vector<double> gaps;
    for (std::size_t i = 1; i < tapSeconds.size(); ++i) gaps.push_back(tapSeconds[i] - tapSeconds[i - 1]);
    std::sort(gaps.begin(), gaps.end());
    const std::size_t middle = gaps.size() / 2;
    const double gap = gaps.size() % 2 == 1 ? gaps[middle] : 0.5 * (gaps[middle - 1] + gaps[middle]);
    if (gap <= 0.0) return 0.0;
    const double bpm = 60.0 / gap;
    return bpm >= 30.0 && bpm <= 300.0 ? bpm : 0.0;
}

void shiftDownbeat(BeatGrid& grid, int beats) {
    grid.firstDownbeat = ((grid.firstDownbeat + beats) % 4 + 4) % 4;
}

}  // namespace tbr::analysis
