// Speed ramps: a clip that runs fast into its key moment, drops to slow
// motion for the hit, and returns to normal speed.
#pragma once

#include "core/Project.hpp"

#include <cstdint>

namespace tbr {

/// How fast the source plays at timeline frame `offset` of the clip
/// (0 is the clip's first frame), in source frames per timeline frame.
[[nodiscard]] double clipSpeedAt(const Clip& clip, std::int64_t offset);

/// How far into the source the clip has travelled by timeline frame
/// `offset`, in timeline-frame units (multiply by the frame period for time).
/// Without a ramp this is simply offset times speed.
[[nodiscard]] double clipSourceFrames(const Clip& clip, std::int64_t offset);

/// A ramp of the usual shape for a clip of `durationFrames`: slow motion over
/// the middle two fifths, centered slightly before the middle.
[[nodiscard]] SpeedRamp defaultRamp(std::int64_t durationFrames);

}  // namespace tbr
