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
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>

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

TEST_CASE("a shot's blow and freeze follow a new start, and a freeze cut away is gone, not silent", "[edit][ripple][impact]") {
    Edited t;
    {
        // The third shot's blow is where its freeze is: frame 20.
        Cut cut = t.session.cut();
        cut.clips[2].hitFrame = 20;
        REQUIRE(t.session.applyAutoEdit(cut, Time{}, 1, {}));
    }
    const Rate rate = t.session.project().frameRate;
    const auto third = [&]() -> const Clip& { return t.session.cut().clips[2]; };
    const Cut asItWas = t.session.cut();
    // Starting 10 frames later in the footage: the blow is 10 frames sooner in the shot, and so are freeze and boom.
    REQUIRE(t.session.trimClip("auto3", Time::fromSeconds(20) + rate.timeOf(10), 50, true));
    CHECK(third().hitFrame == 10);
    CHECK(third().impact.atFrame == 10);
    CHECK(t.effect("fx1") == 130);
    // Back again in the same drag: as it was.
    REQUIRE(t.session.trimClip("auto3", Time::fromSeconds(20), 60, true));
    CHECK(third().hitFrame == 20);
    CHECK(third().impact.atFrame == 20);
    CHECK(t.effect("fx1") == 140);
    CHECK(t.session.cut().soundEffects == asItWas.soundEffects);  // in the same order, too
    CHECK(t.session.cut().overlays == asItWas.overlays);
    t.session.endGesture();
    // Started after the blow and let go, then started earlier again in another go: the blow is where it was.
    REQUIRE(t.session.setClipImpact("auto3", ImpactFrame{}));
    REQUIRE(t.session.trimClip("auto3", Time::fromSeconds(20) + rate.timeOf(30), 30));
    CHECK(hitPlace(third().hitFrame) == -10);
    {
        const ProjectLoadResult saved = parseProject(projectToJson(t.session.project(), "/tmp"), "/tmp");
        REQUIRE(saved.ok());
        CHECK(saved.project->cuts[0].clips[2].hitFrame == third().hitFrame);
    }
    REQUIRE(t.session.trimClip("auto3", Time::fromSeconds(20) + rate.timeOf(5), 55));
    CHECK(third().hitFrame == 15);
    for (int i = 0; i < 3; ++i) t.session.undo();
    REQUIRE(third().impact.enabled);
    REQUIRE(third().hitFrame == 20);
    // Cut short of the freeze and let go: no freeze and no boom, and making the shot longer later brings no silent freeze.
    REQUIRE(t.session.trimClip("auto3", Time::fromSeconds(20), 15));
    CHECK_FALSE(third().impact.enabled);
    CHECK(t.effect("fx1") == -1);
    CHECK(third().hitFrame >= third().durationFrames);  // the blow is past the end: the shot's sound stays low
    REQUIRE(t.session.trimClip("auto3", Time::fromSeconds(20), 60));
    CHECK_FALSE(third().impact.enabled);
    CHECK(t.effect("fx1") == -1);
    CHECK(validateProject(t.session.project()).empty());
}

TEST_CASE("what reaches past the shots keeps reaching past them, and a bar that ends with them still does", "[edit][ripple]") {
    Edited t;
    const std::int64_t total = t.session.cut().totalFrames(), body = t.session.cut().bodyFrames();
    {
        Cut cut = t.session.cut();
        Overlay bar;
        bar.id = "progress";
        bar.kind = OverlayKind::ProgressBar;
        bar.timelineFrame = 30;
        bar.durationFrames = body - 30;  // from after the opening to the last shot's end
        cut.overlays.push_back(bar);
        REQUIRE(t.session.applyAutoEdit(cut, Time{}, 1, {}));
    }
    // A watermark over everything, the end card too.
    Overlay mark;
    mark.id = t.session.addPictureOverlay("/pictures/watermark.png", 0, total);
    REQUIRE_FALSE(mark.id.empty());
    const auto find = [&](const std::string& id) {
        return *std::find_if(t.session.cut().overlays.begin(), t.session.cut().overlays.end(), [&](const Overlay& o) { return o.id == id; });
    };
    REQUIRE(t.session.trimClip("auto4", Time::fromSeconds(30), 100));  // 40 frames longer
    CHECK(find(mark.id).durationFrames == total + 40);
    CHECK(find("progress").endFrame() == t.session.cut().bodyFrames());
    REQUIRE(t.session.trimClip("auto4", Time::fromSeconds(30), 30));   // and 30 shorter than it was
    CHECK(find(mark.id).durationFrames == total - 30);
    CHECK(find("progress").endFrame() == t.session.cut().bodyFrames());
}

