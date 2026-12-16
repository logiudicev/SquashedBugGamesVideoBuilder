// Joining songs into one long piece of music. Each song plays until a bar of
// it ends; the next song starts there on its first downbeat, so the beat never
// stumbles, and the two crossfade just after the join. The last song loops,
// joined onto itself the same way, for as long as the video needs. Cuts then
// follow the joined beat grid as they would one song's.
#pragma once

#include "analysis/BeatTracker.hpp"
#include "core/Project.hpp"

#include <vector>

namespace tbr::editor {

/// One song as the beat tracker heard it.
struct SongBeats {
    analysis::BeatGrid beats;  ///< In the song's own time.
    Time length{};             ///< How much of the song can be played.
};

struct JoinedMusic {
    std::vector<MusicPiece> pieces;
    analysis::BeatGrid beats;  ///< In joined time: the beats of every piece, end to end.
    Time length{};             ///< Where the last piece ends.
};

/// Joins `songs` in order, looping the last, until the music is at least
/// `atLeast` long. The first song plays from its start. A song with no steady
/// pulse is cut in two-second "bars". `crossfade` keeps that much of each
/// song after its last bar for the fade.
[[nodiscard]] JoinedMusic joinMusic(const std::vector<SongBeats>& songs, Time crossfade, Time atLeast);

/// Drops the pieces that start at or after `end` (in joined time).
void trimMusicPlan(std::vector<MusicPiece>& pieces, Time end);

/// Whether the plan is just the first song from its start: the same as no plan.
[[nodiscard]] bool isPlainPlan(const std::vector<MusicPiece>& pieces);

}  // namespace tbr::editor
