#include "core/SpeedRamp.hpp"
#include "core/VideoDescription.hpp"
#include "editor/SpotlightEditor.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cmath>
#include <map>
#include <set>

using namespace tbr;
using namespace tbr::editor;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

namespace {

Time sec(double s) { return Time::fromSecondsRounded(s); }

/// At 120 BPM a beat is half a second: 30 frames at 60 fps, a bar 120.
SpotlightOptions options120() {
    SpotlightOptions options;
    options.frameRate = rates::fps60;
    options.beats = analysis::regularGrid(120.0, Time{}, Time::fromSeconds(600));
    return options;
}

const std::vector<AutoEditSource> kSources = {{"a", nullptr, {}}, {"b", nullptr, {}}};

Spotlight oneMove(double cutSpeed, std::vector<MoveInstance> instances) {
    Spotlight spotlight;
    spotlight.character = "Kara";
    spotlight.cutSpeed = cutSpeed;
    spotlight.moves.push_back({"m1", "Rising Slash", 0.0, std::move(instances)});
    return spotlight;
}

/// The clips of the moves: everything after the intro.
std::vector<Clip> moveClips(const SpotlightResult& result) {
    std::vector<Clip> clips;
    for (const Clip& clip : result.cut.clips) {
        if (clip.timelineFrame >= result.chapters.at(1).frame) clips.push_back(clip);
    }
    return clips;
}

/// Seconds of footage a clip plays.
double travel(const Clip& clip) { return clipSourceFrames(clip, clip.durationFrames) / 60.0; }

}  // namespace

TEST_CASE("a spotlight opens cold, then the title, then the character", "[spotlight]") {
    const SpotlightResult result = spotlightEdit(oneMove(1.0, {{"a", sec(10), sec(18)}}), kSources, options120());
    REQUIRE(result.error.empty());
    // Cold open: one bar of footage.
    REQUIRE(result.cut.clips.size() > 4);
    CHECK(result.cut.clips[0].timelineFrame == 0);
    CHECK(result.cut.clips[0].durationFrames == 120);
    // Made by the editor, so made again when the moves change.
    for (const Clip& clip : result.cut.clips) CHECK(clip.id.starts_with("auto"));
    // The title slams in on the next bar line, for a bar; then the reveal for two.
    std::map<std::string, Overlay> overlays;
    for (const Overlay& o : result.cut.overlays) overlays[o.id] = o;
    REQUIRE(overlays.count("title_card"));
    CHECK(overlays["title_card"].kind == OverlayKind::TitleCard);
    CHECK(overlays["title_card"].timelineFrame == 120);
    CHECK(overlays["title_card"].durationFrames == 120);
    REQUIRE(overlays.count("character_card"));
    CHECK(overlays["character_card"].kind == OverlayKind::CharacterCard);
    CHECK(overlays["character_card"].text == "Kara");
    CHECK(overlays["character_card"].timelineFrame == 240);
    CHECK(overlays["character_card"].durationFrames == 240);
    // The first move starts on the bar after, with its name.
    REQUIRE(result.chapters.size() == 2);
    CHECK(result.chapters[0].title == "Intro");
    CHECK(result.chapters[1].title == "Rising Slash");
    CHECK(result.chapters[1].frame == 480);
    CHECK(result.cut.chapters == result.chapters);  // saved with the cut for the export
    REQUIRE(overlays.count("move_name1"));
    CHECK(overlays["move_name1"].kind == OverlayKind::MoveName);
    CHECK(overlays["move_name1"].text == "Rising Slash");
    CHECK(overlays["move_name1"].timelineFrame == 480);
    CHECK(overlays["move_name1"].durationFrames == 240);  // two bars
    // Impacts land on the title and the reveal.
    int impactsOnCards = 0;
    for (const SoundEffect& e : result.cut.soundEffects) {
        if (e.kind == SfxKind::Impact && (e.timelineFrame == 120 || e.timelineFrame == 240)) ++impactsOnCards;
    }
    CHECK(impactsOnCards == 2);
    // Clips run end to end with no gaps.
    std::int64_t frame = 0;
    for (const Clip& clip : result.cut.clips) {
        CHECK(clip.timelineFrame == frame);
        frame += clip.durationFrames;
    }
}