TEST_CASE("a mute the user chose is kept; one the speed or slow motion caused goes with it", "[edit][sfx]") {
    Edited t;
    const auto clipAt = [&](std::size_t i) -> const Clip& { return t.session.cut().clips[i]; };
    const auto reloaded = [&]() {
        const ProjectLoadResult saved = parseProject(projectToJson(t.session.project(), "/tmp"), "/tmp");
        REQUIRE(saved.ok());
        return saved.project->cuts[0].clips;
    };
    // Muted by hand, then slow motion on and off: still muted.
    REQUIRE(t.session.setClipAudio("auto1", -12.0, true));
    REQUIRE(t.session.setClipRamp("auto1", defaultRamp(60)));
    CHECK(reloaded() == t.session.cut().clips);
    REQUIRE(t.session.setClipRamp("auto1", SpeedRamp{}));
    CHECK(clipAt(0).gameAudioMuted);
    // Not muted, slow motion on (muted for it) and off: heard again. Through a save, and a change of the slow motion, too.
    REQUIRE(t.session.setClipRamp("auto2", defaultRamp(60)));
    CHECK(clipAt(1).gameAudioMuted);
    CHECK(reloaded() == t.session.cut().clips);
    SpeedRamp tuned = clipAt(1).ramp;
    tuned.slowSpeed = 0.3;
    REQUIRE(t.session.setClipRamp("auto2", tuned, true));
    REQUIRE(t.session.setClipRamp("auto2", SpeedRamp{}));
    CHECK_FALSE(clipAt(1).gameAudioMuted);
    // The Speed slider dragged away from 1x and back in one go: nothing changed.
    REQUIRE(t.session.setClipSpeed("auto3", 1.2, true));
    CHECK(clipAt(2).gameAudioMuted);
    REQUIRE(t.session.setClipSpeed("auto3", 1.0, true));
    CHECK_FALSE(clipAt(2).gameAudioMuted);
    // Let go at another speed, and set back later: heard again too.
    REQUIRE(t.session.setClipSpeed("auto3", 0.5));
    t.session.endGesture();
    CHECK(clipAt(2).gameAudioMuted);
    CHECK(reloaded() == t.session.cut().clips);
    REQUIRE(t.session.setClipSpeed("auto3", 1.0));
    CHECK_FALSE(clipAt(2).gameAudioMuted);
    // Slowed and in slow motion: heard only when both are gone.
    REQUIRE(t.session.setClipSpeed("auto4", 0.5));
    REQUIRE(t.session.setClipRamp("auto4", defaultRamp(60)));
    REQUIRE(t.session.setClipSpeed("auto4", 1.0));
    CHECK(clipAt(3).gameAudioMuted);
    REQUIRE(t.session.setClipRamp("auto4", SpeedRamp{}));
    CHECK_FALSE(clipAt(3).gameAudioMuted);
    // Muted for its speed, then un-muted and muted again by hand: that mute is the user's, and stays.
    REQUIRE(t.session.setClipSpeed("auto4", 0.5));
    REQUIRE(t.session.setClipAudio("auto4", 0.0, false));
    REQUIRE(t.session.setClipAudio("auto4", 0.0, true));
    REQUIRE(t.session.setClipSpeed("auto4", 1.0));
    CHECK(clipAt(3).gameAudioMuted);
    // A dev log's picture is muted because the voice is a sound of its own: neither slow motion nor speed un-mutes it.
    EditSession log;
    const std::string id = log.addSource("/captures/talk.mp4");
    REQUIRE(log.setMode(ProjectMode::DevLog));
    const std::string shot = log.appendClip(id, Time{}, 120);
    REQUIRE(log.setClipAudio(shot, -12.0, true));
    REQUIRE(log.setClipRamp(shot, defaultRamp(120)));
    REQUIRE(log.setClipRamp(shot, SpeedRamp{}));
    CHECK(log.cut().clips[0].gameAudioMuted);
    REQUIRE(log.setClipSpeed(shot, 0.5));
    REQUIRE(log.setClipSpeed(shot, 1.0));
    CHECK(log.cut().clips[0].gameAudioMuted);
    // A project from before this was kept: a muted clip in slow motion was muted for it.
    Project old = t.session.project();
    old.cuts[0].clips[0].ramp = defaultRamp(60);
    old.cuts[0].clips[0].gameAudioMuted = true;
    std::string text = projectToJson(old, "/tmp");
    const std::string key = "\"muted_for_speed\": false";
    REQUIRE(text.find(key) != std::string::npos);
    text.replace(text.find(key), key.size(), "\"was_muted_for_speed\": 0");
    const ProjectLoadResult before = parseProject(text, "/tmp");
    REQUIRE(before.ok());
    CHECK(before.project->cuts[0].clips[0].mutedForSpeed);
}

