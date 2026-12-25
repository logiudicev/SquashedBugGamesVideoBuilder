// Joining songs on bar lines: where each piece starts and ends, that the beat
// grid runs on without a stumble, and that the last song loops.

#include "editor/MusicPlan.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>

using namespace tbr;
using namespace tbr::editor;

namespace {

/// A song at `bpm` lasting `seconds`, its first downbeat on beat `firstDownbeat`,
/// the first beat at `offset` seconds.
SongBeats song(double bpm, double seconds, int firstDownbeat = 0, double offset = 0.0) {
    SongBeats out;
    out.length = Time::fromSecondsRounded(seconds);
    out.beats.bpm = bpm;
    out.beats.confidence = 0.9;
    out.beats.firstDownbeat = firstDownbeat;
    for (double t = offset; t < seconds; t += 60.0 / bpm) {
        out.beats.beats.push_back(Time::fromSecondsRounded(t));
        out.beats.energy.push_back(0.5f);
    }
    return out;
}

double secs(Time t) { return t.seconds(); }

}  // namespace

TEST_CASE("two songs join on a bar line of the first and a downbeat of the second", "[music]") {
    // 120 BPM: a bar is 2 s. The first song is 61 s long; with half a second
    // kept for the crossfade its last usable bar line is at 60 s.
    const std::vector<SongBeats> songs{song(120, 61.0), song(100, 90.0, 1, 0.3)};
    const JoinedMusic joined = joinMusic(songs, Time::fromSecondsRounded(0.5), Time::fromSeconds(100));
    REQUIRE(joined.pieces.size() == 2);
    CHECK(joined.pieces[0].track == 0);
    CHECK(joined.pieces[0].sourceIn == Time{});
    CHECK(joined.pieces[0].at == Time{});
    CHECK(std::fabs(secs(joined.pieces[0].length) - 60.0) < 0.01);
    // The second song starts on its first downbeat: beat 1, at 0.3 + 0.6 s.
    CHECK(joined.pieces[1].track == 1);
    CHECK(std::fabs(secs(joined.pieces[1].sourceIn) - 0.9) < 0.01);
    CHECK(joined.pieces[1].at == joined.pieces[0].end());
    CHECK(joined.length >= Time::fromSeconds(100));

    // The joined grid: 120 beats of the first song, then the second's from its downbeat.
    REQUIRE(joined.beats.beats.size() > 120);
    CHECK(std::fabs(secs(joined.beats.beats[119]) - 59.5) < 0.01);
    CHECK(std::fabs(secs(joined.beats.beats[120]) - 60.0) < 0.01);
    CHECK(joined.beats.isDownbeat(120));
    // At 100 BPM beside a faster song it has its half beats too.
    CHECK(std::fabs(secs(joined.beats.beats[121]) - 60.3) < 0.01);
    CHECK(std::fabs(secs(joined.beats.beats[122]) - 60.6) < 0.01);
    for (std::size_t i = 1; i < joined.beats.beats.size(); ++i) CHECK(joined.beats.beats[i] > joined.beats.beats[i - 1]);
    CHECK(joined.beats.energy.size() == joined.beats.beats.size());
}

TEST_CASE("the last song loops from its first downbeat until the music is long enough", "[music]") {
    // One 30 s song at 120 BPM, first downbeat on beat 2 (at 1 s); five minutes wanted.
    const std::vector<SongBeats> songs{song(120, 30.0, 2)};
    const JoinedMusic joined = joinMusic(songs, Time::fromSecondsRounded(0.5), Time::fromSeconds(300));
    REQUIRE(joined.pieces.size() >= 10);
    CHECK(joined.length >= Time::fromSeconds(300));
    for (std::size_t i = 1; i < joined.pieces.size(); ++i) {
        CHECK(joined.pieces[i].track == 0);
        CHECK(std::fabs(secs(joined.pieces[i].sourceIn) - 1.0) < 0.01);
        CHECK(joined.pieces[i].at == joined.pieces[i - 1].end());
        // Each loop ends on a bar line and leaves room for the fade.
        const double end = secs(joined.pieces[i].sourceIn + joined.pieces[i].length);
        if (i + 1 < joined.pieces.size()) {
            CHECK(end <= 29.5 + 1e-6);
            CHECK(std::fabs(std::fmod(end - 1.0, 2.0)) < 0.01);
        }
    }
    // Downbeats stay downbeats across every loop.
    for (const MusicPiece& piece : joined.pieces) {
        if (piece.at == Time{}) continue;
        const auto found = std::find(joined.beats.beats.begin(), joined.beats.beats.end(), piece.at);
        REQUIRE(found != joined.beats.beats.end());
        CHECK(joined.beats.isDownbeat(static_cast<std::size_t>(found - joined.beats.beats.begin())));
    }
}

