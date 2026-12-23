// What the user made must survive what the user does next: sounds and texts
// stay on their shots, undo takes back one thing at a time, and whatever can
// be saved can be opened.

#include "core/Captions.hpp"
#include "core/EditSession.hpp"
#include "core/PathText.hpp"
#include "core/Relink.hpp"
#include "core/SpeedRamp.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>

using namespace tbr;
namespace fs = std::filesystem;

namespace {

/// Four shots of 60 frames, a hit in the third, a whoosh at the fourth, the
/// end card's impact, a callout over the third and a card at the very start.
struct Edited {
    EditSession session;
    std::string source;
    Edited() {
        source = session.addSource("/captures/fight.mp4");
        Cut cut = session.cut();
        for (int i = 0; i < 4; ++i) {
            Clip clip;
            clip.id = "auto" + std::to_string(i + 1);
            clip.source = source;
            clip.sourceIn = Time::fromSeconds(10 * i);
            clip.timelineFrame = i * 60;
            clip.durationFrames = 60;
            cut.clips.push_back(clip);
        }
        cut.clips[2].impact = {true, 20, 8, 1.0};
        cut.soundEffects = {{"fx1", SfxKind::Impact, 140, -4.0, false}, {"fx2", SfxKind::Whoosh, 180, -4.0, false}, {"fx3", SfxKind::Impact, 240, -2.0, false}};
        Overlay card, callout;
        card.id = "studio_card";
        card.kind = OverlayKind::StudioCard;
        card.durationFrames = 50;
        callout.id = "callout1";
        callout.text = "BRUTAL";
        callout.timelineFrame = 130;
        callout.durationFrames = 40;
        cut.overlays = {card, callout};
        cut.endCard.enabled = true;
        REQUIRE(session.applyAutoEdit(cut, Time{}, 1, {}));
    }
    std::int64_t effect(const std::string& id) const {
        for (const SoundEffect& e : session.cut().soundEffects) {
            if (e.id == id) return e.timelineFrame;
        }
        return -1;
    }
    std::int64_t overlay(const std::string& id) const {
        for (const Overlay& o : session.cut().overlays) {
            if (o.id == id) return o.timelineFrame;
        }
        return -1;
    }
};

fs::path freshDir(const char* name) {
    const fs::path dir = fs::temp_directory_path() / (std::string(name) + std::to_string(std::rand()));
    fs::create_directories(dir);
    return dir;
}

}  // namespace

TEST_CASE("sounds and texts stay on their shots when a shot is trimmed, removed or moved", "[edit][ripple]") {
    SECTION("trimmed") {
        Edited t;
        REQUIRE(t.session.trimClip("auto2", Time::fromSeconds(10), 40));
        CHECK(t.effect("fx1") == 120);
        CHECK(t.effect("fx2") == 160);
        CHECK(t.effect("fx3") == 220);  // still on the end card
        CHECK(t.overlay("callout1") == 110);
        CHECK(t.overlay("studio_card") == 0);
        // Dragging on, shorter than the hit and back again, loses nothing.
        REQUIRE(t.session.trimClip("auto3", Time::fromSeconds(20), 10, true));
        CHECK(t.effect("fx1") == -1);
        REQUIRE(t.session.trimClip("auto3", Time::fromSeconds(20), 60, true));
        CHECK(t.effect("fx1") == 120);
        CHECK(t.effect("fx2") == 160);
    }
    SECTION("removed") {
        Edited t;
        REQUIRE(t.session.removeClip("auto2"));
        CHECK(t.effect("fx1") == 80);
        CHECK(t.effect("fx2") == 120);
        CHECK(t.effect("fx3") == 180);
        // A removed shot's own hit goes with it; its text stays, where it was.
        REQUIRE(t.session.removeClip("auto3"));
        CHECK(t.effect("fx1") == -1);
        CHECK(t.effect("fx2") == 60);
        CHECK(t.overlay("callout1") == 60);
        // The opening card opens the video whatever the first shot is.
        REQUIRE(t.session.removeClip("auto1"));
        CHECK(t.overlay("studio_card") == 0);
        CHECK(validateProject(t.session.project()).empty());
        t.session.undo();
        t.session.undo();
        t.session.undo();
        CHECK(t.effect("fx1") == 140);
    }
    SECTION("moved") {
        Edited t;
        REQUIRE(t.session.moveClip("auto3", 0));
        CHECK(t.effect("fx1") == 20);
        CHECK(t.effect("fx2") == 180);
        CHECK(t.overlay("callout1") == 10);
        CHECK(t.overlay("studio_card") == 0);
    }
}