TEST_CASE("a dev log's held card gets no voice when it is made longer", "[edit][ripple][devlog]") {
    EditSession session;
    const std::string id = session.addSource("/captures/talk.mp4");
    REQUIRE(session.setMode(ProjectMode::DevLog));
    DevLog log = session.project().devlog;
    log.recording = id;
    REQUIRE(session.setDevLog(log));
    Cut cut = session.cut();
    // A card held on one picture of the recording (a tenth of the speed, no voice), then a talking shot.
    Clip card;
    card.id = "auto1";
    card.source = id;
    card.sourceIn = Time::fromSeconds(9);
    card.durationFrames = 30;
    card.speed = 0.1;
    card.gameAudioMuted = true;
    Clip talk = card;
    talk.id = "auto2";
    talk.sourceIn = Time::fromSeconds(10);
    talk.timelineFrame = 30;
    talk.durationFrames = 120;
    talk.speed = 1.0;
    cut.clips = {card, talk};
    AudioClip voice;
    voice.id = "voice1";
    voice.file = session.project().sources.front().file;
    voice.sourceIn = talk.sourceIn;
    voice.timelineFrame = 30;
    voice.durationFrames = 120;
    cut.audioClips = {voice};
    REQUIRE(session.applyAutoEdit(cut, Time{}, 1, {}));
    REQUIRE(session.trimClip("auto1", Time::fromSeconds(9), 200));
    REQUIRE(session.cut().audioClips.size() == 1);
    CHECK(session.cut().audioClips[0].timelineFrame == 200);  // it moved along, and nothing was put under the card
    CHECK(session.cut().audioClips[0].durationFrames == 120);
}

TEST_CASE("the shots changed by hand can be handed back in one step", "[edit][keep]") {
    Edited t;
    REQUIRE(t.session.trimClip("auto2", Time::fromSeconds(11), 50));
    REQUIRE(t.session.cut().handEdited);
    REQUIRE(t.session.releaseClips());
    CHECK_FALSE(t.session.cut().handEdited);
    for (const Clip& clip : t.session.cut().clips) CHECK_FALSE(clip.locked);
    CHECK(t.session.cut().clips[1].durationFrames == 50);  // the shots are as they are until the edit is made again
    t.session.undo();
    CHECK(t.session.cut().clips[1].locked);
    REQUIRE(t.session.releaseClips());
    CHECK_FALSE(t.session.releaseClips());  // nothing left to hand back
}

TEST_CASE("a boom the user adjusted is still its freeze's: it moves with it, and stays if the freeze goes", "[edit][ripple][impact]") {
    Edited t;
    const Rate rate = t.session.project().frameRate;
    // The freeze's boom turned down by hand: it is the user's own from then on.
    SoundEffect boom = *std::find_if(t.session.cut().soundEffects.begin(), t.session.cut().soundEffects.end(), [](const SoundEffect& e) { return e.id == "fx1"; });
    boom.gainDb = -9.0;
    REQUIRE(t.session.updateSoundEffect(boom));
    t.session.endGesture();
    // The shot starts 10 frames later in the footage: the freeze is 10 frames sooner, and the boom is on it.
    REQUIRE(t.session.trimClip("auto3", Time::fromSeconds(20) + rate.timeOf(10), 50));
    CHECK(t.session.cut().clips[2].impact.atFrame == 10);
    CHECK(t.effect("fx1") == 130);
    t.session.endGesture();
    // Cut short of the freeze: the freeze goes, the user's own sound is left to them.
    REQUIRE(t.session.trimClip("auto3", Time::fromSeconds(20) + rate.timeOf(10), 5));
    CHECK_FALSE(t.session.cut().clips[2].impact.enabled);
    CHECK(t.effect("fx1") >= 0);
}

