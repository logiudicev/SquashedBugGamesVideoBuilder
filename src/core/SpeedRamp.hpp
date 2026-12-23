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

/// An impact frame as it plays in its clip: fitted so that the freeze and the
/// catching up after it both end inside the clip.
struct ImpactTiming {
    std::int64_t at = 0;    ///< First frozen frame, from the clip's start.
    std::int64_t hold = 0;  ///< Frozen frames; 0 when the clip has no impact frame (or no room for one).
    /// The picture is frozen at clip frame `offset`.
    [[nodiscard]] bool holds(std::int64_t offset) const { return hold > 0 && offset >= at && offset < at + hold; }
    /// It is running at double speed to catch up.
    [[nodiscard]] bool catchesUp(std::int64_t offset) const { return hold > 0 && offset >= at + hold && offset < at + 2 * hold; }
};
[[nodiscard]] ImpactTiming impactTiming(const Clip& clip);

/// The frame of the clip whose picture is on screen at clip frame `offset`
/// when an impact frame holds it: the hit while frozen, twice as fast after
/// it until it has caught up, `offset` itself otherwise. What follows the
/// picture (a crop that tracks the hero) is read at this frame.
[[nodiscard]] std::int64_t pictureFrame(const Clip& clip, std::int64_t offset);

/// How much footage a clip has used by `frame`, in project frames, played
/// without its impact frame. Like clipSourceFrames, but for any frame: before
/// the clip's start and past its end the speed there carries on.
[[nodiscard]] double clipSourceAt(const Clip& clip, std::int64_t frame);

/// The reverse: the frame of the clip (negative before its start, or past
/// its end) at which it has used `sourceFrames` of the footage. Where a
/// moment of the footage lies in the clip, whatever its speed or slow motion.
[[nodiscard]] std::int64_t clipFrameAtSource(const Clip& clip, double sourceFrames);

/// An impact frame of the usual length (about an eighth of a second) at
/// `atFrame` of a clip, for a project at `framesPerSecond`.
[[nodiscard]] ImpactFrame defaultImpact(std::int64_t atFrame, double framesPerSecond);

/// A ramp of the usual shape for a clip of `durationFrames`: slow motion over
/// the middle two fifths, centered slightly before the middle.
[[nodiscard]] SpeedRamp defaultRamp(std::int64_t durationFrames);

}  // namespace tbr