TEST_CASE("a transition fits the shots it is left between, and the first shot has none", "[edit][ripple]") {
    Edited t;
    REQUIRE(t.session.setClipTransition("auto2", TransitionType::WhipLeft, 30));
    REQUIRE(t.effect("fx1") == 140);
    REQUIRE(t.session.trimClip("auto2", Time::fromSeconds(10), 12, true));
    CHECK(t.session.cut().clips[1].transition.frames == 12);
    REQUIRE(t.session.trimClip("auto2", Time::fromSeconds(10), 60, true));
    CHECK(t.session.cut().clips[1].transition.frames == 30);  // the same drag, back again
    REQUIRE(t.session.removeClip("auto1"));
    CHECK(t.session.cut().clips[0].transition.type == TransitionType::Cut);
    for (const SoundEffect& e : t.session.cut().soundEffects) CHECK(e.timelineFrame != 0);  // nor its whoosh
}

TEST_CASE("a dev log's voice stays with its picture when a piece is trimmed or removed", "[edit][ripple][devlog]") {
    EditSession session;
    const std::string id = session.addSource("/captures/talk.mp4");
    REQUIRE(session.setMode(ProjectMode::DevLog));
    DevLog log = session.project().devlog;
    log.recording = id;
    REQUIRE(session.setDevLog(log));
    Cut cut = session.cut();
    for (int i = 0; i < 3; ++i) {
        Clip clip;
        clip.id = "auto" + std::to_string(i + 1);
        clip.source = id;
        clip.sourceIn = Time::fromSeconds(10 * i);
        clip.timelineFrame = i * 120;
        clip.durationFrames = 120;
        cut.clips.push_back(clip);
        AudioClip voice;
        voice.id = "voice" + std::to_string(i + 1);
        voice.file = session.project().sources.front().file;
        voice.sourceIn = clip.sourceIn;
        voice.timelineFrame = clip.timelineFrame;
        voice.durationFrames = 120;
        cut.audioClips.push_back(voice);
    }
    REQUIRE(session.applyAutoEdit(cut, Time{}, 1, {}));
    // Every frame of voice must come from the same moment of the recording as its picture.
    const auto inSync = [&] {
        const Rate rate = session.project().frameRate;
        std::int64_t heard = 0;
        for (const AudioClip& voice : session.cut().audioClips) {
            for (std::int64_t f = voice.timelineFrame; f < voice.endFrame(); ++f) {
                const Clip* picture = session.cut().clipAt(f);
                if (!picture) return false;
                if (picture->sourceIn + rate.timeOf(f - picture->timelineFrame) != voice.sourceIn + rate.timeOf(f - voice.timelineFrame)) return false;
                ++heard;
            }
        }
        return heard == session.cut().bodyFrames();
    };
    REQUIRE(inSync());
    REQUIRE(session.trimClip("auto1", Time{}, 90));  // the end cut off
    CHECK(inSync());
    REQUIRE(session.trimClip("auto2", Time::fromSecondsRounded(10.5), 90));  // the start cut off
    CHECK(inSync());
    REQUIRE(session.trimClip("auto2", Time::fromSeconds(10), 130));  // and made longer than it was
    CHECK(inSync());
    REQUIRE(session.moveClip("auto3", 0));
    CHECK(inSync());
    REQUIRE(session.removeClip("auto1"));
    CHECK(inSync());
    CHECK(validateProject(session.project()).empty());
}

