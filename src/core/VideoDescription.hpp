// The text that goes with a finished video: YouTube chapter times and the
// links, ready to paste into the video's description. Written next to every
// exported movie, so "link in description" on a phone video has something to
// point at.
#pragma once

#include "core/Project.hpp"

#include <string>
#include <vector>

namespace tbr {

/// "0:42" or "1:02:03".
[[nodiscard]] std::string clockText(double seconds);

/// YouTube chapter lines ("0:00 Intro\n0:12 Rising Slash\n..."). YouTube shows
/// chapters only when the first is at 0:00, there are at least three, and
/// each is at least ten seconds long, so chapters closer together are merged
/// into the one before, and an empty string comes back if fewer than three
/// remain.
[[nodiscard]] std::string youtubeChapters(const std::vector<Chapter>& chapters, Rate rate);

/// The links ("Wishlist on Steam: https://...") then the chapters, separated by
/// a blank line; empty when there are neither.
[[nodiscard]] std::string videoDescription(const Project& project, const Cut& cut);

}  // namespace tbr