TEST_CASE("the cut speed sets how often a spotlight cuts", "[spotlight]") {
    // 1x: once a bar; 2x: every two beats; 4x: every beat; 0.5x: every two bars.
    for (const auto& [speed, frames] : {std::pair{1.0, 120}, std::pair{2.0, 60}, std::pair{4.0, 30}, std::pair{0.5, 240}}) {
        INFO("cut speed " << speed);
        const SpotlightResult result = spotlightEdit(oneMove(speed, {{"a", sec(0), sec(16)}}), kSources, options120());
        REQUIRE(result.error.empty());
        const std::vector<Clip> clips = moveClips(result);
        REQUIRE(clips.size() == static_cast<std::size_t>(16 * 60 / frames));
        for (const Clip& clip : clips) {
            CHECK(clip.durationFrames == frames);
            CHECK(clip.speed == Approx(1.0));
            CHECK_FALSE(clip.gameAudioMuted);
        }
    }
}

TEST_CASE("a move's own cut speed overrides the video's", "[spotlight]") {
    Spotlight spotlight = oneMove(1.0, {{"a", sec(0), sec(8)}});
    spotlight.moves[0].cutSpeed = 4.0;
    const std::vector<Clip> clips = moveClips(spotlightEdit(spotlight, kSources, options120()));
    REQUIRE(clips.size() == 16);
    CHECK(clips[0].durationFrames == 30);
}

TEST_CASE("each cut goes to the next clip and picks it up where it left off", "[spotlight]") {
    const SpotlightResult result =
        spotlightEdit(oneMove(1.0, {{"a", sec(10), sec(14)}, {"b", sec(30), sec(36)}}), kSources, options120());
    REQUIRE(result.error.empty());
    const std::vector<Clip> clips = moveClips(result);
    REQUIRE(clips.size() == 5);
    CHECK(clips[0].source == "a");
    CHECK(clips[0].sourceIn == sec(10));
    CHECK(clips[1].source == "b");
    CHECK(clips[1].sourceIn == sec(30));
    CHECK(clips[2].source == "a");
    CHECK(clips[2].sourceIn == sec(12));
    CHECK(clips[3].source == "b");
    CHECK(clips[3].sourceIn == sec(32));
    CHECK(clips[4].source == "b");  // a has played in full
    CHECK(clips[4].sourceIn == sec(34));
}

TEST_CASE("every clip of every move plays in full", "[spotlight]") {
    // Lengths that do not divide into shots, at every cut speed.
    const std::vector<MoveInstance> instances = {{"a", sec(1.3), sec(4.1)}, {"b", sec(7), sec(7.4)}, {"a", sec(20), sec(29.9)}};
    for (const double speed : {0.5, 1.0, 2.0, 4.0}) {
        INFO("cut speed " << speed);
        const SpotlightResult result = spotlightEdit(oneMove(speed, instances), kSources, options120());
        REQUIRE(result.error.empty());
        const std::vector<Clip> clips = moveClips(result);
        for (const MoveInstance& instance : instances) {
            // The instance's pieces join up from its in-point to its out-point.
            Time at = instance.in;
            double played = 0;
            for (const Clip& clip : clips) {
                if (clip.source != instance.source || clip.sourceIn < instance.in || clip.sourceIn >= instance.out) continue;
                CHECK(std::abs((clip.sourceIn - at).seconds()) < 0.02);
                played += travel(clip);
                at = clip.sourceIn + sec(travel(clip));
            }
            CHECK(played == Approx(instance.length().seconds()).margin(0.05));
        }
        // Each cut is on a beat; the move fills whole bars.
        for (const Clip& clip : clips) CHECK(clip.timelineFrame % 30 == 0);
        CHECK(result.cut.bodyFrames() % 120 == 0);
        // Slow and fast motion stay in range; sound follows only normal speed.
        for (const Clip& clip : clips) {
            CHECK(clip.speed >= 0.1);
            CHECK(clip.speed <= 1.3);
            CHECK(clip.gameAudioMuted == (std::abs(clip.speed - 1.0) > 0.03));
        }
    }
}

