#include "editor/MusicPlan.hpp"

#include <algorithm>

namespace tbr::editor {
namespace {

/// The song's bar lines: every fourth beat from the first downbeat, or
/// two-second steps where there is no beat to follow.
std::vector<Time> barLines(const SongBeats& song) {
    std::vector<Time> bars;
    const auto& beats = song.beats.beats;
    for (std::size_t i = static_cast<std::size_t>(std::max(0, song.beats.firstDownbeat)); i < beats.size(); i += 4) {
        if (beats[i] < song.length) bars.push_back(beats[i]);
    }
    if (bars.size() < 2) {
        bars.clear();
        for (Time t{}; t < song.length; t += Time::fromSeconds(2)) bars.push_back(t);
    }
    return bars;
}

}  // namespace

JoinedMusic joinMusic(const std::vector<SongBeats>& songs, Time crossfade, Time atLeast) {
    JoinedMusic joined;
    if (songs.empty()) return joined;
    joined.beats.bpm = songs.front().beats.bpm;
    joined.beats.confidence = songs.front().beats.confidence;
    joined.beats.firstDownbeat = songs.front().beats.firstDownbeat;
    std::vector<std::vector<Time>> bars;
    for (const SongBeats& song : songs) bars.push_back(barLines(song));

    Time at{};
    std::size_t track = 0;
    Time sourceIn{};  // the first song plays from its very start
    while (joined.pieces.size() < kMaxMusicPieces) {
        const SongBeats& song = songs[track];
        const std::vector<Time>& lines = bars[track];
        // The piece ends on the last bar line that leaves room for the fade.
        Time end = sourceIn;
        for (const Time line : lines) {
            if (line > sourceIn && line + crossfade <= song.length) end = line;
        }
        // A song that fades away is left before it does: at the last bar line
        // still followed by music, so the join leaves no hole.
        if (const auto& energy = song.beats.energy; energy.size() == song.beats.beats.size() && !energy.empty()) {
            const auto levelAfter = [&](Time line) {
                double sum = 0;
                int count = 0;
                for (std::size_t i = 0; i < energy.size() && count < 4; ++i) {
                    if (song.beats.beats[i] >= line) sum += energy[i], ++count;
                }
                return count ? sum / count : 0.0;
            };
            Time before = end;
            for (auto line = lines.rbegin(); line != lines.rend(); ++line) {
                if (*line >= end || *line <= sourceIn) continue;
                if (levelAfter(*line) >= 0.2) break;
                before = *line;
            }
            // Only an ending is cut off, never most of the song.
            if ((before - sourceIn).seconds() >= 0.5 * (end - sourceIn).seconds()) end = before;
        }
        if (end <= sourceIn) end = std::max(sourceIn + Time::fromSeconds(1), song.length - crossfade);
        // When the music is already long enough, the piece can play to its end.
        const bool last = at + (end - sourceIn) >= atLeast;
        if (last) end = std::max(end, std::min(song.length, sourceIn + (atLeast - at)));
        joined.pieces.push_back({track, sourceIn, at, end - sourceIn});
        const auto& beats = song.beats.beats;
        for (std::size_t i = 0; i < beats.size(); ++i) {
            if (beats[i] < sourceIn || beats[i] >= end) continue;
            joined.beats.beats.push_back(at + (beats[i] - sourceIn));
            joined.beats.energy.push_back(i < song.beats.energy.size() ? song.beats.energy[i] : 0.5f);
            joined.beats.levels.push_back(i < song.beats.levels.size() ? song.beats.levels[i] : 0.5f);
            joined.beats.parts.push_back(i < song.beats.parts.size() ? song.beats.parts[i] : analysis::MusicPart::Steady);
        }
        at += end - sourceIn;
        if (last) break;
        // The next song, or the last one again, from its first downbeat.
        if (track + 1 < songs.size()) ++track;
        sourceIn = bars[track].empty() ? Time{} : bars[track].front();
    }
    // No steady pulse anywhere: the beat tracker's fallback applies later.
    if (songs.front().beats.beats.empty()) joined.beats = songs.front().beats;
    joined.length = at;
    return joined;
}

void trimMusicPlan(std::vector<MusicPiece>& pieces, Time end) {
    std::erase_if(pieces, [&](const MusicPiece& piece) { return piece.at >= end && piece.at > Time{}; });
}

bool isPlainPlan(const std::vector<MusicPiece>& pieces) {
    return pieces.empty() || (pieces.size() == 1 && pieces.front().track == 0 && pieces.front().sourceIn == Time{});
}

SongMoment songAt(const std::vector<MusicPiece>& plan, Time joined) {
    if (plan.empty()) return {0, joined};
    std::size_t k = 0;
    while (k + 1 < plan.size() && plan[k + 1].at <= joined) ++k;
    return {plan[k].track, plan[k].sourceIn + (joined - plan[k].at)};
}

}  // namespace tbr::editor
