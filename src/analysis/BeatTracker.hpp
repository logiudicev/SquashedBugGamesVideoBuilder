// Finds the tempo, the beats and the bar lines of a piece of music, and how
// its energy rises and falls, so that cuts can be placed on the beat and the
// pace of an edit can follow the music.
#pragma once

#include "core/Time.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace tbr::analysis {

/// What a stretch of the music is doing, as an edit cares about it.
enum class MusicPart : std::uint8_t {
    Steady,  ///< Carrying on at its level.
    Quiet,   ///< An introduction, a breakdown: well below the track's loudest.
    Build,   ///< The bars that lead into a drop.
    Drop,    ///< Where the music kicks in after something quieter, and stays loud.
};

struct BeatGrid {
    double bpm = 0.0;              ///< 0 when no steady pulse was found.
    std::vector<Time> beats;       ///< Ascending.
    /// Index into `beats` of the first downbeat (beat one of a bar); bars are
    /// four beats long, so every fourth beat from here is a downbeat.
    int firstDownbeat = 0;
    /// Loudness around each beat, 0 (quietest in the track) to 1 (loudest),
    /// smoothed over a bar. Same length as `beats`.
    std::vector<float> energy;
    /// Loudness of each beat by itself, 0 to 1, not smoothed: tells the very
    /// beat on which the music kicks in. Same length as `beats`, or empty.
    std::vector<float> levels;
    /// How busy the playing is around each beat, 0 (the calmest of this song)
    /// to 1: a half-time stretch against one of double bass drums. Loudness
    /// says little about it in a song mixed loud throughout, and nor does the
    /// tempo. 0.5 all along when it hardly changes. Same length as `beats`, or empty.
    std::vector<float> busy;
    /// How confident the tempo estimate is, 0 to 1. Below about 0.3 the
    /// interface should ask the user to check or tap the tempo.
    double confidence = 0.0;
    /// The part of the music each beat belongs to. Same length as `beats`, or
    /// empty when the parts were not looked for. Parts change on bar lines,
    /// but a drop starts on the beat the music kicks in on: a break is not
    /// always a whole number of bars.
    std::vector<MusicPart> parts;

    /// The beats on which a drop starts, ascending.
    [[nodiscard]] std::vector<std::size_t> drops() const {
        std::vector<std::size_t> found;
        for (std::size_t i = 1; i < parts.size(); ++i) {
            if (parts[i] == MusicPart::Drop && parts[i - 1] != MusicPart::Drop) found.push_back(i);
        }
        return found;
    }

    [[nodiscard]] bool isDownbeat(std::size_t beatIndex) const {
        return beatIndex >= static_cast<std::size_t>(firstDownbeat) &&
               (beatIndex - static_cast<std::size_t>(firstDownbeat)) % 4 == 0;
    }
};

struct BeatOptions {
    double minBpm = 70.0;    ///< Tempos are folded into this range by doubling or halving.
    double maxBpm = 180.0;
    /// When above zero, skip tempo detection and use this (a typed or tapped tempo).
    double forcedBpm = 0.0;
};

/// `mono` is the whole track at 48 kHz. Stereo should be averaged first.
[[nodiscard]] BeatGrid trackBeats(std::span<const float> mono, const BeatOptions& options = {});

/// A grid with perfectly regular beats, for when the user supplies the tempo
/// and the position of the first downbeat by hand.
/// The tempo someone is tapping, from the times of their taps in seconds
/// (oldest first). Uses the middle value of the gaps between taps, so one
/// clumsy tap does not spoil it. Returns 0 until there are four taps, or if
/// the result is outside 30 to 300 BPM.
[[nodiscard]] double tempoFromTaps(const std::vector<double>& tapSeconds);

/// Moves the bar lines of `grid` later by `beats` (0 to 3) without touching
/// the beats themselves: for when the tempo is right but the edit treats the
/// wrong beat as "one". The parts are found again, since they follow the bars.
void shiftDownbeat(BeatGrid& grid, int beats);

/// Fills `grid.parts` from its energy and bar lines: where the music is
/// quiet, where it drops, and the bars that build up to each drop. Music at
/// one level throughout is all `Steady`. trackBeats has already done this.
void findParts(BeatGrid& grid);

[[nodiscard]] BeatGrid regularGrid(double bpm, Time firstDownbeat, Time length);

/// The onset-strength curve the tracker works from: one value per 10 ms,
/// high where new sound starts. Exposed for display and for tests.
[[nodiscard]] std::vector<float> onsetEnvelope(std::span<const float> mono);

inline constexpr int kEnvelopeRate = 100;  ///< Envelope values per second.

}  // namespace tbr::analysis
