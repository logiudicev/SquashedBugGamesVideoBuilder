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

/// A song this slow is cut on its half beats too (the editor does the same
/// for a song by itself).
bool isSlow(const analysis::BeatGrid& beats) { return beats.bpm > 0.0 && beats.bpm < 110.0; }

/// Whether slow and fast songs play together. The slow ones then get their
/// half beats here: the editor would go by the first song for all of them.
bool isMixed(const std::vector<SongBeats>& songs) {
    const auto slow = std::count_if(songs.begin(), songs.end(), [](const SongBeats& song) { return isSlow(song.beats); });
    return slow > 0 && slow < static_cast<std::ptrdiff_t>(songs.size());
}

/// Adds the beats of `song` between `from` and `to`, with `from` landing on `at`.
void addBeats(analysis::BeatGrid& joined, const analysis::BeatGrid& song, Time from, Time to, Time at, bool halves) {
    const auto& beats = song.beats;
    for (std::size_t i = 0; i < beats.size(); ++i) {
        if (beats[i] < from || beats[i] >= to) continue;
        const auto add = [&](Time beat) {
            joined.beats.push_back(at + (beat - from));
            joined.energy.push_back(i < song.energy.size() ? song.energy[i] : 0.5f);
            joined.levels.push_back(i < song.levels.size() ? song.levels[i] : 0.5f);
            joined.busy.push_back(i < song.busy.size() ? song.busy[i] : 0.5f);
            joined.parts.push_back(i < song.parts.size() ? song.parts[i] : analysis::MusicPart::Steady);
        };
        add(beats[i]);
        if (!halves || beats.size() < 2) continue;
        const Time next = i + 1 < beats.size() ? beats[i + 1] : beats[i] + (beats[i] - beats[i - 1]);
        const Time half{(beats[i].ticks() + next.ticks()) / 2};
        if (half < to) add(half);
    }
}

}  // namespace

