// The character spotlight editor: turns a list of a character's moves, each
// shown by clips marked by hand, into a long, music-driven showcase.
//
// The video opens on the strongest moment, then the game's title, then the
// character's reveal, then every move in order. Cuts fall on the music: at
// cut speed 1 once a bar, at 2 every two beats, at 4 every beat, at 0.5 every
// two bars. Each cut goes to the move's next clip and picks it up where it
// left off, until every clip of the move has played in full. Every move starts
// on a bar line, so the video's length comes from the moves and ends on one.
// The same seed always gives the same edit.
#pragma once

#include "analysis/BeatTracker.hpp"
#include "core/Project.hpp"
#include "editor/AutoEditor.hpp"

#include <string>
#include <vector>

namespace tbr::editor {

struct SpotlightOptions {
    std::uint64_t seed = 1;
    Rate frameRate = rates::fps60;
    /// Beat grid of the music, in the music's own time. Without music (or
    /// without a steady pulse) a steady 120 BPM grid keeps the rhythm even.
    analysis::BeatGrid beats;
    /// Length of the music, so a video that outlasts it can be pointed out; 0 if unknown.
    Time musicLength{};
    /// Show the studio's card after the cold open.
    bool studioCard = false;
    /// The end card's length in seconds: long enough to scan its QR code.
    double endCardSeconds = 8.0;
};

/// A point worth a YouTube chapter: the intro, then each move.
struct SpotlightResult {
    Cut cut;          ///< Valid when `error` is empty.
    Time musicIn{};   ///< Where in the music the video starts (a bar line).
    std::vector<Chapter> chapters;
    std::string error;
    std::vector<std::string> notes;
};

/// Sources are found by id; a source's analysis may be null (no aiming of
/// crops, and the middle of each clip counts as its best moment).
[[nodiscard]] SpotlightResult spotlightEdit(const Spotlight& spotlight, const std::vector<AutoEditSource>& sources,
                                            const SpotlightOptions& options);


}  // namespace tbr::editor
