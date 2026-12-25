#include "core/EditSession.hpp"
#include "core/SpeedRamp.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cstdlib>
#include <filesystem>

using namespace tbr;
namespace fs = std::filesystem;

namespace {

/// A session with one source and three clips of 60, 30 and 90 frames.
struct Three {
    EditSession session;
    std::string source, a, b, c;
    Three() {
        source = session.addSource("/captures/fight.mp4");
        a = session.appendClip(source, Time{}, 60);
        b = session.appendClip(source, Time::fromSeconds(5), 30);
        c = session.appendClip(source, Time::fromSeconds(9), 90);
    }
    std::vector<std::int64_t> starts() const {
        std::vector<std::int64_t> out;
        for (const Clip& clip : session.cut().clips) out.push_back(clip.timelineFrame);
        return out;
    }
    std::vector<std::string> order() const {
        std::vector<std::string> out;
        for (const Clip& clip : session.cut().clips) out.push_back(clip.id);
        return out;
    }
};

}  // namespace

TEST_CASE("a new session has one empty cut and nothing to undo", "[edit]") {
    EditSession session;
    CHECK(session.project().cuts.size() == 1);
    CHECK(session.cut().clips.empty());
    CHECK_FALSE(session.canUndo());
    CHECK_FALSE(session.modified());
    CHECK(validateProject(session.project()).empty());
}

TEST_CASE("clips stay end to end through every edit", "[edit]") {
    Three t;
    CHECK(t.starts() == std::vector<std::int64_t>{0, 60, 90});
    CHECK(t.session.cut().bodyFrames() == 180);

    REQUIRE(t.session.trimClip(t.a, Time::fromSeconds(1), 20));
    CHECK(t.starts() == std::vector<std::int64_t>{0, 20, 50});
    CHECK(t.session.cut().clips[0].sourceIn == Time::fromSeconds(1));

    REQUIRE(t.session.moveClip(t.c, 0));
    CHECK(t.order() == std::vector<std::string>{t.c, t.a, t.b});
    CHECK(t.starts() == std::vector<std::int64_t>{0, 90, 110});

    REQUIRE(t.session.removeClip(t.a));
    CHECK(t.order() == std::vector<std::string>{t.c, t.b});
    CHECK(t.starts() == std::vector<std::int64_t>{0, 90});
    CHECK(validateProject(t.session.project()).empty());
}

TEST_CASE("a transition is fitted to the shots on both sides of the cut", "[edit]") {
    Three t;
    REQUIRE(t.session.setClipTransition(t.b, TransitionType::WhipLeft));
    CHECK(t.session.cut().clips[1].transition == Transition{TransitionType::WhipLeft, 12});  // 0.2 s at 60 fps
    REQUIRE(t.session.setClipTransition(t.c, TransitionType::DipToBlack));
    CHECK(t.session.cut().clips[2].transition.frames == 24);
    // Shorten the middle clip: a long transition into the next one no longer fits as it was.
    REQUIRE(t.session.trimClip(t.b, Time{}, 10));
    REQUIRE(t.session.setClipTransition(t.c, TransitionType::Flash));
    CHECK(t.session.cut().clips[2].transition == Transition{TransitionType::Flash, 10});
    // The first clip has nothing to arrive from, and "cut" removes an effect.
    REQUIRE(t.session.setClipTransition(t.a, TransitionType::Glitch));
    CHECK(t.session.cut().clips[0].transition == Transition{});
    REQUIRE(t.session.setClipTransition(t.c, TransitionType::Cut));
    CHECK(t.session.cut().clips[2].transition == Transition{});
    CHECK_FALSE(t.session.setClipTransition("nope", TransitionType::Flash));
    CHECK(validateProject(t.session.project()).empty());
}

TEST_CASE("undo and redo step through every change exactly", "[edit]") {
    Three t;
    const Project before = t.session.project();
    REQUIRE(t.session.removeClip(t.b));
    const Project after = t.session.project();
    CHECK(t.session.undoLabel() == "Remove clip");

    t.session.undo();
    CHECK(t.session.project() == before);
    CHECK(t.session.redoLabel() == "Remove clip");
    t.session.redo();
    CHECK(t.session.project() == after);

    // A new edit after an undo discards the redo history.
    t.session.undo();
    REQUIRE(t.session.setClipLocked(t.a, true));
    CHECK_FALSE(t.session.canRedo());

    // Everything can be undone back to the empty project.
    while (t.session.canUndo()) t.session.undo();
    CHECK(t.session.project().sources.empty());
    CHECK(t.session.cut().clips.empty());
}