TEST_CASE("every move starts on a bar line, in order, with a transition", "[spotlight]") {
    Spotlight spotlight = oneMove(2.0, {{"a", sec(0), sec(3.3)}});
    spotlight.moves.push_back({"m2", "", 0.0, {{"b", sec(5), sec(6)}}});
    spotlight.moves.push_back({"m3", "Finisher", 4.0, {{"a", sec(40), sec(45.7)}}});
    const SpotlightResult result = spotlightEdit(spotlight, kSources, options120());
    REQUIRE(result.error.empty());
    REQUIRE(result.chapters.size() == 4);
    CHECK(result.chapters[2].title == "Move 2");  // unnamed moves are numbered
    CHECK(result.chapters[3].title == "Finisher");
    for (std::size_t i = 1; i < result.chapters.size(); ++i) {
        CHECK(result.chapters[i].frame % 120 == 0);
        if (i > 1) CHECK(result.chapters[i].frame > result.chapters[i - 1].frame);
        const Clip* clip = result.cut.clipAt(result.chapters[i].frame);
        REQUIRE(clip);
        CHECK(clip->timelineFrame == result.chapters[i].frame);
        CHECK(clip->transition.type != TransitionType::Cut);
    }
    // The first and last names are larger.
    for (const Overlay& o : result.cut.overlays) {
        if (o.id == "move_name1" || o.id == "move_name3") CHECK(o.scale > 1.0);
        if (o.id == "move_name2") CHECK(o.scale == 1.0);
    }
}

TEST_CASE("with beat sync off, clips play whole at normal speed", "[spotlight]") {
    Spotlight spotlight = oneMove(1.0, {{"a", sec(0), sec(3.3)}, {"b", sec(10), sec(11.5)}});
    spotlight.beatSync = false;
    spotlight.moves.push_back({"m2", "Next", 0.0, {{"a", sec(50), sec(52)}}});
    const SpotlightResult result = spotlightEdit(spotlight, kSources, options120());
    REQUIRE(result.error.empty());
    const std::vector<Clip> clips = moveClips(result);
    REQUIRE(clips.size() == 3);
    CHECK(clips[0].durationFrames == 198);
    CHECK(clips[0].speed == 1.0);
    CHECK(clips[1].timelineFrame == 480 + 198);
    // The move's last clip runs on in slow motion to the next bar line.
    CHECK(travel(clips[1]) == Approx(1.5).margin(0.02));
    CHECK(result.chapters[2].frame % 120 == 0);
    CHECK(clips[2].timelineFrame == result.chapters[2].frame);
}

TEST_CASE("a clip shorter than its shot is held with slow motion", "[spotlight]") {
    const std::vector<Clip> clips = moveClips(spotlightEdit(oneMove(1.0, {{"a", sec(5), sec(5.5)}}), kSources, options120()));
    REQUIRE(clips.size() == 1);
    CHECK(clips[0].durationFrames == 120);
    CHECK(clips[0].speed == Approx(0.25));
    CHECK(clips[0].gameAudioMuted);
}

TEST_CASE("the same seed makes the same spotlight", "[spotlight]") {
    Spotlight spotlight = oneMove(2.0, {{"a", sec(0), sec(9)}, {"b", sec(3), sec(4)}});
    for (int i = 0; i < 6; ++i) spotlight.moves.push_back({"x" + std::to_string(i), "", 0.0, {{"a", sec(20 + i), sec(22 + i)}}});
    SpotlightOptions options = options120();
    options.seed = 7;
    const SpotlightResult a = spotlightEdit(spotlight, kSources, options);
    const SpotlightResult b = spotlightEdit(spotlight, kSources, options);
    CHECK(a.cut == b.cut);
}

TEST_CASE("spotlight mistakes are explained", "[spotlight]") {
    CHECK_THAT(spotlightEdit(Spotlight{}, kSources, options120()).error, ContainsSubstring("add a move"));
    CHECK_THAT(spotlightEdit(oneMove(1.0, {{"zzz", sec(0), sec(1)}}), kSources, options120()).error, ContainsSubstring("not in the project"));
}

