// Turns a stream of frames with arbitrary timestamps (variable frame rate
// captures, 30 fps footage, 59.94 fps footage) into a constant frame rate,
// by choosing for every output frame the source frame nearest in time.
// Frames are never blended, which keeps pixel art and fast motion crisp.
#pragma once

#include "core/Time.hpp"

#include <cstdint>
#include <optional>

namespace tbr {

/// Feed source timestamps in order; ask which source frame each output frame shows.
///
///   NearestFrameSelector selector;
///   selector.push(firstPts);                    // prime with the first frame
///   for each output time t (ascending):
///       while (next frame exists && selector.wantsNext(t, nextPts)) { decode next; selector.push(nextPts); }
///       show the most recently pushed frame
class NearestFrameSelector {
public:
    /// Records that the frame with this timestamp is now the current one.
    void push(Time pts) { current_ = pts; }

    [[nodiscard]] bool hasFrame() const { return current_.has_value(); }
    [[nodiscard]] Time current() const { return *current_; }

    /// True when the frame at `nextPts` is strictly closer to `target` than the
    /// current frame, so the caller should advance. A tie keeps the earlier
    /// frame, which makes 30 fps footage on a 60 fps timeline show each frame
    /// exactly twice.
    [[nodiscard]] bool wantsNext(Time target, Time nextPts) const {
        if (!current_) return true;
        return distance(nextPts, target) < distance(*current_, target);
    }

private:
    static Ticks distance(Time a, Time b) {
        const Ticks d = a.ticks() - b.ticks();
        return d < 0 ? -d : d;
    }
    std::optional<Time> current_;
};

}  // namespace tbr