TEST_CASE("dragging a control is one undo step", "[edit]") {
    Three t;
    const Project before = t.session.project();
    for (int i = 1; i <= 50; ++i) {
        Framing framing;
        framing.centerX = i / 100.0;
        REQUIRE(t.session.setClipFraming(t.a, AspectClass::Vertical9x16, framing, true));
    }
    CHECK(t.session.cut().clips[0].framingFor(AspectClass::Vertical9x16).centerX == 0.5);
    t.session.undo();
    CHECK(t.session.project() == before);

    // A refused value in the middle of a drag keeps the drag so far.
    Framing good;
    good.centerX = 0.25;
    REQUIRE(t.session.setClipFraming(t.a, AspectClass::Vertical9x16, good, true));
    Framing bad = good;
    bad.zoom = 99.0;
    CHECK_FALSE(t.session.setClipFraming(t.a, AspectClass::Vertical9x16, bad, true));
    CHECK(t.session.cut().clips[0].framingFor(AspectClass::Vertical9x16).centerX == 0.25);
    t.session.undo();
    CHECK(t.session.project() == before);

    // A different kind of change in between starts a new step.
    REQUIRE(t.session.setClipAudio(t.a, -6.0, false, true));
    REQUIRE(t.session.setClipSpeed(t.a, 0.5, true));
    REQUIRE(t.session.setClipAudio(t.a, -3.0, false, true));
    t.session.undo();
    CHECK(t.session.cut().clips[0].gameAudioGainDb == -6.0);
    CHECK(t.session.cut().clips[0].speed == 0.5);
}

TEST_CASE("invalid edits are refused and leave no trace", "[edit]") {
    Three t;
    const Project before = t.session.project();
    const std::uint64_t revision = t.session.revision();
    CHECK_FALSE(t.session.trimClip(t.a, Time{}, 0));         // a clip needs at least one frame
    CHECK_FALSE(t.session.trimClip(t.a, Time{-5}, 10));      // before the start of the source
    CHECK_FALSE(t.session.setClipSpeed(t.a, 0.0));
    CHECK_FALSE(t.session.removeClip("no-such-clip"));
    CHECK_FALSE(t.session.moveClip(t.a, 7));
    CHECK_FALSE(t.session.setSourceOptions(t.source, false, 3.0));
    CHECK(t.session.appendClip("no-such-source", Time{}, 10).empty());
    Framing bad;
    bad.zoom = 0.2;
    CHECK_FALSE(t.session.setClipFraming(t.a, AspectClass::Square1x1, bad));
    CHECK(t.session.project() == before);
    CHECK(t.session.revision() == revision);
    CHECK(t.session.undoLabel() == "Add clip");  // nothing was recorded for the refused edits
}

TEST_CASE("footage is added once, and overlays can be added, changed and removed", "[edit]") {
    EditSession session;
    const std::string first = session.addSource("/captures/a.mp4");
    CHECK(session.addSource("/captures/a.mp4") == first);
    CHECK(session.addSource("/captures/../captures/a.mp4") == first);
    CHECK(session.project().sources.size() == 1);
    CHECK(session.addSource("/captures/b.mp4") != first);

    const std::string text = session.addTextOverlay("BRUTAL", 10, 60);
    REQUIRE_FALSE(text.empty());
    Overlay changed = session.cut().overlays[0];
    changed.text = "BRUTAL COMBAT";
    changed.anchor = Anchor::Top;
    REQUIRE(session.updateOverlay(changed));
    CHECK(session.cut().overlays[0].text == "BRUTAL COMBAT");
    changed.text.clear();
    CHECK_FALSE(session.updateOverlay(changed));  // a text overlay may not be empty
    CHECK(session.cut().overlays[0].text == "BRUTAL COMBAT");
    REQUIRE(session.removeOverlay(text));
    CHECK(session.cut().overlays.empty());
    CHECK_FALSE(session.removeOverlay(text));
}

TEST_CASE("saving, the modified flag and autosave recovery", "[edit]") {
    const fs::path dir = fs::temp_directory_path() / ("tbr_session_test_" + std::to_string(std::rand()));
    fs::create_directories(dir);
    const fs::path file = dir / "trailer.tbrproj";

    Three t;
    CHECK(t.session.modified());
    REQUIRE(t.session.save());                     // no file name yet: an error
    REQUIRE_FALSE(t.session.autosave());           // and nothing to autosave beside
    REQUIRE_FALSE(t.session.saveAs(file));
    CHECK_FALSE(t.session.modified());
    CHECK_FALSE(EditSession::newerAutosave(file));

    REQUIRE(t.session.removeClip(t.b));
    CHECK(t.session.modified());
    REQUIRE_FALSE(t.session.autosave());
    const auto recovered = EditSession::newerAutosave(file);
    REQUIRE(recovered);

    // The autosave holds the unsaved change; the project file does not.
    EditSession fromFile, fromAutosave;
    REQUIRE_FALSE(fromFile.open(file));
    REQUIRE_FALSE(fromAutosave.open(*recovered));
    CHECK(fromFile.cut().clips.size() == 3);
    CHECK(fromAutosave.cut().clips.size() == 2);
    CHECK(fromAutosave.project().sources[0].file == fromFile.project().sources[0].file);

    // Recovering opens the backup's contents as unsaved changes to the real file.
    EditSession recoveredSession;
    REQUIRE_FALSE(recoveredSession.openRecovered(file, *recovered));
    CHECK(recoveredSession.cut().clips.size() == 2);
    CHECK(recoveredSession.file() == file);
    CHECK(recoveredSession.modified());

    // Saving makes the project file current and removes the autosave.
    REQUIRE_FALSE(t.session.save());
    CHECK_FALSE(EditSession::newerAutosave(file));
    CHECK_FALSE(fs::exists(*recovered));

    // Undoing back to the saved state is still "modified" only when it differs.
    REQUIRE(t.session.setClipLocked(t.a, true));
    CHECK(t.session.modified());

    EditSession other;
    CHECK(other.open(dir / "missing.tbrproj"));
    fs::remove_all(dir);
}