TEST_CASE("a spotlight longer than its music says so", "[spotlight]") {
    SpotlightOptions options = options120();
    options.musicLength = Time::fromSeconds(10);
    const SpotlightResult result = spotlightEdit(oneMove(1.0, {{"a", sec(0), sec(30)}}), kSources, options);
    REQUIRE(result.error.empty());
    REQUIRE_FALSE(result.notes.empty());
    CHECK_THAT(result.notes[0], ContainsSubstring("longer than the music"));
}

TEST_CASE("a long spotlight keeps its cuts on the beat past the end of the music's grid", "[spotlight]") {
    SpotlightOptions options = options120();
    options.beats = analysis::regularGrid(120.0, Time{}, Time::fromSeconds(30));  // a short song
    Spotlight spotlight;
    for (int i = 0; i < 20; ++i) spotlight.moves.push_back({"m" + std::to_string(i), "", 0.0, {{"a", sec(i * 20), sec(i * 20 + 12)}}});
    const SpotlightResult result = spotlightEdit(spotlight, kSources, options);
    REQUIRE(result.error.empty());
    CHECK(result.cut.bodyFrames() / 60 >= 240);  // four minutes and more
    for (const Clip& clip : result.cut.clips) CHECK(clip.timelineFrame % 30 == 0);
}

TEST_CASE("chapters are written the way YouTube reads them", "[spotlight]") {
    const Rate rate = rates::fps60;
    CHECK(youtubeChapters({{"Intro", 0}, {"Slash", 60 * 12}, {"Too soon", 60 * 15}, {"Finisher", 60 * 75}}, rate) ==
          "0:00 Intro\n0:12 Slash\n1:15 Finisher\n");
    CHECK(youtubeChapters({{"Intro", 0}, {"Slash", 60 * 12}}, rate).empty());
    CHECK(youtubeChapters({{"Intro", 0}, {"A", 60 * 600}, {"B", 60 * 3725}}, rate) == "0:00 Intro\n10:00 A\n1:02:05 B\n");
}

TEST_CASE("intensity picks the effects; the look picks how names arrive", "[spotlight]") {
    Spotlight spotlight;
    for (int i = 0; i < 12; ++i) spotlight.moves.push_back({"m" + std::to_string(i), "", 0.0, {{"a", sec(i * 20), sec(i * 20 + 10)}}});
    const auto transitions = [&](Intensity intensity, bool insideMoves) {
        spotlight.intensity = intensity;
        const SpotlightResult result = spotlightEdit(spotlight, kSources, options120());
        std::set<std::int64_t> starts;
        for (const Chapter& c : result.chapters) starts.insert(c.frame);
        std::set<TransitionType> seen;
        for (const Clip& clip : result.cut.clips) {
            if (clip.transition.type == TransitionType::Cut) continue;
            if (insideMoves != (starts.count(clip.timelineFrame) == 0)) continue;
            seen.insert(clip.transition.type);
        }
        return seen;
    };
    for (const TransitionType t : transitions(Intensity::Calm, false)) {
        CHECK((t == TransitionType::Flash || t == TransitionType::ZoomPunch || t == TransitionType::SlashWipe || t == TransitionType::ColorFlash ||
               t == TransitionType::Shutter));
    }
    CHECK(transitions(Intensity::Calm, true).empty());
    CHECK(transitions(Intensity::Punchy, true).empty());
    const auto wildInside = transitions(Intensity::Wild, true);
    CHECK_FALSE(wildInside.empty());
    for (const TransitionType t : wildInside) CHECK((t == TransitionType::Shake || t == TransitionType::RgbSplit));

    for (const auto& [look, animation] : {std::pair{SpotlightLook::Clean, TextAnimation::Rise}, std::pair{SpotlightLook::Metal, TextAnimation::Slam},
                                          std::pair{SpotlightLook::Arcade, TextAnimation::Glitch}}) {
        spotlight.look = look;
        for (const Overlay& o : spotlightEdit(spotlight, kSources, options120()).cut.overlays) {
            if (o.kind == OverlayKind::MoveName) CHECK(o.animation == animation);
        }
    }
}