TEST_CASE("the blow and the freeze follow a new start at any speed and through slow motion", "[edit][ripple][impact]") {
    const auto third = [](Edited& t) -> const Clip& { return t.session.cut().clips[2]; };
    {
        // Half speed: 10 frames of footage are 20 frames of the shot.
        Edited t;
        const Rate rate = t.session.project().frameRate;
        {
            Cut cut = t.session.cut();
            cut.clips[2].speed = 0.5;
            cut.clips[2].hitFrame = 20;
            REQUIRE(t.session.applyAutoEdit(cut, Time{}, 1, {}));
        }
        REQUIRE(t.session.trimClip("auto3", Time::fromSeconds(20) + rate.timeOf(5), 60));
        CHECK(third(t).impact.atFrame == 10);  // the picture: 5 frames of footage are 10 of the shot
        CHECK(t.effect("fx1") == 130);
        CHECK(third(t).hitFrame == 15);        // the shot's own sound plays at normal speed: 5 frames sooner
    }
    {
        // A speed the mute counts as normal (1.02) is normal here too.
        Edited t;
        const Rate rate = t.session.project().frameRate;
        {
            Cut cut = t.session.cut();
            cut.clips[2].speed = 1.02;
            cut.clips[2].hitFrame = 40;
            REQUIRE(t.session.applyAutoEdit(cut, Time{}, 1, {}));
        }
        REQUIRE(t.session.trimClip("auto3", Time::fromSeconds(20) + rate.timeOf(10), 50));
        CHECK(third(t).hitFrame == 30);
        CHECK(third(t).impact.atFrame == 10);
    }
    {
        // Slow motion: the blow stays on its moment of the footage, wherever that falls in the ramp.
        Edited t;
        const Rate rate = t.session.project().frameRate;
        {
            Cut cut = t.session.cut();
            cut.clips[2].impact = {};
            cut.clips[2].ramp = defaultRamp(60);
            cut.clips[2].hitFrame = 40;
            cut.soundEffects.erase(cut.soundEffects.begin());
            REQUIRE(t.session.applyAutoEdit(cut, Time{}, 1, {}));
        }
        // A freeze placed by hand in the slow part, with its boom.
        REQUIRE(t.session.setClipImpact("auto3", ImpactFrame{true, 30, 6, 1.0}));
        t.session.endGesture();
        const Clip was = third(t);
        const double moment = clipSourceAt(was, 30);  // frames of footage from the old start
        REQUIRE(t.session.trimClip("auto3", Time::fromSeconds(20) + rate.timeOf(6), 60));
        REQUIRE(third(t).impact.enabled);
        const std::int64_t at = third(t).impact.atFrame;
        CHECK(std::abs(clipSourceAt(third(t), at) - (moment - 6.0)) <= 0.76);  // within half a step of the fastest part
        CHECK(at != 30);
        // Its boom is on it.
        const auto& effects = t.session.cut().soundEffects;
        CHECK(std::any_of(effects.begin(), effects.end(), [&](const SoundEffect& e) { return e.kind == SfxKind::Impact && e.timelineFrame == third(t).timelineFrame + at; }));
        // Where the blow is heard moves by the six frames, whatever the picture does.
        CHECK(third(t).hitFrame == 34);
    }
}