TEST_CASE("overall mix levels are edited, undone and range-checked", "[session]") {
    EditSession session;
    REQUIRE(session.setMix(-6.0, 3.0));
    CHECK(session.project().gameSoundGainDb == -6.0);
    CHECK(session.project().effectsGainDb == 3.0);
    CHECK_FALSE(session.setMix(40.0, 0.0));           // out of range: refused, nothing changes
    CHECK(session.project().gameSoundGainDb == -6.0);
    session.undo();
    CHECK(session.project().gameSoundGainDb == 0.0);
    CHECK(session.project().effectsGainDb == 0.0);
}

TEST_CASE("the automatic edit's settings belong to the project: a new project starts clean", "[session]") {
    const fs::path dir = fs::temp_directory_path() / ("tbr_choices_test_" + std::to_string(std::rand()));
    fs::create_directories(dir);
    EditSession session;
    EditChoices choices;
    choices.kind = 0;
    choices.bpm = 174.0;
    choices.barShift = 2;
    choices.studioCard = false;
    REQUIRE(session.setEditChoices(choices));
    CHECK(session.modified());
    CHECK_FALSE(session.setEditChoices({5, 0.0, 0, 0.0, 0, true, true}));    // no such kind
    CHECK_FALSE(session.setEditChoices({1, 0.0, 0, 9000.0, 0, true, true})); // no such tempo
    EditChoices withDrop = session.project().edit;
    withDrop.drop = 1e9;  // no song is that long
    CHECK_FALSE(session.setEditChoices(withDrop));
    withDrop.drop = 42.5;  // the music's big moment, placed by hand
    CHECK(session.setEditChoices(withDrop));
    withDrop.drop = -1.0;  // and handed back to the program
    CHECK(session.setEditChoices(withDrop));
    EditChoices opening = session.project().edit;
    opening.opening = 3;  // there are three openings: 0, 1 and 2
    CHECK_FALSE(session.setEditChoices(opening));
    opening.opening = 2;
    opening.hookText = "LAST ONE STANDING";
    CHECK(session.setEditChoices(opening));
    CHECK(session.project().edit.hookText == "LAST ONE STANDING");
    choices = opening;  // what the project now holds
    CHECK(session.project().edit == choices);

    // Saved with the project and back when it is opened...
    REQUIRE_FALSE(session.saveAs(dir / "a.tbrproj"));
    EditSession reopened;
    REQUIRE_FALSE(reopened.open(dir / "a.tbrproj"));
    CHECK(reopened.project().edit == choices);

    // ...one undo step while a slider is dragged...
    choices.bpm = 100.0;
    REQUIRE(reopened.setEditChoices(choices, true));
    choices.bpm = 101.0;
    REQUIRE(reopened.setEditChoices(choices, true));
    reopened.undo();
    CHECK(reopened.project().edit.bpm == 174.0);

    // ...and never carried into the next project.
    reopened.newProject();
    CHECK(reopened.project().edit == EditChoices{});
    CHECK(reopened.project().musicCredit == MusicCredit{});
    CHECK(reopened.project().sources.empty());
    fs::remove_all(dir);
}

TEST_CASE("a dev log's recording gets no HUD patches", "[session][devlog]") {
    EditSession session;
    const std::string recording = session.addSource("/captures/talk.mp4");
    const std::string game = session.addSource("/captures/game.mp4");
    const EdgeTrim found{0.16, 0.0, 0.0, 0.0};
    CHECK(session.applyHudFix(found, {}, recording) == 1);
    CHECK_FALSE(session.project().findSource(recording)->trim.any());
    CHECK(session.project().findSource(game)->trim == found);
}

