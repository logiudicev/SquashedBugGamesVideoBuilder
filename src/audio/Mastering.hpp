// The last step for the sound: bring the whole mix to a target loudness and
// make sure no peak exceeds the ceiling, then measure the result.
#pragma once

#include <span>
#include <vector>

namespace tbr::audio {

struct LoudnessReport {
    bool measured = false;      ///< False for silence, which has no loudness.
    double inputLufs = 0.0;     ///< Integrated loudness before mastering.
    double outputLufs = 0.0;    ///< Integrated loudness of the result.
    double truePeakDb = 0.0;    ///< Highest inter-sample peak of the result, in dBTP.
    double gainDb = 0.0;        ///< Gain applied before limiting.
    double limitedDb = 0.0;     ///< Deepest gain reduction by the limiter (0 = untouched).
};

/// Integrated loudness (ITU-R BS.1770) of interleaved 48 kHz stereo.
/// Returns false for silence.
[[nodiscard]] bool measureLoudness(std::span<const float> stereo, double& lufs, double& truePeakDb);

/// Integrated loudness of a long sound, fed piece by piece: the same figure
/// measureLoudness gives for the whole of it, without holding the sound in
/// memory and without the search for true peaks (which takes most of the time).
class LoudnessMeter {
public:
    LoudnessMeter();
    ~LoudnessMeter();
    LoudnessMeter(const LoudnessMeter&) = delete;
    LoudnessMeter& operator=(const LoudnessMeter&) = delete;
    /// More of the sound: interleaved 48 kHz stereo.
    void add(std::span<const float> stereo);
    /// The loudness of everything added so far. False for silence, or nothing.
    [[nodiscard]] bool loudness(double& lufs) const;

private:
    void* state_ = nullptr;
};

/// Normalizes to `targetLufs` and limits to `ceilingDbtp`, in place.
/// Streaming platforms play at about -14 LUFS; -1 dBTP leaves room for
/// their re-encoding.
[[nodiscard]] LoudnessReport master(std::vector<float>& stereo, double targetLufs = -14.0, double ceilingDbtp = -1.0);

/// A look-ahead limiter on its own: no sample of the result exceeds
/// `ceiling` (linear, 0 to 1). Returns the deepest gain reduction in dB.
double limit(std::vector<float>& stereo, float ceiling);

}  // namespace tbr::audio