TEST_CASE("a freeze placed by hand marks the blow: trimmed away, the shot's sound still stays low", "[edit][ripple][impact]") {
    Edited t;
    REQUIRE(t.session.cut().clips[2].hitFrame == -1);  // the automatic edit found no blow; the freeze at frame 20 is all there is
    REQUIRE(t.session.trimClip("auto3", Time::fromSeconds(20), 12, true));
    CHECK_FALSE(t.session.cut().clips[2].impact.enabled);
    CHECK(hitPlace(t.session.cut().clips[2].hitFrame) == 20);  // past the end: the renderer keeps the shot low
    // Dragged back in the same go: as it was, freeze and all, and the blow not known again.
    REQUIRE(t.session.trimClip("auto3", Time::fromSeconds(20), 60, true));
    CHECK(t.session.cut().clips[2].impact.enabled);
    CHECK(t.session.cut().clips[2].hitFrame == -1);
}

TEST_CASE("a watermark and a badge on the end card stay where they are when the edit is made again or trimmed", "[edit][keep][ripple]") {
    Edited t;
    const std::int64_t body = t.session.cut().bodyFrames(), total = t.session.cut().totalFrames();
    REQUIRE(total > body + 60);
    const auto find = [&](const std::string& id) {
        return *std::find_if(t.session.cut().overlays.begin(), t.session.cut().overlays.end(), [&](const Overlay& o) { return o.id == id; });
    };
    const std::string mark = t.session.addPictureOverlay("/pictures/watermark.png", 0, total);          // over everything
    const std::string late = t.session.addPictureOverlay("/pictures/small-print.png", 50, total - 50);  // from after the studio card to the very end
    const std::string badge = t.session.addPictureOverlay("/pictures/badge.png", body + 20, 40);        // on the end card
    const std::string inside = t.session.addPictureOverlay("/pictures/sticker.png", 100, 60);           // inside the shots
    REQUIRE_FALSE(badge.empty());
    // The edit made again, 30 frames shorter: each is where it was, measured from the end of the shots.
    Cut again = t.session.cut();
    again.overlays.clear();
    again.clips.back().durationFrames -= 30;
    REQUIRE(t.session.applyAutoEdit(again, Time{}, 2, {}));
    const std::int64_t shorter = t.session.cut().bodyFrames();
    REQUIRE(shorter == body - 30);
    CHECK(find(mark).timelineFrame == 0);
    CHECK(find(mark).endFrame() == t.session.cut().totalFrames());
    CHECK(find(late).timelineFrame == 50);
    CHECK(find(late).endFrame() == t.session.cut().totalFrames());
    CHECK(find(badge).timelineFrame == shorter + 20);
    CHECK(find(badge).durationFrames == 40);
    CHECK(find(inside).timelineFrame == 100);
    CHECK(find(inside).durationFrames == 60);
    // A shot made 40 frames longer by hand: the same.
    REQUIRE(t.session.trimClip("auto4", Time::fromSeconds(30), t.session.cut().clips[3].durationFrames + 40));
    CHECK(find(mark).endFrame() == t.session.cut().totalFrames());
    CHECK(find(late).timelineFrame == 50);
    CHECK(find(late).endFrame() == t.session.cut().totalFrames());
    CHECK(find(badge).timelineFrame == shorter + 40 + 20);
    CHECK(find(badge).durationFrames == 40);
    CHECK(validateProject(t.session.project()).empty());
    // A text that only runs a little past the last shot keeps its length and its overrun, whatever is trimmed:
    // another shot made shorter (it is not clipped to the shots), then the last shot made longer (it is not stretched).
    const std::int64_t bodyNow = t.session.cut().bodyFrames();
    const std::string tail = t.session.addTextOverlay("OUT NOW", bodyNow - 30, 50);
    REQUIRE_FALSE(tail.empty());
    REQUIRE(t.session.trimClip("auto2", Time::fromSeconds(10), t.session.cut().clips[1].durationFrames - 10));
    CHECK(find(tail).durationFrames == 50);
    CHECK(find(tail).endFrame() == t.session.cut().bodyFrames() + 20);
    REQUIRE(t.session.trimClip("auto4", Time::fromSeconds(30), t.session.cut().clips[3].durationFrames + 20));
    CHECK(find(tail).durationFrames == 50);
    // And when shots change places, what reached the very end is not stretched over the whole video.
    const std::int64_t lateLength = find(late).durationFrames;
    REQUIRE(t.session.moveClip("auto1", 3));
    CHECK(find(late).durationFrames <= lateLength);
    CHECK(validateProject(t.session.project()).empty());
}