TEST_CASE("a plan is trimmed to the video and recognized as plain", "[music]") {
    const std::vector<SongBeats> songs{song(120, 30.0)};
    JoinedMusic joined = joinMusic(songs, Time::fromSecondsRounded(0.5), Time::fromSeconds(120));
    REQUIRE(joined.pieces.size() > 2);
    std::vector<MusicPiece> plan = joined.pieces;
    trimMusicPlan(plan, Time::fromSeconds(20));
    REQUIRE(plan.size() == 1);
    CHECK(isPlainPlan(plan));
    plan = joined.pieces;
    trimMusicPlan(plan, Time::fromSeconds(40));
    CHECK(plan.size() == 2);
    CHECK_FALSE(isPlainPlan(plan));
    CHECK(isPlainPlan({}));
}

TEST_CASE("a song with no beat is joined in two-second steps", "[music]") {
    SongBeats quiet;
    quiet.length = Time::fromSeconds(9);
    const JoinedMusic joined = joinMusic({quiet}, Time::fromSecondsRounded(0.5), Time::fromSeconds(30));
    REQUIRE(joined.pieces.size() >= 2);
    CHECK(joined.pieces[0].length == Time::fromSeconds(8));
    CHECK(joined.length >= Time::fromSeconds(30));
    CHECK(joinMusic({}, Time{}, Time::fromSeconds(10)).pieces.empty());
}

TEST_CASE("songs share a video evenly, each with its strongest stretch", "[music][mix]") {
    // Four songs of three minutes at different tempi, quiet but for one loud half minute that kicks in at 60, 80, 100 and 120 s.
    std::vector<SongBeats> songs;
    const double bpms[] = {120, 90, 150, 100};
    for (int k = 0; k < 4; ++k) {
        SongBeats s = song(bpms[k], 180.0, k % 4, 0.2 * k);
        const double loud = 60.0 + 20.0 * k;
        for (std::size_t i = 0; i < s.beats.beats.size(); ++i) {
            const double t = s.beats.beats[i].seconds();
            const bool on = t >= loud && t < loud + 30.0;
            s.beats.energy[i] = on ? 0.9f : 0.3f;
            s.beats.parts.push_back(on ? analysis::MusicPart::Drop : analysis::MusicPart::Steady);
        }
        songs.push_back(std::move(s));
    }
    const Time fade = Time::fromSecondsRounded(0.5), video = Time::fromSeconds(64);
    const JoinedMusic even = mixMusic(songs, fade, video, Time::fromSeconds(-1));
    REQUIRE(even.pieces.size() == 4);  // every song once, and none comes back for the last moment
    CHECK(even.length > video);
    for (std::size_t k = 0; k < 4; ++k) {
        INFO("song " << k);
        const MusicPiece& piece = even.pieces[k];
        CHECK(piece.track == k);
        CHECK(std::fabs(secs(piece.at) - 16.0 * static_cast<double>(k)) < 2.6);
        CHECK(secs(piece.sourceIn) > 58.0 + 20.0 * static_cast<double>(k));
        CHECK(secs(piece.sourceIn + piece.length) < 93.0 + 20.0 * static_cast<double>(k));
        if (k > 0) CHECK(piece.at == even.pieces[k - 1].end());
    }
    for (std::size_t i = 1; i < even.beats.beats.size(); ++i) CHECK(even.beats.beats[i] > even.beats.beats[i - 1]);
    CHECK(even.beats.energy.size() == even.beats.beats.size());
    CHECK(even.beats.parts.size() == even.beats.beats.size());
    // Every eight seconds: round and round, each time with a stretch not heard yet.
    const JoinedMusic quick = mixMusic(songs, fade, video, Time::fromSeconds(8));
    REQUIRE(quick.pieces.size() >= 7);
    CHECK(quick.pieces[4].track == 0);
    const bool apart = quick.pieces[4].sourceIn >= quick.pieces[0].sourceIn + quick.pieces[0].length || quick.pieces[4].sourceIn + quick.pieces[4].length <= quick.pieces[0].sourceIn;
    CHECK(apart);
    // Songs too short for their share, or with no beat, still fill the video.
    for (const JoinedMusic& odd : {mixMusic({song(120, 9.0), song(120, 7.0)}, fade, video, Time{}), mixMusic({SongBeats{{}, Time::fromSeconds(20)}, song(100, 60.0)}, fade, video, Time{})}) {
        CHECK(odd.length >= video);
        for (const MusicPiece& piece : odd.pieces) CHECK(piece.length > Time{});
    }
}