TEST_CASE("a HUD found automatically is hidden in every capture the user has not trimmed", "[session]") {
    EditSession session;
    const std::string a = session.addSource("/captures/a.mp4");
    const std::string b = session.addSource("/captures/b.mp4");
    const std::string c = session.addSource("/captures/c.mp4");
    const EdgeTrim mine{0.0, 0.1, 0.0, 0.0};
    REQUIRE(session.setSourceTrim(b, mine));

    const EdgeTrim found{0.16, 0.0, 0.0, 0.0};
    const std::vector<CoverRect> patches{{0.9, 0.87, 0.1, 0.09}};
    CHECK(session.applyHudFix({}, {}) == 0);  // nothing found: nothing changes
    CHECK(session.applyHudFix(found, patches) == 2);
    CHECK(session.project().findSource(a)->trim == found);
    CHECK(session.project().findSource(a)->covers == patches);
    CHECK(session.project().findSource(b)->trim == mine);  // set by hand: kept
    CHECK(session.project().findSource(b)->covers.empty());
    CHECK(session.project().findSource(c)->trim == found);
    CHECK(session.applyHudFix(found, patches) == 0);  // already done

    // One undo step for all of it.
    session.undo();
    CHECK_FALSE(session.project().findSource(a)->trim.any());
    CHECK(session.project().findSource(b)->trim == mine);
    session.redo();

    // "Show the HUD" removes every trim and patch, the user's too.
    REQUIRE(session.clearHudFix());
    for (const ProjectSource& source : session.project().sources) {
        CHECK_FALSE(source.trim.any());
        CHECK(source.covers.empty());
    }
    session.undo();
    CHECK(session.project().findSource(c)->covers == patches);
}

TEST_CASE("a project opened by a relative path knows its folder", "[edit]") {
    // Started as "tbr_studio my.tbrproj": file windows and new files need the real folder.
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "tbr_relative_open";
    std::filesystem::create_directories(dir);
    const std::filesystem::path before = std::filesystem::current_path();
    std::filesystem::current_path(dir);
    EditSession session;
    REQUIRE_FALSE(session.saveAs("relative.tbrproj"));
    CHECK(session.file().is_absolute());
    CHECK(std::filesystem::equivalent(session.file().parent_path(), dir));
    EditSession reopened;
    REQUIRE_FALSE(reopened.open("relative.tbrproj"));
    CHECK(reopened.file() == session.file());
    std::filesystem::current_path(before);
}

TEST_CASE("marks on footage are kept in time order and undo in one step", "[edit][marks]") {
    Three t;
    const std::vector<SourceMark> marks = {{MarkKind::Must, Time::fromSeconds(20), Time::fromSeconds(22)},
                                           {MarkKind::Never, Time::fromSeconds(2), Time::fromSeconds(4)}};
    REQUIRE(t.session.setSourceMarks(t.source, marks));
    const std::vector<SourceMark>& kept = t.session.project().findSource(t.source)->marks;
    REQUIRE(kept.size() == 2);
    CHECK(kept[0].kind == MarkKind::Never);
    CHECK(kept[1].kind == MarkKind::Must);
    CHECK(t.session.undoLabel() == "Mark part of the footage");
    // Refused: an unknown capture, a mark that ends before it starts, too many marks.
    CHECK_FALSE(t.session.setSourceMarks("nope", marks));
    CHECK_FALSE(t.session.setSourceMarks(t.source, {{MarkKind::Never, Time::fromSeconds(5), Time::fromSeconds(5)}}));
    CHECK_FALSE(t.session.setSourceMarks(t.source, std::vector<SourceMark>(kMaxSourceMarks + 1, {MarkKind::Never, Time{}, Time{1}})));
    CHECK(t.session.project().findSource(t.source)->marks.size() == 2);
    t.session.undo();
    CHECK(t.session.project().findSource(t.source)->marks.empty());
    t.session.redo();
    CHECK(t.session.project().findSource(t.source)->marks.size() == 2);
}