JoinedMusic joinMusic(const std::vector<SongBeats>& songs, Time crossfade, Time atLeast) {
    JoinedMusic joined;
    if (songs.empty()) return joined;
    const bool mixed = isMixed(songs);
    joined.beats.bpm = songs.front().beats.bpm * (mixed && isSlow(songs.front().beats) ? 2.0 : 1.0);
    joined.beats.confidence = songs.front().beats.confidence;
    joined.beats.firstDownbeat = songs.front().beats.firstDownbeat * (mixed && isSlow(songs.front().beats) ? 2 : 1);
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
        addBeats(joined.beats, song.beats, sourceIn, end, at, mixed && isSlow(song.beats));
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

JoinedMusic mixMusic(const std::vector<SongBeats>& songs, Time crossfade, Time video, Time each) {
    JoinedMusic joined;
    if (songs.empty()) return joined;
    const bool mixed = isMixed(songs);
    joined.beats.bpm = songs.front().beats.bpm * (mixed && isSlow(songs.front().beats) ? 2.0 : 1.0);
    joined.beats.confidence = songs.front().beats.confidence;
    const Time margin = Time::fromSeconds(6);  // the edit ends on a bar line, which may be a little late
    const auto count = static_cast<std::int64_t>(songs.size());
    const bool evenly = each <= Time{};
    std::vector<std::vector<Time>> bars;
    for (const SongBeats& song : songs) {
        std::vector<Time> lines = barLines(song);
        // A song that fades away is left before it does. Only an ending is cut off, never most of the song.
        if (const auto& beats = song.beats.beats; song.beats.energy.size() == beats.size()) {
            std::size_t keep = lines.size();
            while (keep > 2) {
                double sum = 0;
                int n = 0;
                for (auto k = static_cast<std::size_t>(std::lower_bound(beats.begin(), beats.end(), lines[keep - 2]) - beats.begin()); k < beats.size() && beats[k] < lines[keep - 1]; ++k) {
                    sum += song.beats.energy[k];
                    ++n;
                }
                if (n == 0 || sum / n >= 0.2) break;
                --keep;
            }
            if (keep * 2 >= lines.size()) lines.resize(keep);
        }
        bars.push_back(std::move(lines));
    }
    std::vector<std::vector<std::pair<Time, Time>>> heard(songs.size());
    Time at{};
    for (std::size_t turn = 0; at < video + Time::fromSeconds(3) && joined.pieces.size() < kMaxMusicPieces; ++turn) {
        const std::size_t track = turn % songs.size();
        const SongBeats& song = songs[track];
        const std::vector<Time>& lines = bars[track];
        // Shared evenly, each takes its part of what is left, so songs that
        // cannot be cut at just the right moment do not add up to an error.
        const auto turnsLeft = std::max<std::int64_t>(count - static_cast<std::int64_t>(turn), 1);
        Time wanted = evenly ? Time{(video - at).ticks() / turnsLeft} : each;
        // The song that is playing as the video ends plays on.
        if (at + wanted + Time::fromSeconds(4) >= video) wanted = video + margin - at;
        wanted = std::max(wanted, Time::fromSeconds(2));

        const auto& beats = song.beats.beats;
        const auto levelOver = [&](Time from, Time to) {
            if (song.beats.energy.size() != beats.size()) return 0.5;
            double sum = 0;
            int n = 0;
            for (auto i = static_cast<std::size_t>(std::lower_bound(beats.begin(), beats.end(), from) - beats.begin()); i < beats.size() && beats[i] < to; ++i) {
                sum += song.beats.energy[i];
                ++n;
            }
            return n ? sum / n : 0.0;
        };
        const auto kicksIn = [&](Time line) {
            if (song.beats.parts.size() != beats.size()) return false;
            const auto i = static_cast<std::size_t>(std::lower_bound(beats.begin(), beats.end(), line) - beats.begin());
            return i > 0 && i < beats.size() && song.beats.parts[i] == analysis::MusicPart::Drop && song.beats.parts[i - 1] != analysis::MusicPart::Drop;
        };
        Time bestIn = lines.front(), bestOut = std::max(lines.back(), lines.front() + Time::fromSeconds(1));
        // No song can give more than all of itself.
        const Time target = std::max(std::min(wanted, lines.back() - lines.front()), Time::fromSeconds(1));
        double bestScore = -1e9;
        const auto choose = [&] {
            bestScore = -1e9;
            for (std::size_t a = 0; a + 1 < lines.size(); ++a) {
                // The bar line nearest the wanted length that leaves room for the fade.
                std::size_t b = a + 1;
                while (b + 1 < lines.size() && lines[b + 1] + crossfade <= song.length &&
                       (lines[b + 1] - lines[a] - wanted).seconds() <= (wanted - (lines[b] - lines[a])).seconds()) {
                    ++b;
                }
                const double length = (lines[b] - lines[a]).seconds();
                double score = levelOver(lines[a], lines[b]) + 0.5 * levelOver(lines[a], lines[std::min(a + 2, b)]) + (kicksIn(lines[a]) ? 0.4 : 0.0);
                // Too short a stretch, or one that was heard already, only when there is no other.
                score -= 3.0 * std::max(0.0, 1.0 - length / target.seconds() - 0.15);
                for (const auto& [from, to] : heard[track]) {
                    const Time shared = std::min(to, lines[b]) - std::max(from, lines[a]);
                    if (shared > Time{}) score -= 2.0 * shared.seconds() / length;
                }
                if (score > bestScore + 1e-9) bestScore = score, bestIn = lines[a], bestOut = lines[b];
            }
        };
        choose();
        // In a long video a song's turn comes again. When what is left of it
        // unheard is only scraps, it starts over instead of playing those.
        Time again{};
        for (const auto& [from, to] : heard[track]) again += std::max(Time{}, std::min(to, bestOut) - std::max(from, bestIn));
        if (!heard[track].empty() && ((bestOut - bestIn).seconds() < 0.6 * target.seconds() || again.seconds() > 0.4 * (bestOut - bestIn).seconds())) {
            heard[track].clear();
            choose();
        }
        heard[track].emplace_back(bestIn, bestOut);
        joined.pieces.push_back({track, bestIn, at, bestOut - bestIn});
        addBeats(joined.beats, song.beats, bestIn, bestOut, at, mixed && isSlow(song.beats));
        at += bestOut - bestIn;
    }
    if (joined.beats.beats.size() < 8) joined.beats = songs.front().beats;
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