TEST_CASE("one undo takes back one gesture: another shot, text or sound is another step", "[edit][undo]") {
    Edited t;
    for (const std::int64_t frames : {55, 50, 45}) REQUIRE(t.session.trimClip("auto1", Time{}, frames, true));
    for (const std::int64_t frames : {50, 40}) REQUIRE(t.session.trimClip("auto2", Time::fromSeconds(10), frames, true));
    t.session.undo();
    CHECK(t.session.cut().clips[0].durationFrames == 45);
    CHECK(t.session.cut().clips[1].durationFrames == 60);
    t.session.undo();
    CHECK(t.session.cut().clips[0].durationFrames == 60);

    // Letting go of the mouse ends the gesture, even on the same shot.
    REQUIRE(t.session.trimClip("auto1", Time{}, 50, true));
    t.session.endGesture();
    REQUIRE(t.session.trimClip("auto1", Time{}, 40, true));
    t.session.undo();
    CHECK(t.session.cut().clips[0].durationFrames == 50);
}

TEST_CASE("whatever can be saved can be opened again", "[edit][save]") {
    const fs::path dir = freshDir("tbr_reopen_");
    Edited t;
    // Values no slider offers but a typed number can reach are refused at once.
    Overlay text = t.session.cut().overlays[1];
    text.scale = 12.0;
    CHECK_FALSE(t.session.updateOverlay(text));
    CHECK_FALSE(t.session.setClipAudio("auto1", 40.0, false));
    CHECK_FALSE(t.session.setMusic("/music/song.wav", 30.0, Time{}));
    EditChoices choices = t.session.project().edit;
    choices.transitionLength = 3.0;
    CHECK_FALSE(t.session.setEditChoices(choices));
    REQUIRE_FALSE(t.session.saveAs(dir / "a.tbrproj"));
    CHECK(loadProject(dir / "a.tbrproj").ok());

    // Files already saved that way open, with the value brought into range.
    std::string json = projectToJson(t.session.project(), dir);
    const std::string was = "\"scale\": 1.0";
    REQUIRE(json.find(was) != std::string::npos);
    json.replace(json.find(was), was.size(), "\"scale\": 12.0");
    const ProjectLoadResult loaded = parseProject(json, dir);
    INFO(loaded.error);
    REQUIRE(loaded.ok());
    CHECK(loaded.project->cuts[0].overlays[0].scale == 10.0);
    fs::remove_all(dir);
}

TEST_CASE("each cut comes back with its own opening and its own songs", "[edit][save]") {
    Edited t;
    REQUIRE(t.session.setMusic("/music/one.wav", 0.0, Time{}));
    REQUIRE(t.session.setMoreMusic({"/music/two.wav"}));
    REQUIRE_FALSE(t.session.addCut("Plain", true).empty());
    t.session.selectCut(0);
    EditChoices choices = t.session.project().edit;
    choices.opening = 1;
    REQUIRE(t.session.setEditChoices(choices));
    REQUIRE(t.session.applyAutoEdit(t.session.cut(), Time{}, 1, {{0, Time{}, Time{}, Time::fromSeconds(30)}, {1, Time{}, Time::fromSeconds(30), Time::fromSeconds(30)}}));
    const ProjectLoadResult again = parseProject(projectToJson(t.session.project(), "/tmp"), "/tmp");
    REQUIRE(again.ok());
    CHECK(again.project->cuts[0].timing.opening == 1);
    CHECK(again.project->cuts[1].timing.opening == 0);
    CHECK(again.project->cuts[0].timing.musicPlan.size() == 2);
    CHECK(again.project->cuts[1].timing.musicPlan.empty());
}

TEST_CASE("text that is not UTF-8 can neither crash nor block a save", "[edit][save][captions]") {
    const fs::path dir = freshDir("tbr_bytes_");
    {
        std::ofstream out(dir / "ansi.srt", std::ios::binary);
        out << "1\n00:00:00,000 --> 00:00:02,000\nI don\x92t caf\xE9\n";
    }
    std::vector<CaptionWord> words;
    REQUIRE(readSubtitleWords(dir / "ansi.srt", words).empty());
    REQUIRE(words.size() == 3);
    CHECK(words[1].text == "don\xE2\x80\x99t");
    CHECK(words[2].text == "caf\xC3\xA9");
    // Even a stray byte that gets in some other way must not stop a save.
    Edited t;
    REQUIRE_FALSE(t.session.addTextOverlay("bad \x92 byte", 0, 30).empty());
    CHECK_FALSE(t.session.saveAs(dir / "b.tbrproj"));
    CHECK(loadProject(dir / "b.tbrproj").ok());
    fs::remove_all(dir);
}