TEST_CASE("a dev log from before 0.8.1 with a shot in slow motion keeps that shot muted", "[edit][sfx][devlog]") {
    EditSession log;
    const std::string id = log.addSource("/captures/talk.mp4");
    REQUIRE(log.setMode(ProjectMode::DevLog));
    const std::string shot = log.appendClip(id, Time{}, 120);
    REQUIRE(log.setClipAudio(shot, -12.0, true));
    REQUIRE(log.setClipRamp(shot, defaultRamp(120)));
    // As 0.8.0 wrote it: no note of why the clip is muted.
    std::string text = projectToJson(log.project(), "/tmp");
    const std::string key = "\"muted_for_speed\": false";
    REQUIRE(text.find(key) != std::string::npos);
    text.replace(text.find(key), key.size(), "\"was_muted_for_speed\": 0");
    const ProjectLoadResult old = parseProject(text, "/tmp");
    REQUIRE(old.ok());
    REQUIRE(old.project->mode == ProjectMode::DevLog);
    CHECK(old.project->cuts[0].clips[0].gameAudioMuted);
    CHECK_FALSE(old.project->cuts[0].clips[0].mutedForSpeed);  // the voice is a sound of its own: the picture stays muted
}

TEST_CASE("without an end card, a text that runs a little past the last shot keeps its length", "[edit][keep][ripple]") {
    Edited t;
    EndCard off = t.session.cut().endCard;
    off.enabled = false;
    REQUIRE(t.session.setEndCard(off));
    const std::int64_t body = t.session.cut().bodyFrames();
    REQUIRE(t.session.cut().totalFrames() == body);
    const auto find = [&](const std::string& id) {
        return *std::find_if(t.session.cut().overlays.begin(), t.session.cut().overlays.end(), [&](const Overlay& o) { return o.id == id; });
    };
    // "Add text" at the playhead near the end gives a text that overruns the video a little.
    const std::string text = t.session.addTextOverlay("OUT NOW", body - 20, 40);
    const std::string mark = t.session.addPictureOverlay("/pictures/watermark.png", 0, body);
    REQUIRE_FALSE(text.empty());
    // The last shot dragged much longer, then a little shorter than it was: the text is as long as it was, the watermark covers the video.
    REQUIRE(t.session.trimClip("auto4", Time::fromSeconds(30), 200, true));
    CHECK(find(text).durationFrames == 40);
    CHECK(find(mark).endFrame() == t.session.cut().bodyFrames());
    REQUIRE(t.session.trimClip("auto4", Time::fromSeconds(30), 50, true));
    CHECK(find(text).durationFrames == 40);
    CHECK(find(mark).endFrame() == t.session.cut().bodyFrames());
    t.session.endGesture();
    // The edit made again, twice as long.
    Cut again = t.session.cut();
    again.overlays.clear();
    again.clips.back().durationFrames += body;
    REQUIRE(t.session.applyAutoEdit(again, Time{}, 2, {}));
    CHECK(find(text).durationFrames == 40);
}

TEST_CASE("words over the last seconds and the end card stay over the last seconds when the edit is made longer", "[edit][keep]") {
    Edited t;
    const std::int64_t body = t.session.cut().bodyFrames(), total = t.session.cut().totalFrames();
    const auto find = [&](const std::string& id) {
        return *std::find_if(t.session.cut().overlays.begin(), t.session.cut().overlays.end(), [&](const Overlay& o) { return o.id == id; });
    };
    const std::string call = t.session.addTextOverlay("WISHLIST NOW", body - 40, total - body + 40);
    const std::string mark = t.session.addPictureOverlay("/pictures/watermark.png", 50, total - 50);
    REQUIRE_FALSE(call.empty());
    Cut again = t.session.cut();
    again.overlays.clear();
    again.clips.back().durationFrames += 3 * body;
    REQUIRE(t.session.applyAutoEdit(again, Time{}, 2, {}));
    const std::int64_t longer = t.session.cut().bodyFrames();
    REQUIRE(longer == 4 * body);
    CHECK(find(call).timelineFrame == longer - 40);
    CHECK(find(call).endFrame() == t.session.cut().totalFrames());
    // A watermark keeps its start and still reaches the very end.
    CHECK(find(mark).timelineFrame == 50);
    CHECK(find(mark).endFrame() == t.session.cut().totalFrames());
}

