// Trailer sound effects made from scratch: whooshes, impacts and risers.
// Synthesising them means the studio ships with a usable sound bank that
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

/// `variation` changes the character slightly, so repeated effects do not
/// sound copied. The same arguments always give the same samples.
[[nodiscard]] SfxSound synthesize(SfxKind kind, std::uint64_t variation = 0);

}  // namespace tbr::audio
