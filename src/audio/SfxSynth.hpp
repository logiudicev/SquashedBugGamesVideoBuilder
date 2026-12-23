// Trailer sound effects made from scratch: whooshes, impacts and risers.
// Synthesizing them means the studio ships with a usable sound bank that
// needs no license and sounds the same on every machine.
#pragma once

#include "core/Project.hpp"

#include <cstdint>
#include <vector>

namespace tbr::audio {

struct SfxSound {
    std::vector<float> samples;  ///< Interleaved stereo at 48 kHz.
    /// The frame (stereo pair) of the sound that belongs on the effect's
    /// timeline position: the middle of a whoosh, the start of an impact,
    /// the end of a riser.
    std::int64_t anchor = 0;
    [[nodiscard]] std::int64_t frames() const { return static_cast<std::int64_t>(samples.size() / 2); }
};

/// `variation` changes the character, so repeated effects do not sound
/// copied: an impact is one of four kinds (a boom, a slam, a ring of metal, a
/// crunch). `motion` is how it moves between the speakers; Auto lets the
/// variation choose. The same arguments always give the same samples.
///
/// Everything below about 150 Hz is the same in both speakers, and nothing
/// is lost when the two are added together, as a phone's one speaker does.
[[nodiscard]] SfxSound synthesize(SfxKind kind, std::uint64_t variation = 0, SfxMotion motion = SfxMotion::Auto);

/// Prepares a recorded sound (interleaved stereo at 48 kHz) for use as an
/// effect of the given kind: silence is cut from both ends, the level is set
/// to match the built-in effects, and the anchor is found: the loudest moment
/// of a whoosh, the start of an impact, the end of a riser. Sounds longer
/// than ten seconds are cut there with a short fade. Returns an empty sound
/// if `samples` is silent.
[[nodiscard]] SfxSound prepareRecorded(SfxKind kind, std::vector<float> samples);

/// "whoosh", "impact" or "riser": what a sound file's name must start with to
/// be used for that kind of effect.
[[nodiscard]] const char* sfxFilePrefix(SfxKind kind);

}  // namespace tbr::audio
