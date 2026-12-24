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

/// Joins the best of each song instead of whole songs, for a video that
/// changes song as it goes. In order, each plays its strongest stretch of
/// about `each` seconds (whole bars, starting on a downbeat, best of all
/// where the song kicks in) before the next takes over; after the last the
/// first comes round again with another stretch. `each` of 0 or less shares
/// `video` evenly: every song once. The music lasts a little longer than
/// `video`, without a change of song in what is over.
[[nodiscard]] JoinedMusic mixMusic(const std::vector<SongBeats>& songs, Time crossfade, Time video, Time each);

/// Drops the pieces that start at or after `end` (in joined time).
void trimMusicPlan(std::vector<MusicPiece>& pieces, Time end);

/// Whether the plan is just the first song from its start: the same as no plan.
[[nodiscard]] bool isPlainPlan(const std::vector<MusicPiece>& pieces);

/// Which song is playing at a moment of the joined music, and where in it.
struct SongMoment {
    std::size_t track = 0;  ///< As MusicPiece::track.
    Time at{};              ///< In the song's own time.
};

/// What plays at `joined` (Project::musicIn plus the time on the timeline).
/// No plan: the first song as it is. With a plan: the piece that holds that
/// moment; the last piece plays on (it loops by being joined again, so the
/// plan always reaches the end of the video).
[[nodiscard]] SongMoment songAt(const std::vector<MusicPiece>& plan, Time joined);

}  // namespace tbr::editor
