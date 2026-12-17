// What the timeline draws for a sound file: its loudness as a waveform and,
// for music, its beats. Read in the background, since a song takes a second
// or two to decode.
#pragma once

#include "analysis/BeatTracker.hpp"

#include <atomic>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace tbr::editor {

inline constexpr int kPeaksPerSecond = 100;

struct SoundPicture {
    std::vector<float> peaks;   ///< The loudest sample in each 1/kPeaksPerSecond s, 0 to 1.
    double seconds = 0.0;       ///< How much of the file was read.
    analysis::BeatGrid beats;   ///< Empty unless asked for.
    std::string error;          ///< Why nothing could be read.

    /// The loudest peak between two moments of the file, 0 past its end.
    [[nodiscard]] float peakBetween(double fromSeconds, double toSeconds) const;
};

/// The loudest sample in each `1 / perSecond` of `mono` (48 kHz).
[[nodiscard]] std::vector<float> peakEnvelope(std::span<const float> mono, int perSecond = kPeaksPerSecond);

struct SoundPictureOptions {
    bool beats = false;      ///< Also find the beats (music).
    double forcedBpm = 0.0;  ///< As BeatOptions::forcedBpm.
    int downbeatShift = 0;   ///< As shiftDownbeat.
    const std::atomic<bool>* cancel = nullptr;  ///< Stops reading early when set.
};

/// Reads up to ten minutes of `file`.
[[nodiscard]] SoundPicture readSoundPicture(const std::filesystem::path& file, const SoundPictureOptions& options);

}  // namespace tbr::editor