TEST_CASE("a new song leaves no cut on the old one, and songs can be removed with several cuts", "[edit][music]") {
    Edited t;
    REQUIRE(t.session.setMusic("/music/one.wav", 0.0, Time::fromSeconds(100)));
    REQUIRE(t.session.setMoreMusic({"/music/two.wav"}));
    const std::vector<MusicPiece> plan = {{0, Time{}, Time{}, Time::fromSeconds(30)}, {1, Time{}, Time::fromSeconds(30), Time::fromSeconds(30)}};
    REQUIRE(t.session.applyAutoEdit(t.session.cut(), Time::fromSeconds(20), 1, plan));
    REQUIRE_FALSE(t.session.addCut("Copy", true).empty());
    REQUIRE(t.session.project().cuts[0].timing.musicPlan.size() == 2);
    CHECK(t.session.setMoreMusic({}));
    for (const Cut& cut : t.session.project().cuts) CHECK(cut.timing.musicPlan.empty());
    CHECK(t.session.setMusic("/music/short.wav", 0.0, Time{}));
    for (const Cut& cut : t.session.project().cuts) CHECK(cut.timing.musicIn == Time{});
    CHECK(t.session.setMusic({}, 0.0, Time{}));
    CHECK(t.session.project().music.empty());
}

TEST_CASE("finding moved files re-points everything it says it found", "[edit][relink]") {
    const fs::path dir = freshDir("tbr_moved_");
    for (const char* name : {"talk.mp4", "voice.wav", "pic.png", "boom.wav", "hero.png"}) std::ofstream(dir / name) << "x";
    EditSession session;
    const fs::path old = dir / "gone";
    const std::string id = session.addSource(old / "talk.mp4");
    REQUIRE_FALSE(session.appendClip(id, Time{}, 60).empty());
    REQUIRE_FALSE(session.addAudioClip(old / "voice.wav", 0, 30).empty());
    REQUIRE_FALSE(session.addPictureOverlay(old / "pic.png", 0, 30).empty());
    REQUIRE(session.addSound(SfxKind::Impact, old / "boom.wav"));
    Spotlight spot = session.project().spotlight;
    spot.portrait = old / "hero.png";
    REQUIRE(session.setSpotlight(spot));
    DevLog log = session.project().devlog;
    log.recording = id;
    log.wordsFrom = session.project().sources.front().file;
    REQUIRE(session.setDevLog(log));
    const RelinkResult result = session.relink({dir});
    CHECK(result.stillMissing.empty());
    CHECK(missingFiles(session.project()).empty());
    CHECK(session.project().spotlight.portrait == dir / "hero.png");
    CHECK(session.project().devlog.wordsFrom == session.project().sources.front().file);
    fs::remove_all(dir);
}

TEST_CASE("a transition's and a freeze's sound follow the change", "[edit][sfx]") {
    Edited t;
    // A whip becomes a flash: its whoosh becomes an impact.
    REQUIRE(t.session.setClipTransition("auto4", TransitionType::WhipLeft));
    REQUIRE(t.session.setClipTransition("auto4", TransitionType::Flash));
    const auto at = [&](std::int64_t frame) {
        std::vector<SfxKind> kinds;
        for (const SoundEffect& e : t.session.cut().soundEffects) {
            if (e.timelineFrame == frame) kinds.push_back(e.kind);
        }
        return kinds;
    };
    CHECK(at(180) == std::vector<SfxKind>{SfxKind::Impact});
    REQUIRE(t.session.setClipTransition("auto4", TransitionType::Cut));
    CHECK(at(180).empty());

    // The freeze takes its boom along, and gives it up when it goes.
    REQUIRE(t.session.setClipImpact("auto3", {true, 30, 8, 1.0}));
    CHECK(at(140).empty());
    CHECK(at(150) == std::vector<SfxKind>{SfxKind::Impact});
    REQUIRE(t.session.setClipImpact("auto3", {}));
    CHECK(at(150).empty());
    // One added by hand is heard.
    REQUIRE(t.session.setClipImpact("auto1", {true, 10, 8, 1.0}));
    CHECK(at(10) == std::vector<SfxKind>{SfxKind::Impact});
    CHECK(validateProject(t.session.project()).empty());
}