TEST_CASE("a project holds several cuts, each with its own music start and kind of edit", "[edit][cuts]") {
    Three t;
    REQUIRE(t.session.setMusic("/music/song.wav", 0.0, Time::fromSeconds(2)));
    EditChoices trailer = t.session.project().edit;
    trailer.kind = 1;
    trailer.seconds = 60.0;
    REQUIRE(t.session.setEditChoices(trailer));

    // An empty loop beside the trailer: shown at once, the trailer untouched.
    const std::string loop = t.session.addCut("Loop", false, 2, 15.0);
    REQUIRE_FALSE(loop.empty());
    REQUIRE(t.session.project().cuts.size() == 2);
    CHECK(t.session.cutIndex() == 1);
    CHECK(t.session.cut().name == "Loop");
    CHECK(t.session.cut().clips.empty());
    CHECK(t.session.project().edit.kind == 2);
    CHECK(t.session.project().edit.seconds == 15.0);
    CHECK(t.session.project().musicIn == Time::fromSeconds(2));  // starts where the shown cut's music did

    // Its own music start; the trailer keeps its own.
    REQUIRE(t.session.setMusic("/music/song.wav", 0.0, Time::fromSeconds(40)));
    REQUIRE(t.session.appendClip(t.source, Time{}, 30).size() > 0);
    t.session.selectCut(0);
    CHECK(t.session.project().musicIn == Time::fromSeconds(2));
    CHECK(t.session.project().edit.kind == 1);
    CHECK(t.session.project().edit.seconds == 60.0);
    CHECK(t.session.cut().clips.size() == 3);
    CHECK(t.session.project().timingOf(t.session.project().cuts[1]).musicIn == Time::fromSeconds(40));
    t.session.selectCut(1);
    CHECK(t.session.project().musicIn == Time::fromSeconds(40));
    CHECK(t.session.cut().clips.size() == 1);

    // A copy takes the clips and the timing of the cut shown.
    const std::string copy = t.session.addCut("", true);
    CHECK(loop == "loop");  // ids come from names: they are in exported file names
    CHECK(copy == "cut");
    CHECK(t.session.addCut("Loop", false) == "loop-2");
    t.session.undo();
    CHECK(t.session.cut().name == "Cut 3");
    CHECK(t.session.cut().clips.size() == 1);
    CHECK(t.session.project().musicIn == Time::fromSeconds(40));
    CHECK(validateProject(t.session.project()).empty());

    // Rename, remove, undo.
    REQUIRE(t.session.renameCut(2, "Loop B"));
    CHECK(t.session.cut().name == "Loop B");
    REQUIRE(t.session.removeCut(2));
    CHECK(t.session.project().cuts.size() == 2);
    CHECK(t.session.cutIndex() == 1);
    t.session.undo();
    CHECK(t.session.project().cuts.size() == 3);
    CHECK(t.session.cut().name == "Loop B");
    CHECK_FALSE(t.session.renameCut(7, "nothing"));
    CHECK_FALSE(t.session.renameCut(0, ""));

    // The last cut stays, and with one cut its own timing is the project's.
    REQUIRE(t.session.removeCut(2));
    REQUIRE(t.session.removeCut(1));
    CHECK_FALSE(t.session.removeCut(0));
    CHECK(t.session.project().cuts.size() == 1);
    CHECK(t.session.project().musicIn == Time::fromSeconds(2));
    CHECK(t.session.project().cuts.front().timing == CutTiming{});
}

TEST_CASE("looking at another cut is not a change to save", "[edit][cuts]") {
    const fs::path dir = fs::temp_directory_path() / ("tbr_cuts_test_" + std::to_string(std::rand()));
    fs::create_directories(dir);
    Three t;
    REQUIRE(t.session.setMusic("/music/song.wav", 0.0, Time::fromSeconds(3)));
    t.session.addCut("Loop", false, 2, 12.0);
    REQUIRE(t.session.setMusic("/music/song.wav", 0.0, Time::fromSeconds(30)));
    REQUIRE_FALSE(t.session.saveAs(dir / "cuts.tbrproj"));
    CHECK_FALSE(t.session.modified());
    t.session.selectCut(0);
    CHECK_FALSE(t.session.modified());

    // Each cut's timing survives the file; the file's own fields are the first cut's.
    EditSession again;
    REQUIRE_FALSE(again.open(dir / "cuts.tbrproj"));
    REQUIRE(again.project().cuts.size() == 2);
    CHECK(again.cutIndex() == 0);
    CHECK(again.project().musicIn == Time::fromSeconds(3));
    again.selectCut(1);
    CHECK(again.project().musicIn == Time::fromSeconds(30));
    CHECK(again.project().edit.kind == 2);
    CHECK(again.project().edit.seconds == 12.0);
    CHECK(again.project() == [&] {
        EditSession shown;
        (void)shown.open(dir / "cuts.tbrproj");
        shown.selectCut(1);
        return shown.project();
    }());
    fs::remove_all(dir);
}

TEST_CASE("a project may hold at most kMaxCuts cuts", "[edit][cuts]") {
    EditSession session;
    while (session.project().cuts.size() < kMaxCuts) REQUIRE_FALSE(session.addCut("", false).empty());
    CHECK(session.addCut("one too many", false).empty());
    CHECK(session.project().cuts.size() == kMaxCuts);
}

TEST_CASE("areas that are not action are set on one capture or all, with undo", "[edit]") {
    Three t;
    const std::string other = t.session.addSource("/captures/boss.mp4");
    const std::vector<CoverRect> bar = {{0.0, 0.0, 1.0, 0.08}};
    REQUIRE(t.session.setSourceIgnore(t.source, bar));
    CHECK(t.session.project().findSource(t.source)->ignore == bar);
    CHECK(t.session.project().findSource(other)->ignore.empty());
    REQUIRE(t.session.setSourceIgnore("", bar));
    CHECK(t.session.project().findSource(other)->ignore == bar);
    t.session.undo();
    CHECK(t.session.project().findSource(other)->ignore.empty());
    CHECK_FALSE(t.session.setSourceIgnore("nobody", bar));
    CHECK_FALSE(t.session.setSourceIgnore(t.source, std::vector<CoverRect>(kMaxCovers + 1, CoverRect{0, 0, 0.1, 0.1})));
}