TEST_CASE("slow and fast songs keep a pace of their own, whichever comes first", "[music][mix]") {
    for (const bool slowFirst : {false, true}) {
        const SongBeats slow = song(80, 120.0), fast = song(140, 120.0);
        const std::vector<SongBeats> songs = slowFirst ? std::vector{slow, fast} : std::vector{fast, slow};
        for (const JoinedMusic& joined : {mixMusic(songs, Time::fromSecondsRounded(0.5), Time::fromSeconds(60), Time{}),
                                          joinMusic(songs, Time::fromSecondsRounded(0.5), Time::fromSeconds(200))}) {
            INFO("slow first: " << slowFirst);
            // The editor doubles a grid under 110 BPM as a whole: not this one.
            CHECK(joined.beats.bpm >= 110.0);
            REQUIRE(joined.beats.energy.size() == joined.beats.beats.size());
            REQUIRE(joined.beats.busy.size() == joined.beats.beats.size());
            REQUIRE(joined.beats.parts.size() == joined.beats.beats.size());
            // The slow song is cut on its half beats (160), the fast one on its beats.
            for (std::size_t i = 1; i < joined.beats.beats.size(); ++i) {
                const Time before = joined.beats.beats[i - 1], beat = joined.beats.beats[i];
                std::size_t piece = 0;
                while (piece + 1 < joined.pieces.size() && joined.pieces[piece + 1].at <= before) ++piece;
                const bool isSlowPiece = (joined.pieces[piece].track == 0) == slowFirst;
                if (piece + 1 < joined.pieces.size() && beat >= joined.pieces[piece + 1].at) continue;  // across the change
                CHECK(std::fabs(secs(beat - before) - (isSlowPiece ? 60.0 / 160.0 : 60.0 / 140.0)) < 0.002);
            }
        }
    }
}

TEST_CASE("in a video longer than all the songs, they come round again whole, without their silent endings", "[music][length]") {
    // Three songs of about four minutes that fade out and end in silence.
    std::vector<SongBeats> songs;
    for (const double bpm : {140.0, 120.0, 150.0}) {
        SongBeats song;
        song.length = Time::fromSeconds(240);
        song.beats = analysis::regularGrid(bpm, Time::fromSecondsRounded(0.5), song.length);
        song.beats.energy.assign(song.beats.beats.size(), 0.7f);
        for (std::size_t i = 0; i < song.beats.beats.size(); ++i) {
            if (song.beats.beats[i] >= Time::fromSeconds(228)) song.beats.energy[i] = 0.02f;
        }
        songs.push_back(song);
    }
    const Time video = Time::fromSeconds(3600);
    for (const double each : {0.0, 45.0}) {
        INFO("each " << each);
        const JoinedMusic joined = mixMusic(songs, Time::fromSecondsRounded(0.5), video, Time::fromSecondsRounded(each));
        REQUIRE(joined.length >= video);
        for (std::size_t i = 0; i < joined.pieces.size(); ++i) {
            const MusicPiece& piece = joined.pieces[i];
            INFO("piece " << i << ": song " << piece.track << " from " << piece.sourceIn.seconds() << " for " << piece.length.seconds() << " s");
            CHECK((piece.sourceIn + piece.length).seconds() <= 230.0);  // never into the silence
            if (i + 1 < joined.pieces.size()) CHECK(piece.length.seconds() >= (each > 0.0 ? 30.0 : 180.0));
        }
    }
}