TEST_CASE("a shot changed by hand is the user's, and a new edit keeps it", "[edit][keep]") {
    Edited t;
    CHECK_FALSE(t.session.cut().handEdited);
    REQUIRE(t.session.trimClip("auto2", Time::fromSeconds(11), 50));
    CHECK(t.session.cut().clips[1].locked);
    CHECK_FALSE(t.session.cut().clips[0].locked);
    CHECK(t.session.cut().handEdited);
    // It survives a save, and a new edit starts clean.
    const ProjectLoadResult again = parseProject(projectToJson(t.session.project(), "/tmp"), "/tmp");
    REQUIRE(again.ok());
    CHECK(again.project->cuts[0].handEdited);
    Cut fresh = t.session.cut();
    fresh.handEdited = false;
    REQUIRE(t.session.applyAutoEdit(fresh, Time{}, 2, {}));
    CHECK_FALSE(t.session.cut().handEdited);
    // Taking a shot out counts too: nothing may quietly put it back.
    REQUIRE(t.session.removeClip("auto1"));
    CHECK(t.session.cut().handEdited);
}

TEST_CASE("how an effect moves, where a shot's blow is and the hits-only choice survive a save", "[edit][save][sfx]") {
    Edited t;
    SoundEffect whoosh = t.session.cut().soundEffects[1];
    whoosh.motion = SfxMotion::RightToLeft;
    REQUIRE(t.session.updateSoundEffect(whoosh));
    REQUIRE(t.session.setGameHitsOnly(false));
    Project project = t.session.project();
    project.cuts[0].clips[1].hitFrame = 17;
    const std::string json = projectToJson(project, "/tmp");
    CHECK(json.find("\"motion\": \"right_to_left\"") != std::string::npos);
    const ProjectLoadResult again = parseProject(json, "/tmp");
    INFO(again.error);
    REQUIRE(again.ok());
    CHECK(again.project->cuts[0] == project.cuts[0]);
    CHECK_FALSE(again.project->gameHitsOnly);
    // Left alone, none of it is written: older files and newer ones read the same.
    Edited plain;
    const std::string bare = projectToJson(plain.session.project(), "/tmp");
    CHECK(bare.find("\"motion\"") == std::string::npos);
    CHECK(bare.find("hit_frame") == std::string::npos);
    CHECK(bare.find("game_hits_only") == std::string::npos);
    // A whip to the left sounds to the left; a zoom opens outward.
    CHECK(transitionSound(TransitionType::WhipLeft)->motion == SfxMotion::RightToLeft);
    CHECK(transitionSound(TransitionType::WhipRight)->motion == SfxMotion::LeftToRight);
    CHECK(transitionSound(TransitionType::ZoomThrough)->motion == SfxMotion::Outward);
    REQUIRE(t.session.setClipTransition("auto2", TransitionType::WhipRight));
    CHECK(std::any_of(t.session.cut().soundEffects.begin(), t.session.cut().soundEffects.end(),
                      [](const SoundEffect& e) { return e.timelineFrame == 60 && e.motion == SfxMotion::LeftToRight; }));
}

TEST_CASE("a shot at another speed is muted, and slow motion gives the sound back when it goes", "[edit][sfx]") {
    Edited t;
    REQUIRE(t.session.setClipSpeed("auto1", 0.5));
    CHECK(t.session.cut().clips[0].gameAudioMuted);
    REQUIRE(t.session.setClipRamp("auto2", defaultRamp(60)));
    CHECK(t.session.cut().clips[1].gameAudioMuted);
    REQUIRE(t.session.setClipRamp("auto2", SpeedRamp{}));
    CHECK_FALSE(t.session.cut().clips[1].gameAudioMuted);
}