TEST_CASE("a project nobody has named takes the name it is first saved under", "[session]") {
    const fs::path dir = fs::temp_directory_path() / ("tbr_name_test_" + std::to_string(std::rand()));
    fs::create_directories(dir);
    EditSession session;
    REQUIRE(session.project().name == Project{}.name);
    REQUIRE_FALSE(session.saveAs(dir / "Kart Chaos launch.tbrproj"));
    CHECK(session.project().name == "Kart Chaos launch");
    CHECK_FALSE(session.modified());
    EditSession reopened;
    REQUIRE_FALSE(reopened.open(dir / "Kart Chaos launch.tbrproj"));
    CHECK(reopened.project().name == "Kart Chaos launch");

    // A name of the user's own is kept, whatever the file is called.
    REQUIRE_FALSE(reopened.saveAs(dir / "copy.tbrproj"));
    CHECK(reopened.project().name == "Kart Chaos launch");

    // A save that fails leaves the name as it was.
    EditSession other;
    CHECK(other.saveAs(dir / "no such folder" / "x.tbrproj").has_value());
    CHECK(other.project().name == Project{}.name);
    fs::remove_all(dir);
}

TEST_CASE("a project never saved is backed up, and comes back unsaved", "[session]") {
    const fs::path dir = fs::temp_directory_path() / ("tbr_unsaved_test_" + std::to_string(std::rand()));
    const fs::path backup = dir / "settings" / "unsaved project.tbrproj";
    EditSession session;
    REQUIRE_FALSE(session.backupUnsaved(backup));
    CHECK_FALSE(fs::exists(backup));  // nothing changed: nothing written

    session.addSource(dir / "captures" / "fight.mp4");
    REQUIRE_FALSE(session.backupUnsaved(backup));
    REQUIRE(fs::exists(backup));
    fs::remove(backup);
    REQUIRE_FALSE(session.backupUnsaved(backup));
    CHECK_FALSE(fs::exists(backup));  // no change since the last backup: not written again

    session.addSource(dir / "captures" / "chase.mp4");
    REQUIRE_FALSE(session.backupUnsaved(backup));
    REQUIRE(fs::exists(backup));

    EditSession recovered;
    REQUIRE_FALSE(recovered.openUnsaved(backup));
    CHECK(recovered.file().empty());
    CHECK(recovered.modified());
    REQUIRE(recovered.project().sources.size() == 2);
    CHECK(recovered.project().sources[1].file == (dir / "captures" / "chase.mp4").lexically_normal());

    // A project with a file of its own is covered by autosave() instead.
    REQUIRE_FALSE(recovered.saveAs(dir / "kept.tbrproj"));
    fs::remove(backup);
    recovered.addSource(dir / "captures" / "third.mp4");
    REQUIRE_FALSE(recovered.backupUnsaved(backup));
    CHECK_FALSE(fs::exists(backup));
    fs::remove_all(dir);
}

TEST_CASE("a transition's length can be set, and dragging it is one undo step", "[edit]") {
    Three t;
    REQUIRE(t.session.setClipTransition(t.c, TransitionType::Shutter));
    CHECK(t.session.cut().clips[2].transition == Transition{TransitionType::Shutter, 21});  // 0.35 s at 60 fps
    REQUIRE(t.session.setClipTransition(t.c, TransitionType::Shutter, 26, true));
    REQUIRE(t.session.setClipTransition(t.c, TransitionType::Shutter, 28, true));
    CHECK(t.session.cut().clips[2].transition.frames == 28);
    // No longer than the shorter of the two shots (the middle one is 30 frames).
    REQUIRE(t.session.setClipTransition(t.c, TransitionType::Shutter, 500, true));
    CHECK(t.session.cut().clips[2].transition.frames == 30);
    t.session.undo();
    CHECK(t.session.cut().clips[2].transition == Transition{TransitionType::Shutter, 21});
    CHECK(validateProject(t.session.project()).empty());
}