TEST_CASE("a badge on the end card keeps its length while the card is off, and fits a shorter card", "[edit][keep]") {
    Edited t;
    const std::int64_t body = t.session.cut().bodyFrames();
    const auto find = [&](const std::string& id) {
        return *std::find_if(t.session.cut().overlays.begin(), t.session.cut().overlays.end(), [&](const Overlay& o) { return o.id == id; });
    };
    const std::string badge = t.session.addPictureOverlay("/pictures/badge.png", body + 60, 90);
    REQUIRE_FALSE(badge.empty());
    EndCard card = t.session.cut().endCard;
    card.enabled = false;
    REQUIRE(t.session.setEndCard(card));
    Cut again = t.session.cut();
    again.overlays.clear();
    again.clips.back().durationFrames += 100;
    REQUIRE(t.session.applyAutoEdit(again, Time{}, 2, {}));
    const std::int64_t longer = t.session.cut().bodyFrames();
    CHECK(find(badge).timelineFrame == longer + 60);
    CHECK(find(badge).durationFrames == 90);
    CHECK(validateProject(t.session.project()).empty());
    // The card back, but only 60 frames of it: the badge is there for all of them.
    card.enabled = true;
    card.durationFrames = 60;
    REQUIRE(t.session.setEndCard(card));
    again = t.session.cut();
    again.overlays.clear();
    REQUIRE(t.session.applyAutoEdit(again, Time{}, 3, {}));
    CHECK(find(badge).timelineFrame == longer);
    CHECK(find(badge).durationFrames == 60);
}

TEST_CASE("the crop's path stays on the hero when a shot is given another start", "[edit][framing]") {
    Edited t;
    const Rate rate = t.session.project().frameRate;
    {
        // The hero walks from the left to the right over the shot's 60 frames.
        Cut cut = t.session.cut();
        Framing framing;
        for (int k = 0; k <= 10; ++k) framing.follow.push_back(0.3 + 0.04 * k);
        framing.keys = {{12, 0.5}, {48, 0.6}};
        cut.clips[1].framing["1:1"] = framing;
        REQUIRE(t.session.applyAutoEdit(cut, Time{}, 1, {}));
    }
    const Framing before = t.session.cut().clips[1].framing.at("1:1");
    REQUIRE(t.session.trimClip("auto2", Time::fromSeconds(10) + rate.timeOf(24), 36, true));
    const Framing after = t.session.cut().clips[1].framing.at("1:1");
    // Each moment of the footage is framed as it was.
    for (const std::size_t k : {0u, 2u, 6u}) CHECK(std::abs(after.follow[k] - before.follow[k + 4]) < 1e-9);
    REQUIRE(after.keys.size() == 1);
    CHECK(after.keys[0] == FramingKey{24, 0.6});
    // Dragged back: exactly as it was.
    REQUIRE(t.session.trimClip("auto2", Time::fromSeconds(10), 60, true));
    CHECK(t.session.cut().clips[1].framing.at("1:1") == before);
    CHECK(validateProject(t.session.project()).empty());
}

TEST_CASE("a song keeps its credit when the list changes around it", "[edit][music][credit]") {
    Edited t;
    REQUIRE(t.session.setMusic("/music/one.wav", 0.0, Time{}));
    REQUIRE(t.session.setMoreMusic({"/music/two.wav", "/music/three.wav"}));
    REQUIRE(t.session.setSongCredit(2, {true, "Three", "Band", ""}));
    CHECK_FALSE(t.session.setSongCredit(3, {true, "None", "", ""}));
    REQUIRE(t.session.setMoreMusic({"/music/three.wav", "/music/two.wav", "/music/four.wav"}));
    CHECK(creditFor(t.session.project(), 1).title == "Three");
    CHECK(creditFor(t.session.project(), 2).title == songTitleFromFile("two.wav"));
    REQUIRE(t.session.setMoreMusic({"/music/three.wav"}));
    CHECK(creditFor(t.session.project(), 1).title == "Three");
    t.session.undo();
    t.session.undo();
    CHECK(creditFor(t.session.project(), 2).title == "Three");
}