TEST_CASE("texts, cards and sounds the user made or changed survive a new edit of any length", "[edit]") {
    Three t;  // 180 frames of clips
    // The automatic edit's own callout and studio card, as a first edit made them.
    Cut first = t.session.cut();
    Overlay callout;
    callout.id = "callout1";
    callout.text = "BRUTAL COMBAT";
    callout.timelineFrame = 60;
    callout.durationFrames = 40;
    Overlay card;
    card.id = "studio_card";
    card.kind = OverlayKind::StudioCard;
    card.durationFrames = 30;
    first.overlays = {callout, card};
    REQUIRE(t.session.applyAutoEdit(first, Time{}, 1, {}));

    // The user changes the callout and adds a text and a sound of their own.
    Overlay changed = t.session.cut().overlays[0];
    CHECK_FALSE(changed.locked);
    changed.scale = 1.5;
    changed.text = "BRUTAL 2.5D COMBAT";
    changed.timelineFrame = 150;
    REQUIRE(t.session.updateOverlay(changed, false));
    CHECK(t.session.cut().overlays[0].locked);  // changing it made it the user's
    const std::string own = t.session.addTextOverlay("WISHLIST", 10, 20);
    REQUIRE_FALSE(own.empty());
    const std::string sound = t.session.addSoundEffect(SfxKind::Impact, 170);
    REQUIRE_FALSE(sound.empty());

    // A new, shorter edit (100 frames) arrives with its own callout and card.
    Cut second = t.session.cut();
    second.clips.resize(2);  // 60 + 30 frames, then made 100 below
    second.clips[1].durationFrames = 40;
    second.soundEffects.clear();
    callout.text = "NEW TEXT FROM THE BRAND";
    second.overlays = {callout, card};
    REQUIRE(t.session.applyAutoEdit(second, Time{}, 2, {}));
    const Cut& cut = t.session.cut();
    REQUIRE(cut.bodyFrames() == 100);

    const auto find = [&](const std::string& id) {
        const Cut& now = t.session.cut();  // undo replaces the project, so look it up each time
        const auto it = std::find_if(now.overlays.begin(), now.overlays.end(), [&](const Overlay& o) { return o.id == id; });
        REQUIRE(it != now.overlays.end());
        return *it;
    };
    // The user's version of the callout replaced the new edit's, moved inside the shorter edit.
    const Overlay kept = find("callout1");
    CHECK(kept.text == "BRUTAL 2.5D COMBAT");
    CHECK(kept.scale == 1.5);
    CHECK(kept.durationFrames == 40);
    CHECK(kept.endFrame() == 100);
    CHECK(std::count_if(cut.overlays.begin(), cut.overlays.end(), [](const Overlay& o) { return o.id == "callout1"; }) == 1);
    // Their own text and sound are still there; the untouched card is the new edit's.
    CHECK(find(own).text == "WISHLIST");
    CHECK(find("studio_card").durationFrames == 30);
    REQUIRE(cut.soundEffects.size() == 1);
    CHECK(cut.soundEffects[0].id == sound);
    CHECK(cut.soundEffects[0].timelineFrame < cut.totalFrames());
    CHECK(validateProject(t.session.project()).empty());

    // Unticking "keep" lets the next edit redo it.
    Overlay released = find("callout1");
    released.locked = false;
    REQUIRE(t.session.updateOverlay(released, false));
    CHECK_FALSE(find("callout1").locked);
    REQUIRE(t.session.applyAutoEdit(second, Time{}, 3, {}));
    CHECK(find("callout1").text == "NEW TEXT FROM THE BRAND");

    // One undo step brings the edit before back, the user's things included.
    CHECK(t.session.undoLabel() == "Automatic edit");
    t.session.undo();
    CHECK(find("callout1").text == "BRUTAL 2.5D COMBAT");
}

TEST_CASE("a shot gets an impact frame, changes it as one undo step, and loses it", "[edit][impact]") {
    Three t;
    const std::string id = t.session.cut().clips[1].id;
    REQUIRE(t.session.setClipImpact(id, defaultImpact(10, 60.0)));
    CHECK(t.session.cut().clips[1].impact.enabled);
    CHECK(t.session.cut().clips[1].impact.atFrame == 10);
    CHECK(t.session.undoLabel() == "Change impact frame");
    // Dragging a slider is one step.
    ImpactFrame moved = t.session.cut().clips[1].impact;
    for (std::int64_t at = 11; at < 20; ++at) {
        moved.atFrame = at;
        REQUIRE(t.session.setClipImpact(id, moved, true));
    }
    t.session.undo();
    CHECK(t.session.cut().clips[1].impact.atFrame == 10);
    // Values no clip could have are refused; an unknown clip too.
    ImpactFrame bad = moved;
    bad.holdFrames = 0;
    CHECK_FALSE(t.session.setClipImpact(id, bad));
    bad = moved;
    bad.strength = 5.0;
    CHECK_FALSE(t.session.setClipImpact(id, bad));
    CHECK_FALSE(t.session.setClipImpact("no such clip", moved));
    REQUIRE(t.session.setClipImpact(id, ImpactFrame{}));
    CHECK_FALSE(t.session.cut().clips[1].impact.enabled);
    CHECK(validateProject(t.session.project()).empty());
}

TEST_CASE("each cut keeps its own opening, so three openings of one edit can sit side by side", "[session][hook]") {
    Three t;
    EditChoices choices = t.session.project().edit;
    choices.kind = 0;
    REQUIRE(t.session.setEditChoices(choices));
    // Opening B and C are copies of the cut, each with its own opening.
    REQUIRE_FALSE(t.session.addCut(t.session.cut().name + " B", true).empty());
    choices = t.session.project().edit;
    CHECK(choices.opening == 0);  // a copy starts as the cut it was copied from
    choices.opening = 1;
    REQUIRE(t.session.setEditChoices(choices));
    REQUIRE_FALSE(t.session.addCut("Teaser C", true).empty());
    choices = t.session.project().edit;
    choices.opening = 2;
    REQUIRE(t.session.setEditChoices(choices));
    REQUIRE(t.session.project().cuts.size() == 3);
    // Showing each cut shows its own opening, and it survives a save.
    for (std::size_t i = 0; i < 3; ++i) {
        t.session.selectCut(i);
        CHECK(t.session.project().edit.opening == static_cast<int>(i));
        CHECK(t.session.project().edit.kind == 0);
    }
    const fs::path dir = fs::temp_directory_path();
    const ProjectLoadResult again = parseProject(projectToJson(t.session.project(), dir), dir);
    INFO(again.error);
    REQUIRE(again.ok());
    for (std::size_t i = 0; i < 3; ++i) CHECK(again.project->cuts[i].timing.opening == static_cast<int>(i));
}

TEST_CASE("text cards are changed, added and taken out in an edit changed by hand", "[edit][textcards]") {
    Three t;
    Cut cut = t.session.cut();
    Overlay card;
    card.id = EditSession::textCardId(0);
    card.text = "ONE";
    card.timelineFrame = 5;
    card.durationFrames = 20;
    cut.overlays = {card};
    REQUIRE(t.session.applyAutoEdit(cut, Time{}, 1, {}));
    REQUIRE(t.session.moveClip(t.a, 1));  // a shot moved by hand: the edit is not made again by itself
    REQUIRE(t.session.cut().handEdited);
    const auto find = [&](std::size_t index) -> const Overlay* {
        for (const Overlay& o : t.session.cut().overlays) {
            if (o.id == EditSession::textCardId(index)) return &o;
        }
        return nullptr;
    };

    // New words are in the video at once; the automatic edit may still move the card.
    REQUIRE(t.session.setTextCardWords(0, "ONE, CHANGED"));
    REQUIRE(find(0));
    CHECK(find(0)->text == "ONE, CHANGED");
    CHECK_FALSE(find(0)->locked);
    CHECK_FALSE(t.session.setTextCardWords(0, ""));  // half way through typing: the old words stay
    CHECK(find(0)->text == "ONE, CHANGED");
    CHECK_FALSE(t.session.setTextCardWords(1, "NOT THERE"));

    // Added ones go in, clear of the others, and can be changed like any text.
    REQUIRE(t.session.placeTextCard(1, "TWO") == EditSession::textCardId(1));
    CHECK(t.session.placeTextCard(1, "TWO AGAIN").empty());
    REQUIRE_FALSE(t.session.placeTextCard(2, "THREE", false).empty());
    CHECK(find(1)->locked);
    CHECK_FALSE(find(2)->locked);  // the next automatic edit places this one itself
    const std::int64_t body = t.session.cut().bodyFrames();
    for (std::size_t i = 0; i < 3; ++i) {
        REQUIRE(find(i));
        CHECK(find(i)->endFrame() <= body);
        for (std::size_t k = 0; k < i; ++k) {
            const bool together = find(i)->timelineFrame < find(k)->endFrame() && find(k)->timelineFrame < find(i)->endFrame();
            CHECK((!together || find(i)->anchor != find(k)->anchor));
        }
    }
    Overlay moved = *find(1);
    moved.anchor = Anchor::TopRight;
    moved.scale = 1.4;
    REQUIRE(t.session.updateOverlay(moved));
    CHECK(find(1)->scale == 1.4);

    // Taking the first out moves the others up; one step to undo.
    REQUIRE(t.session.removeTextCard(0));
    CHECK(find(0)->text == "TWO");
    CHECK(find(0)->scale == 1.4);
    CHECK(find(1)->text == "THREE");
    CHECK_FALSE(find(2));
    t.session.undo();
    REQUIRE(find(2));
    CHECK(find(2)->text == "THREE");
}

TEST_CASE("texts added at one moment do not lie on top of each other", "[edit][textcards]") {
    Three t;
    REQUIRE_FALSE(t.session.addTextOverlay("FIRST", 10, 40).empty());
    REQUIRE_FALSE(t.session.addTextOverlay("SECOND", 10, 40).empty());
    REQUIRE_FALSE(t.session.addTextOverlay("THIRD", 30, 40).empty());
    REQUIRE_FALSE(t.session.addTextOverlay("LATER", 90, 10).empty());
    const auto& texts = t.session.cut().overlays;
    REQUIRE(texts.size() == 4);
    CHECK(texts[0].anchor == Anchor::Bottom);
    CHECK(texts[1].anchor == Anchor::Top);
    CHECK(texts[2].anchor == Anchor::Center);
    CHECK(texts[3].anchor == Anchor::Bottom);
}
