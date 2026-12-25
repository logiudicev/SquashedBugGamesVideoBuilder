#include "core/Random.hpp"
#include "core/SpeedRamp.hpp"
#include "editor/AutoEditor.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <set>

using namespace tbr;
using namespace tbr::editor;
using analysis::BeatGrid;
using analysis::FootageAnalysis;
using analysis::FootageWindow;

namespace {

/// Footage of `seconds` with bursts of action every few seconds, some still
/// stretches, and the action drifting from left to right.
FootageAnalysis footage(double seconds, std::uint64_t seed) {
    FootageAnalysis a;
    Random random(seed);
    const int count = static_cast<int>(seconds * 4);
    for (int i = 0; i < count; ++i) {
        FootageWindow w;
        const double burst = std::pow(std::max(0.0, std::sin(i * 0.37 + static_cast<double>(seed))), 3.0);
        w.motion = static_cast<float>(std::clamp(0.15 + 0.8 * burst + random.range(-0.05, 0.05), 0.0, 1.0));
        w.flash = static_cast<float>(burst > 0.7 ? 0.8 : 0.1);
        w.sound = static_cast<float>(burst);
        w.intensity = 0.55f * w.motion + 0.20f * w.flash + 0.25f * w.sound;
        w.centerX = static_cast<float>(0.2 + 0.6 * i / count);
        w.usable = (i / 16) % 5 != 3;  // every fifth four-second stretch is a "menu"
        a.windows.push_back(w);
    }
    return a;
}

/// 120 BPM with a quiet first third and a loud last third.
BeatGrid music(double seconds, double bpm = 120.0) {
    BeatGrid grid = analysis::regularGrid(bpm, Time::fromSecondsRounded(0.5), Time::fromSecondsRounded(seconds));
    for (std::size_t i = 0; i < grid.beats.size(); ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(grid.beats.size());
        grid.energy[i] = t < 0.33f ? 0.15f : t < 0.66f ? 0.5f : 0.95f;
    }
    return grid;
}

struct Setup {
    std::vector<FootageAnalysis> analyses;
    std::vector<AutoEditSource> sources;
    AutoEditOptions options;
    Setup(int count = 5, double seconds = 90.0) {
        for (int i = 0; i < count; ++i) analyses.push_back(footage(seconds, static_cast<std::uint64_t>(i + 1)));
        for (int i = 0; i < count; ++i) sources.push_back({"s" + std::to_string(i + 1), &analyses[static_cast<std::size_t>(i)], {}});
        options.beats = music(120.0);
        options.callouts = {"BRUTAL COMBAT", "GORE SYSTEM", "METAL SOUNDTRACK"};
    }
    Project asProject(const Cut& cut) const {
        Project project;
        for (const AutoEditSource& s : sources) project.sources.push_back({s.id, "/footage/" + s.id + ".mp4", false, 1.0, ColorOverride::Auto, RangeOverride::Auto, {}, {}, {}, {}});
        project.cuts.push_back(cut);
        return project;
    }
};

}  // namespace

TEST_CASE("the random generator gives the same numbers everywhere", "[autoedit]") {
    Random random(42);
    // Reference values of SplitMix64 for seed 42.
    CHECK(random.next() == 13679457532755275413ull);
    CHECK(random.next() == 2949826092126892291ull);
    Random a(7), b(7);
    for (int i = 0; i < 100; ++i) {
        const double v = a.unit();
        REQUIRE(v == b.unit());
        REQUIRE(v >= 0.0);
        REQUIRE(v < 1.0);
    }
    std::set<std::uint64_t> seen;
    for (int i = 0; i < 2000; ++i) seen.insert(a.below(6));
    CHECK(seen == std::set<std::uint64_t>{0, 1, 2, 3, 4, 5});
}

TEST_CASE("an automatic edit is valid, on the beat and the right length", "[autoedit]") {
    Setup s;
    const AutoEditResult result = autoEdit(s.sources, s.options);
    INFO(result.error);
    REQUIRE(result.error.empty());
    const Cut& cut = result.cut;
    REQUIRE(validateProject(s.asProject(cut)).empty());
    REQUIRE(cut.clips.size() > 10);

    // Starts on a bar line of the music (every 2 s from 0.5 s), past its quiet
    // opening third (the fixture's first 40 s), and ends in the loud last
    // third (from 80 s), with music left over for the end card. It lasts
    // about a minute, ending on a bar line.
    const double in = result.musicIn.seconds();
    CHECK(std::fabs(std::fmod(in - 0.5, 2.0)) < 1e-6);
    CHECK(in >= 40.5);
    CHECK(in + 45.0 >= 80.0);
    CHECK(in + 60.0 + 4.0 <= 120.0);
    const double seconds = static_cast<double>(cut.bodyFrames()) / 60.0;
    CHECK(std::fabs(seconds - 60.0) <= 1.0);
    CHECK(cut.bodyFrames() % 120 == 0);  // 120 BPM at 60 fps: a bar is 120 frames

    // Every cut is on a beat (30 frames apart at this tempo), with no gaps.
    std::int64_t expected = 0;
    for (const Clip& clip : cut.clips) {
        REQUIRE(clip.timelineFrame == expected);
        REQUIRE(clip.timelineFrame % 30 == 0);
        REQUIRE(clip.durationFrames % 30 == 0);
        expected = clip.endFrame();
    }

    // Shots get shorter as the trailer builds and the music gets louder.
    double early = 0, late = 0;
    int earlyCount = 0, lateCount = 0;
    for (const Clip& clip : cut.clips) {
        const double position = static_cast<double>(clip.timelineFrame) / static_cast<double>(cut.bodyFrames());
        if (position < 0.25) { early += static_cast<double>(clip.durationFrames); ++earlyCount; }
        if (position > 0.75) { late += static_cast<double>(clip.durationFrames); ++lateCount; }
    }
    REQUIRE(earlyCount > 0);
    REQUIRE(lateCount > 0);
    CHECK(early / earlyCount >= 4.0 * late / lateCount);
    CHECK(late / lateCount <= 30.0);  // one beat or less in the montage
}

TEST_CASE("footage is never repeated, never unusable, and the best is kept for the peak", "[autoedit]") {
    Setup s;
    const AutoEditResult result = autoEdit(s.sources, s.options);
    REQUIRE(result.error.empty());
    const Time frame = rates::fps60.period();
    struct Range { std::string source; Time start, end; };
    std::vector<Range> ranges;
    double earlyIntensity = 0, lateIntensity = 0;
    int earlyCount = 0, lateCount = 0;
    for (const Clip& clip : result.cut.clips) {
        const Time length = Time{static_cast<Ticks>(std::llround(clipSourceFrames(clip, clip.durationFrames) * static_cast<double>(frame.ticks())))};
        const std::size_t index = static_cast<std::size_t>(std::stoi(clip.source.substr(1)) - 1);
        const FootageAnalysis& a = s.analyses[index];
        INFO(clip.id << " from " << clip.source << " at " << clip.sourceIn.seconds());
        REQUIRE(a.usableOver(clip.sourceIn, length));
        for (const Range& other : ranges) {
            if (other.source == clip.source) REQUIRE((clip.sourceIn >= other.end || other.start >= clip.sourceIn + length));
        }
        ranges.push_back({clip.source, clip.sourceIn, clip.sourceIn + length});
        const double position = static_cast<double>(clip.timelineFrame) / static_cast<double>(result.cut.bodyFrames());
        const double intensity = a.intensityOver(clip.sourceIn, length);
        if (position < 0.25) { earlyIntensity += intensity; ++earlyCount; }
        if (position > 0.75) { lateIntensity += intensity; ++lateCount; }
        // Non-landscape crops are aimed at the action.
        const double cropWidth = 1.0 / editor::kTallZoom;
        const Framing vertical = clip.framingFor(AspectClass::Vertical9x16);
        // Phone-shaped frames are not blown up to fill: a wide, sharp piece over a blurred copy.
        CHECK(vertical.mode == FramingMode::BlurFit);
        CHECK(vertical.zoom == editor::kTallZoom);
        CHECK(clip.framingFor(AspectClass::Square1x1).mode == FramingMode::Fill);
        CHECK(clip.framingFor(AspectClass::Square1x1).zoom == 1.0);
        if (vertical.follow.empty()) {
            const double aim = std::clamp(a.heroCropCenterOver(clip.sourceIn, length, cropWidth), cropWidth / 2.0, 1.0 - cropWidth / 2.0);
            CHECK(std::fabs(vertical.centerX - aim) < 1e-9);
        } else {
            // Following: a point every few frames, from the first frame to the last, all inside the picture.
            CHECK(vertical.follow.size() == static_cast<std::size_t>((clip.durationFrames + Framing::kFollowStep - 1) / Framing::kFollowStep + 1));
            for (const double x : vertical.follow) {
                CHECK(x >= cropWidth / 2.0 - 1e-9);
                CHECK(x <= 1.0 - cropWidth / 2.0 + 1e-9);
            }
        }
        CHECK(clip.framingFor(AspectClass::Landscape16x9) == Framing{});
    }
    CHECK(lateIntensity / lateCount > earlyIntensity / earlyCount + 0.1);

    // Neighboring shots mostly come from different captures.
    int sameAsPrevious = 0;
    for (std::size_t i = 1; i < result.cut.clips.size(); ++i) {
        sameAsPrevious += result.cut.clips[i].source == result.cut.clips[i - 1].source;
    }
    CHECK(sameAsPrevious * 4 <= static_cast<int>(result.cut.clips.size()));
}

TEST_CASE("the same seed repeats the edit; another seed changes it", "[autoedit]") {
    Setup s;
    s.options.seed = 1234;
    const AutoEditResult a = autoEdit(s.sources, s.options), b = autoEdit(s.sources, s.options);
    CHECK(a.cut == b.cut);
    s.options.seed = 1235;
    const AutoEditResult c = autoEdit(s.sources, s.options);
    REQUIRE(c.error.empty());
    CHECK_FALSE(a.cut == c.cut);
    // The rhythm belongs to the music, not the seed: the cut points are the same.
    REQUIRE(a.cut.clips.size() == c.cut.clips.size());
    for (std::size_t i = 0; i < a.cut.clips.size(); ++i) CHECK(a.cut.clips[i].timelineFrame == c.cut.clips[i].timelineFrame);
}

TEST_CASE("profiles differ in length and pace", "[autoedit]") {
    Setup s;
    s.options.profile = PacingProfile::Teaser;
    const AutoEditResult teaser = autoEdit(s.sources, s.options);
    s.options.profile = PacingProfile::Loop;
    const AutoEditResult loop = autoEdit(s.sources, s.options);
    REQUIRE(teaser.error.empty());
    REQUIRE(loop.error.empty());
    CHECK(std::fabs(static_cast<double>(teaser.cut.bodyFrames()) / 60.0 - 20.0) <= 1.0);
    CHECK(std::fabs(static_cast<double>(loop.cut.bodyFrames()) / 60.0 - 12.0) <= 1.0);
    for (const Clip& clip : teaser.cut.clips) CHECK(clip.durationFrames <= 120);
    CHECK(loop.cut.overlays.size() <= 1);
    CHECK(validateProject(s.asProject(teaser.cut)).empty());
    CHECK(validateProject(s.asProject(loop.cut)).empty());

    s.options.profile = PacingProfile::Trailer;
    s.options.bodySeconds = 30.0;
    const AutoEditResult half = autoEdit(s.sources, s.options);
    CHECK(std::fabs(static_cast<double>(half.cut.bodyFrames()) / 60.0 - 30.0) <= 1.0);
}

TEST_CASE("callouts start on bar lines, do not overlap and stay inside the edit", "[autoedit]") {
    Setup s;
    const AutoEditResult result = autoEdit(s.sources, s.options);
    REQUIRE(result.cut.overlays.size() == 3);
    for (std::size_t i = 0; i < result.cut.overlays.size(); ++i) {
        const Overlay& overlay = result.cut.overlays[i];
        CHECK(overlay.timelineFrame % 120 == 0);
        CHECK(overlay.timelineFrame > 0);
        CHECK(overlay.endFrame() <= result.cut.bodyFrames());
        CHECK(overlay.text == s.options.callouts[i]);
        if (i > 0) CHECK(overlay.timelineFrame >= result.cut.overlays[i - 1].endFrame());
    }
}

TEST_CASE("transitions are rare, fit their shots, and each has its sound", "[autoedit]") {
    Setup s;
    s.options.transitionAtDrop = false;  // the drop's own is checked below
    const AutoEditResult result = autoEdit(s.sources, s.options);
    REQUIRE(result.error.empty());
    const Cut& cut = result.cut;
    REQUIRE(validateProject(s.asProject(cut)).empty());
    int effects = 0;
    std::int64_t previousEffect = -100000;
    for (std::size_t i = 0; i < cut.clips.size(); ++i) {
        const Clip& clip = cut.clips[i];
        if (clip.transition.type == TransitionType::Cut) {
            CHECK(clip.transition.frames == 0);
            continue;
        }
        ++effects;
        REQUIRE(i > 0);
        CHECK(clip.timelineFrame % 120 == 0);  // on a bar line
        CHECK(clip.transition.frames >= 4);
        CHECK(clip.transition.frames <= clip.durationFrames);
        CHECK(clip.transition.frames <= cut.clips[i - 1].durationFrames);
        CHECK(clip.timelineFrame - previousEffect >= 360);  // six seconds apart at least
        previousEffect = clip.timelineFrame;
        // Its sound sits exactly on the cut.
        const auto sound = transitionSound(clip.transition.type);
        const auto matches = std::count_if(cut.soundEffects.begin(), cut.soundEffects.end(), [&](const SoundEffect& e) {
            return e.timelineFrame == clip.timelineFrame && sound && e.kind == sound->kind;
        });
        CHECK(matches == (sound ? 1 : 0));
    }
    // Most cuts are plain cuts; a minute-long trailer has a handful of effects.
    CHECK(effects >= 2);
    CHECK(effects <= 10);
    CHECK(effects * 4 < static_cast<int>(cut.clips.size()));

    // The title lands with an impact, and a riser leads into it or into the montage.
    const std::int64_t body = cut.bodyFrames();
    CHECK(std::count_if(cut.soundEffects.begin(), cut.soundEffects.end(), [&](const SoundEffect& e) {
              return e.kind == SfxKind::Impact && e.timelineFrame == body;
          }) == 1);
    CHECK(std::count_if(cut.soundEffects.begin(), cut.soundEffects.end(), [](const SoundEffect& e) { return e.kind == SfxKind::Riser; }) >= 1);
    for (const SoundEffect& effect : cut.soundEffects) CHECK(effect.timelineFrame <= body);

    // Same seed, same effects.
    CHECK(autoEdit(s.sources, s.options).cut == cut);
}

TEST_CASE("a trailer can open with the studio card, which ends on a beat", "[autoedit]") {
    Setup s;
    s.options.studioCard = true;
    s.options.calloutsNotBeforeSeconds = 6.0;
    const AutoEditResult result = autoEdit(s.sources, s.options);
    REQUIRE(result.error.empty());
    REQUIRE(validateProject(s.asProject(result.cut)).empty());
    const auto card = std::find_if(result.cut.overlays.begin(), result.cut.overlays.end(),
                                   [](const Overlay& o) { return o.kind == OverlayKind::StudioCard; });
    REQUIRE(card != result.cut.overlays.end());
    CHECK(card->timelineFrame == 0);
    CHECK(card->durationFrames == 120);  // two seconds: four beats at 120 BPM
    CHECK(card->durationFrames <= result.cut.clips.front().durationFrames);
    // Callouts wait for the card and then for the music credit.
    for (const Overlay& overlay : result.cut.overlays) {
        if (overlay.kind == OverlayKind::Text) CHECK(overlay.timelineFrame >= 480);
    }
    // Teasers and loops go straight to the action.
    s.options.profile = PacingProfile::Teaser;
    const AutoEditResult teaser = autoEdit(s.sources, s.options);
    CHECK(std::none_of(teaser.cut.overlays.begin(), teaser.cut.overlays.end(),
                       [](const Overlay& o) { return o.kind == OverlayKind::StudioCard; }));
}

TEST_CASE("a content notice opens the trailer before the studio card, each on a beat", "[autoedit]") {
    Setup s;
    s.options.studioCard = true;
    s.options.noticeSeconds = 3.0;
    const AutoEditResult result = autoEdit(s.sources, s.options);
    REQUIRE(result.error.empty());
    REQUIRE(validateProject(s.asProject(result.cut)).empty());
    const auto find = [&](OverlayKind kind) {
        return std::find_if(result.cut.overlays.begin(), result.cut.overlays.end(), [kind](const Overlay& o) { return o.kind == kind; });
    };
    const auto notice = find(OverlayKind::Notice);
    const auto card = find(OverlayKind::StudioCard);
    REQUIRE(notice != result.cut.overlays.end());
    REQUIRE(card != result.cut.overlays.end());
    CHECK(notice->timelineFrame == 0);
    CHECK(notice->durationFrames == 180);       // three seconds: six beats at 120 BPM
    CHECK(card->timelineFrame == 180);          // the studio card follows at once
    CHECK(card->durationFrames == 120);         // and keeps its two seconds
    CHECK(card->durationFrames % 30 == 0);      // ends on a beat
    // Callouts wait for both cards.
    for (const Overlay& overlay : result.cut.overlays) {
        if (overlay.kind == OverlayKind::Text) CHECK(overlay.timelineFrame >= 300);
    }
    // It survives a save.
    const Project project = s.asProject(result.cut);
    const ProjectLoadResult back = parseProject(projectToJson(project, "/"), "/");
    INFO(back.error);
    REQUIRE(back.ok());
    CHECK(back.project->cuts.front().overlays == result.cut.overlays);

    // Without the studio card the notice still opens the trailer.
    s.options.studioCard = false;
    const AutoEditResult alone = autoEdit(s.sources, s.options);
    CHECK(std::count_if(alone.cut.overlays.begin(), alone.cut.overlays.end(),
                        [](const Overlay& o) { return o.kind == OverlayKind::Notice && o.timelineFrame == 0; }) == 1);
    CHECK(std::none_of(alone.cut.overlays.begin(), alone.cut.overlays.end(),
                       [](const Overlay& o) { return o.kind == OverlayKind::StudioCard; }));
    // A very long notice never takes more than a third of the edit.
    s.options.noticeSeconds = 10.0;
    s.options.bodySeconds = 20.0;
    const AutoEditResult shortEdit = autoEdit(s.sources, s.options);
    for (const Overlay& o : shortEdit.cut.overlays) {
        if (o.kind == OverlayKind::Notice) CHECK(o.durationFrames * 3 <= shortEdit.cut.bodyFrames());
    }
    // None asked for: none placed. Teasers go straight to the action.
    s.options.noticeSeconds = 0.0;
    const AutoEditResult none = autoEdit(s.sources, s.options);
    CHECK(std::none_of(none.cut.overlays.begin(), none.cut.overlays.end(), [](const Overlay& o) { return o.kind == OverlayKind::Notice; }));
    s.options.noticeSeconds = 3.0;
    s.options.profile = PacingProfile::Teaser;
    const AutoEditResult teaser = autoEdit(s.sources, s.options);
    CHECK(std::none_of(teaser.cut.overlays.begin(), teaser.cut.overlays.end(),
                       [](const Overlay& o) { return o.kind == OverlayKind::Notice; }));
}

TEST_CASE("a few long, intense shots get a speed ramp aimed at their moment", "[autoedit]") {
    Setup s;
    const AutoEditResult result = autoEdit(s.sources, s.options);
    REQUIRE(result.error.empty());
    REQUIRE(validateProject(s.asProject(result.cut)).empty());
    const Time frame = rates::fps60.period();
    int ramped = 0;
    std::int64_t previous = -100000;
    for (const Clip& clip : result.cut.clips) {
        if (!clip.ramp.enabled) continue;
        ++ramped;
        CHECK(clip.durationFrames >= 72);                 // 1.2 s or longer
        CHECK(clip.timelineFrame - previous >= 480);      // eight seconds apart
        previous = clip.timelineFrame;
        CHECK(clip.gameAudioMuted);
        // The most intense quarter second of the shot's footage lies in or
        // right beside the slow section.
        const std::size_t index = static_cast<std::size_t>(std::stoi(clip.source.substr(1)) - 1);
        const FootageAnalysis& a = s.analyses[index];
        const auto at = [&](std::int64_t offset) {
            return clip.sourceIn + Time{static_cast<Ticks>(std::llround(clipSourceFrames(clip, offset) * static_cast<double>(frame.ticks())))};
        };
        const Time slowStart = at(clip.ramp.slowAtFrame - clip.ramp.slowFrames / 2), slowEnd = at(clip.ramp.slowAtFrame + clip.ramp.slowFrames / 2);
        const Time whole = at(clip.durationFrames) - clip.sourceIn;
        const double inSlow = a.intensityOver(slowStart - a.windowLength, slowEnd - slowStart + a.windowLength * 2);
        CHECK(inSlow >= a.intensityOver(clip.sourceIn, whole) - 0.05);
    }
    CHECK(ramped >= 1);
    CHECK(ramped <= 8);
}

TEST_CASE("re-rolling keeps locked clips exactly where they are", "[autoedit]") {
    Setup s;
    AutoEditResult first = autoEdit(s.sources, s.options);
    REQUIRE(first.error.empty());
    Cut cut = first.cut;
    cut.clips[3].locked = true;
    cut.clips[10].locked = true;
    cut.overlays[1].locked = true;
    cut.clips[3].transition = Transition{TransitionType::DipToBlack, 20};
    cut.soundEffects.front().locked = true;
    const SoundEffect lockedEffect = cut.soundEffects.front();
    const Clip lockedA = cut.clips[3], lockedB = cut.clips[10];
    const Overlay lockedText = cut.overlays[1];

    s.options.seed = 99;
    s.options.keepLockedFrom = &cut;
    const AutoEditResult rerolled = autoEdit(s.sources, s.options);
    INFO(rerolled.error);
    REQUIRE(rerolled.error.empty());
    REQUIRE(validateProject(s.asProject(rerolled.cut)).empty());
    CHECK(rerolled.cut.bodyFrames() == first.cut.bodyFrames());
    int found = 0, changed = 0;
    for (const Clip& clip : rerolled.cut.clips) {
        if (clip == lockedA || clip == lockedB) ++found;
    }
    CHECK(found == 2);
    for (std::size_t i = 0; i < std::min(first.cut.clips.size(), rerolled.cut.clips.size()); ++i) {
        changed += !(first.cut.clips[i] == rerolled.cut.clips[i]);
    }
    CHECK(changed > 5);
    // Locked footage is not shown a second time elsewhere.
    const Time frame = rates::fps60.period();
    for (const Clip& clip : rerolled.cut.clips) {
        if (clip.locked || clip.source != lockedA.source) continue;
        const Time end = clip.sourceIn + frame * clip.durationFrames, lockedEnd = lockedA.sourceIn + frame * lockedA.durationFrames;
        CHECK((clip.sourceIn >= lockedEnd || lockedA.sourceIn >= end));
    }
    CHECK(std::count(rerolled.cut.overlays.begin(), rerolled.cut.overlays.end(), lockedText) == 1);
    CHECK(std::count(rerolled.cut.soundEffects.begin(), rerolled.cut.soundEffects.end(), lockedEffect) == 1);
}

TEST_CASE("slow music is cut in half-beats, and a quiet introduction is skipped", "[autoedit]") {
    Setup s;
    // 90 BPM, silent for the first 8 bars (about 21 s), then loud throughout.
    BeatGrid grid = analysis::regularGrid(90.0, Time::fromSecondsRounded(0.4), Time::fromSeconds(200));
    for (std::size_t i = 0; i < grid.beats.size(); ++i) grid.energy[i] = i < 32 ? 0.05f : 0.9f;
    s.options.beats = grid;
    const AutoEditResult result = autoEdit(s.sources, s.options);
    REQUIRE(result.error.empty());
    REQUIRE(validateProject(s.asProject(result.cut)).empty());
    // The edit starts where the music does, on one of its bar lines.
    CHECK(result.musicIn == grid.beats[32]);
    // A beat is 40 frames at this tempo; the montage uses half of that.
    std::int64_t shortest = 1000;
    for (const Clip& clip : result.cut.clips) {
        CHECK(clip.timelineFrame % 20 == 0);
        shortest = std::min(shortest, clip.durationFrames);
    }
    CHECK(shortest == 20);
}

TEST_CASE("it copes with no music, little footage and no footage", "[autoedit]") {
    Setup s;
    s.options.beats = {};
    const AutoEditResult noMusic = autoEdit(s.sources, s.options);
    REQUIRE(noMusic.error.empty());
    CHECK(noMusic.musicIn == Time{});
    CHECK(std::fabs(static_cast<double>(noMusic.cut.bodyFrames()) / 60.0 - 60.0) <= 1.0);

    // Ten seconds of footage cannot fill a minute: it says so and does what it can.
    Setup little(1, 10.0);
    const AutoEditResult stretched = autoEdit(little.sources, little.options);
    REQUIRE(stretched.error.empty());
    CHECK_FALSE(stretched.notes.empty());
    CHECK(validateProject(little.asProject(stretched.cut)).empty());

    Setup still(1, 10.0);
    for (FootageWindow& w : still.analyses[0].windows) w.usable = false;
    CHECK_THAT(autoEdit(still.sources, still.options).error, Catch::Matchers::ContainsSubstring("no usable footage"));
    CHECK_THAT(autoEdit({}, s.options).error, Catch::Matchers::ContainsSubstring("add some footage"));
}

namespace {
Time sourceLength(const Clip& clip) {
    return Time{static_cast<Ticks>(std::llround(clipSourceFrames(clip, clip.durationFrames) * static_cast<double>(rates::fps60.period().ticks())))};
}
Time seconds(double s) { return Time::fromSecondsRounded(s); }
}  // namespace

TEST_CASE("never-use marks keep footage out of the edit", "[autoedit][marks]") {
    Setup s;
    const AutoEditResult before = autoEdit(s.sources, s.options);
    REQUIRE(before.error.empty());
    // Mark every stretch the first edit took from s2 as never to use, and all of s1.
    std::vector<SourceMark> s2Marks;
    for (const Clip& clip : before.cut.clips) {
        if (clip.source == "s2") s2Marks.push_back({MarkKind::Never, clip.sourceIn, clip.sourceIn + sourceLength(clip)});
    }
    REQUIRE(!s2Marks.empty());
    s.sources[0].marks = {{MarkKind::Never, Time{}, seconds(90.0)}};
    s.sources[1].marks = s2Marks;
    const AutoEditResult after = autoEdit(s.sources, s.options);
    INFO(after.error);
    REQUIRE(after.error.empty());
    REQUIRE(validateProject(s.asProject(after.cut)).empty());
    for (const Clip& clip : after.cut.clips) {
        INFO(clip.id << " from " << clip.source << " at " << clip.sourceIn.seconds());
        CHECK(clip.source != "s1");
        for (const SourceMark& mark : clip.source == "s2" ? s2Marks : std::vector<SourceMark>{}) {
            CHECK((clip.sourceIn >= mark.out || clip.sourceIn + sourceLength(clip) <= mark.in));
        }
    }
    CHECK(std::any_of(after.cut.clips.begin(), after.cut.clips.end(), [](const Clip& c) { return c.source == "s2"; }));
    // There was enough other footage, so nothing to tell.
    for (const std::string& note : after.notes) CHECK_THAT(note, !Catch::Matchers::ContainsSubstring("must use"));
}

TEST_CASE("must-use marks put a part in the edit, even a calm one, after the opening cards", "[autoedit][marks]") {
    Setup s;
    s.options.studioCard = true;
    s.options.noticeSeconds = 3.0;
    // 12 to 16 s of s3 is a "menu" in the fixture: the editor never takes it on its own.
    const SourceMark mark{MarkKind::Must, seconds(12.5), seconds(13.5)};
    const auto shows = [&](const Clip& clip) {
        if (clip.source != "s3") return false;
        const Time in = clip.sourceIn, out = clip.sourceIn + sourceLength(clip);
        const Time overlap = std::min(out, mark.out) - std::max(in, mark.in);
        return overlap.ticks() * 2 >= std::min(out - in, mark.out - mark.in).ticks() && overlap.ticks() > 0;
    };
    const AutoEditResult before = autoEdit(s.sources, s.options);
    REQUIRE(before.error.empty());
    CHECK(std::none_of(before.cut.clips.begin(), before.cut.clips.end(), shows));

    s.sources[2].marks = {mark};
    const AutoEditResult after = autoEdit(s.sources, s.options);
    INFO(after.error);
    REQUIRE(after.error.empty());
    REQUIRE(validateProject(s.asProject(after.cut)).empty());
    const auto it = std::find_if(after.cut.clips.begin(), after.cut.clips.end(), shows);
    REQUIRE(it != after.cut.clips.end());
    // Not hidden under the notice and the studio card.
    CHECK(it->timelineFrame >= 5 * 60);
    // All of it is seen: a shot long enough was kept for it.
    CHECK(it->sourceIn <= mark.in);
    CHECK(it->sourceIn + sourceLength(*it) >= mark.out);
    // The rest of the edit still keeps to usable footage, with nothing repeated.
    for (const Clip& clip : after.cut.clips) {
        if (&clip == &*it) continue;
        const std::size_t index = static_cast<std::size_t>(std::stoi(clip.source.substr(1)) - 1);
        CHECK(s.analyses[index].usableOver(clip.sourceIn, sourceLength(clip)));
    }
    for (const std::string& note : after.notes) CHECK_THAT(note, !Catch::Matchers::ContainsSubstring("must use"));

    // The same with the same seed; marks never make the edit random.
    CHECK(autoEdit(s.sources, s.options).cut == after.cut);
}

TEST_CASE("must-use parts land on the strongest shots, and the ones that cannot fit are reported", "[autoedit][marks]") {
    Setup s;
    // A must-use part in each capture: all should be in a minute-long edit.
    for (std::size_t i = 0; i < s.sources.size(); ++i) {
        const double at = 20.0 + 9.0 * static_cast<double>(i);
        s.sources[i].marks = {{MarkKind::Must, seconds(at), seconds(at + 1.0)}};
    }
    const AutoEditResult some = autoEdit(s.sources, s.options);
    REQUIRE(some.error.empty());
    int shown = 0;
    for (const AutoEditSource& source : s.sources) {
        const SourceMark& mark = source.marks.front();
        shown += std::any_of(some.cut.clips.begin(), some.cut.clips.end(), [&](const Clip& clip) {
            return clip.source == source.id && clip.sourceIn < mark.out && mark.in < clip.sourceIn + sourceLength(clip);
        });
    }
    CHECK(shown == static_cast<int>(s.sources.size()));
    // Each was given a shot of its own that shows all of it.
    for (const AutoEditSource& source : s.sources) {
        const SourceMark& mark = source.marks.front();
        for (const Clip& clip : some.cut.clips) {
            if (clip.source == source.id && clip.sourceIn < mark.out && mark.in < clip.sourceIn + sourceLength(clip)) {
                UNSCOPED_INFO(source.id << " mark " << mark.in.seconds() << "-" << mark.out.seconds() << " clip " << clip.sourceIn.seconds() << " +" << sourceLength(clip).seconds() << " frames " << clip.durationFrames << " ramp " << clip.ramp.enabled << " at " << clip.timelineFrame);
            }
        }
        CHECK(std::any_of(some.cut.clips.begin(), some.cut.clips.end(), [&](const Clip& clip) {
            return clip.source == source.id && clip.sourceIn <= mark.in && mark.out <= clip.sourceIn + sourceLength(clip);
        }));
    }
    for (const std::string& note : some.notes) CHECK_THAT(note, !Catch::Matchers::ContainsSubstring("must use"));

    // Far more must-use parts than shots: as many as fit go in, and the rest are reported.
    Setup crowded(1, 600.0);
    crowded.options.bodySeconds = 15.0;
    for (int i = 0; i < 60; ++i) crowded.sources[0].marks.push_back({MarkKind::Must, seconds(i * 9.0 + 1.0), seconds(i * 9.0 + 2.0)});
    const AutoEditResult full = autoEdit(crowded.sources, crowded.options);
    REQUIRE(full.error.empty());
    REQUIRE(validateProject(crowded.asProject(full.cut)).empty());
    const bool reported = std::any_of(full.notes.begin(), full.notes.end(), [](const std::string& n) {
        return n.find("marked \"must use\" did not fit") != std::string::npos;
    });
    CHECK(reported);
}

TEST_CASE("a locked clip that shows a must-use part counts, and marks never move locked clips", "[autoedit][marks]") {
    Setup s;
    const AutoEditResult first = autoEdit(s.sources, s.options);
    REQUIRE(first.error.empty());
    Cut kept = first.cut;
    Clip& locked = kept.clips[3];
    locked.locked = true;
    const std::size_t index = static_cast<std::size_t>(std::stoi(locked.source.substr(1)) - 1);
    // Must-use exactly what the locked clip shows.
    s.sources[index].marks = {{MarkKind::Must, locked.sourceIn, locked.sourceIn + sourceLength(locked)}};
    s.options.keepLockedFrom = &kept;
    const AutoEditResult again = autoEdit(s.sources, s.options);
    REQUIRE(again.error.empty());
    const auto same = std::find_if(again.cut.clips.begin(), again.cut.clips.end(), [&](const Clip& c) { return c.id == locked.id; });
    REQUIRE(same != again.cut.clips.end());
    CHECK(same->sourceIn == locked.sourceIn);
    CHECK(same->timelineFrame == locked.timelineFrame);
    // Shown by the locked clip, so not shown again elsewhere and not reported.
    int showing = 0;
    for (const Clip& clip : again.cut.clips) {
        showing += clip.source == locked.source && clip.sourceIn < locked.sourceIn + sourceLength(locked) && locked.sourceIn < clip.sourceIn + sourceLength(clip);
    }
    CHECK(showing == 1);
    for (const std::string& note : again.notes) CHECK_THAT(note, !Catch::Matchers::ContainsSubstring("must use"));
}

TEST_CASE("allow marks let the edit use footage it would skip, without forcing it in", "[autoedit][marks]") {
    // Only s3 may be used, and it runs short: its "menu" at 12-16 s is wanted.
    Setup s;
    for (std::size_t i = 0; i < s.sources.size(); ++i) {
        if (i != 2) s.sources[i].marks = {{MarkKind::Never, Time{}, seconds(90.0)}};
    }
    const auto inMenu = [&](const Clip& clip) {
        return clip.source == "s3" && clip.sourceIn < seconds(16.0) && seconds(12.0) < clip.sourceIn + sourceLength(clip);
    };
    const AutoEditResult skipped = autoEdit(s.sources, s.options);
    REQUIRE(skipped.error.empty());
    CHECK(std::none_of(skipped.cut.clips.begin(), skipped.cut.clips.end(), inMenu));

    s.sources[2].marks = {{MarkKind::Allow, seconds(12.0), seconds(16.0)}};
    const AutoEditResult allowed = autoEdit(s.sources, s.options);
    REQUIRE(allowed.error.empty());
    REQUIRE(validateProject(s.asProject(allowed.cut)).empty());
    CHECK(std::any_of(allowed.cut.clips.begin(), allowed.cut.clips.end(), inMenu));
    // Allowing one menu does not open the others (36-40 s, 56-60 s, ... are still skipped).
    for (const Clip& clip : allowed.cut.clips) {
        if (inMenu(clip)) continue;
        CHECK(s.analyses[2].usableOver(clip.sourceIn, sourceLength(clip)));
    }

    // With plenty of footage, an allowed calm part is only used if it earns its place: never forced.
    Setup plenty;
    plenty.sources[2].marks = {{MarkKind::Allow, seconds(12.0), seconds(16.0)}};
    const AutoEditResult free = autoEdit(plenty.sources, plenty.options);
    REQUIRE(free.error.empty());
    for (const std::string& note : free.notes) CHECK_THAT(note, !Catch::Matchers::ContainsSubstring("must use"));
}

TEST_CASE("of a long song, the passage that ends where a section ends is used", "[autoedit][music]") {
    // Four minutes at 120 BPM: loud throughout except two short dips, at 95-100 s and 170-175 s,
    // and a quiet intro. A minute-long edit should end right where the music drops.
    BeatGrid grid = analysis::regularGrid(120.0, Time{}, Time::fromSecondsRounded(240.0));
    for (std::size_t i = 0; i < grid.beats.size(); ++i) {
        const double t = grid.beats[i].seconds();
        grid.energy[i] = t < 8.0 ? 0.2f : (t >= 95.0 && t < 100.0) || (t >= 170.0 && t < 175.0) ? 0.35f : 0.9f;
    }
    Setup s(5, 300.0);
    s.options.beats = grid;
    s.options.bodySeconds = 60.0;
    const AutoEditResult result = autoEdit(s.sources, s.options);
    REQUIRE(result.error.empty());
    const double end = result.musicIn.seconds() + static_cast<double>(result.cut.bodyFrames()) / 60.0;
    INFO("music from " << result.musicIn.seconds() << " to " << end);
    CHECK((std::fabs(end - 95.0) <= 2.0 || std::fabs(end - 170.0) <= 2.0));
    CHECK(result.musicIn.seconds() >= 8.0);  // never the quiet intro

    // The same music with no dips: the first loud bar, as before.
    for (std::size_t i = 0; i < grid.beats.size(); ++i) grid.energy[i] = grid.beats[i].seconds() < 8.0 ? 0.2f : 0.9f;
    s.options.beats = grid;
    const AutoEditResult flat = autoEdit(s.sources, s.options);
    REQUIRE(flat.error.empty());
    CHECK(flat.musicIn == Time::fromSecondsRounded(8.0));
}

TEST_CASE("slow music starts and ends on its own bar lines, not halfway through a bar", "[autoedit]") {
    // At 90 BPM the edit cuts on half-beats; the music's bars are still four
    // of its own beats. Here the first downbeat is the third beat heard.
    Setup s;
    s.options.beats = music(150.0, 90.0);
    s.options.beats.firstDownbeat = 2;
    const AutoEditResult result = autoEdit(s.sources, s.options);
    INFO(result.error);
    REQUIRE(result.error.empty());
    const double beat = 60.0 / 90.0;
    const auto beatsFromStart = [&](double seconds) { return (seconds - 0.5) / beat; };
    // Every bar line is beat 2, 6, 10, ... of the music.
    const double startBeat = beatsFromStart(result.musicIn.seconds());
    CHECK(std::fabs(startBeat - std::round(startBeat)) < 1e-3);
    CHECK(static_cast<long>(std::lround(startBeat)) % 4 == 2);
    const double endBeat = beatsFromStart(result.musicIn.seconds() + static_cast<double>(result.cut.bodyFrames()) / 60.0);
    CHECK(std::fabs(endBeat - std::round(endBeat)) < 0.05);
    CHECK(static_cast<long>(std::lround(endBeat)) % 4 == 2);
}

namespace {

struct Effects {
    std::vector<std::pair<std::int64_t, TransitionType>> list;  // timeline frame, type
    [[nodiscard]] std::size_t count() const { return list.size(); }
};

Effects effectsOf(const Cut& cut) {
    Effects out;
    for (const Clip& clip : cut.clips) {
        if (clip.transition.type != TransitionType::Cut) out.list.emplace_back(clip.timelineFrame, clip.transition.type);
    }
    return out;
}

}  // namespace

TEST_CASE("the amount of transitions goes from none to lots", "[autoedit][transitions]") {
    Setup s;
    s.options.transitionAtDrop = false;
    std::size_t previous = 0;
    for (int amount = 0; amount <= 3; ++amount) {
        s.options.transitionAmount = amount;
        const AutoEditResult result = autoEdit(s.sources, s.options);
        REQUIRE(result.error.empty());
        REQUIRE(validateProject(s.asProject(result.cut)).empty());
        const std::size_t count = effectsOf(result.cut).count();
        INFO("amount " << amount << ": " << count << " transitions in " << result.cut.clips.size() << " shots");
        if (amount == 0) {
            CHECK(count == 0);
        } else {
            CHECK(count >= previous);
            CHECK(count >= 1);
        }
        if (amount == 3) CHECK(count > 6);  // lots really is lots
        previous = count;
    }
    // Lots is clearly more than a few.
    s.options.transitionAmount = 1;
    const std::size_t few = effectsOf(autoEdit(s.sources, s.options).cut).count();
    s.options.transitionAmount = 3;
    const std::size_t lots = effectsOf(autoEdit(s.sources, s.options).cut).count();
    CHECK(lots >= few * 2);
}

TEST_CASE("each style keeps to its own transitions, and custom to the ones ticked", "[autoedit][transitions]") {
    Setup s;
    s.options.transitionAmount = 3;
    for (int style = 0; style < kTransitionStyleCount; ++style) {
        const std::uint32_t pick = transitionBit(TransitionType::Blinds) | transitionBit(TransitionType::DropIn);
        s.options.transitionKinds = transitionPool(static_cast<TransitionStyle>(style), pick);
        REQUIRE_FALSE(s.options.transitionKinds.empty());
        const AutoEditResult result = autoEdit(s.sources, s.options);
        REQUIRE(result.error.empty());
        const Effects effects = effectsOf(result.cut);
        REQUIRE(effects.count() > 2);
        std::set<TransitionType> seen;
        for (const auto& [frame, type] : effects.list) {
            CHECK(std::find(s.options.transitionKinds.begin(), s.options.transitionKinds.end(), type) != s.options.transitionKinds.end());
            seen.insert(type);
        }
        CHECK(seen.size() >= 2);  // a variety, not one effect over and over
        // Every one is used before any is used a third time.
        if (effects.count() >= 2 * s.options.transitionKinds.size()) CHECK(seen.size() == s.options.transitionKinds.size());
        // Never the same one twice in a row.
        for (std::size_t i = 1; i < effects.count(); ++i) CHECK(effects.list[i].second != effects.list[i - 1].second);
    }
    // Nothing ticked: hard cuts only.
    s.options.transitionKinds = transitionPool(TransitionStyle::Custom, 0);
    CHECK(effectsOf(autoEdit(s.sources, s.options).cut).count() == 0);
}

TEST_CASE("the montage arrives with the style's boldest transition, even with none elsewhere", "[autoedit][transitions]") {
    Setup s;
    s.options.transitionAmount = 0;
    s.options.transitionAtDrop = true;
    const AutoEditResult result = autoEdit(s.sources, s.options);
    REQUIRE(result.error.empty());
    const Effects effects = effectsOf(result.cut);
    REQUIRE(effects.count() == 1);
    CHECK(effects.list.front().second == TransitionType::Impact);  // the boldest of Mixed
    // It is where the shots get short, in the second half, after longer ones.
    const auto at = std::find_if(result.cut.clips.begin(), result.cut.clips.end(),
                                 [&](const Clip& c) { return c.timelineFrame == effects.list.front().first; });
    REQUIRE(at != result.cut.clips.begin());
    CHECK(at->durationFrames < std::prev(at)->durationFrames);
    CHECK(at->timelineFrame * 2 >= result.cut.bodyFrames());
    // A riser builds up to it (a riser is placed where it peaks), and the impact lands on it.
    for (const SfxKind kind : {SfxKind::Riser, SfxKind::Impact}) {
        CHECK(std::count_if(result.cut.soundEffects.begin(), result.cut.soundEffects.end(), [&](const SoundEffect& e) {
                  return e.kind == kind && e.timelineFrame == at->timelineFrame;
              }) == 1);
    }
    // Smooth has no impact: its boldest is the color flash.
    s.options.transitionKinds = transitionPool(TransitionStyle::Smooth, 0);
    const Effects smooth = effectsOf(autoEdit(s.sources, s.options).cut);
    REQUIRE(smooth.count() == 1);
    CHECK(smooth.list.front().second == TransitionType::ColorFlash);
    // Turned off as well: no transitions at all.
    s.options.transitionAtDrop = false;
    CHECK(effectsOf(autoEdit(s.sources, s.options).cut).count() == 0);
}

TEST_CASE("transition sounds can be turned off, and the speed scales every transition", "[autoedit][transitions]") {
    Setup s;
    s.options.transitionAmount = 3;
    const AutoEditResult with = autoEdit(s.sources, s.options);
    s.options.transitionSounds = false;
    const AutoEditResult without = autoEdit(s.sources, s.options);
    REQUIRE(with.error.empty());
    REQUIRE(without.error.empty());
    CHECK(effectsOf(with.cut).list == effectsOf(without.cut).list);  // the same transitions...
    std::size_t sounded = 0;
    for (const auto& [frame, type] : effectsOf(without.cut).list) {
        const auto at = [&](const Cut& cut) {
            return std::count_if(cut.soundEffects.begin(), cut.soundEffects.end(), [&](const SoundEffect& e) {
                return e.timelineFrame == frame && (e.kind == SfxKind::Whoosh || e.kind == SfxKind::Impact);
            });
        };
        if (transitionSound(type)) {
            ++sounded;
            CHECK(at(with.cut) == 1);
        }
        CHECK(at(without.cut) == 0);  // ...without their sounds
    }
    CHECK(sounded > 0);
    // The title's impact is not a transition sound: it stays.
    CHECK(std::count_if(without.cut.soundEffects.begin(), without.cut.soundEffects.end(), [&](const SoundEffect& e) {
              return e.kind == SfxKind::Impact && e.timelineFrame == without.cut.bodyFrames();
          }) == 1);

    s.options.transitionSounds = true;
    s.options.transitionLength = 2.0;
    const AutoEditResult slow = autoEdit(s.sources, s.options);
    s.options.transitionLength = 0.5;
    const AutoEditResult fast = autoEdit(s.sources, s.options);
    REQUIRE(slow.cut.clips.size() == with.cut.clips.size());
    REQUIRE(fast.cut.clips.size() == with.cut.clips.size());
    int longer = 0;
    for (std::size_t i = 0; i < with.cut.clips.size(); ++i) {
        const Clip& usual = with.cut.clips[i];
        if (usual.transition.type == TransitionType::Cut) continue;
        CHECK(slow.cut.clips[i].transition.type == usual.transition.type);
        CHECK(slow.cut.clips[i].transition.frames >= usual.transition.frames);
        CHECK(fast.cut.clips[i].transition.frames < usual.transition.frames);
        CHECK(fast.cut.clips[i].transition.frames >= 2);
        if (slow.cut.clips[i].transition.frames > usual.transition.frames) ++longer;
        // Still fits the shots on both sides.
        CHECK(slow.cut.clips[i].transition.frames <= slow.cut.clips[i].durationFrames);
        CHECK(slow.cut.clips[i].transition.frames <= slow.cut.clips[i - 1].durationFrames);
    }
    CHECK(longer > 0);
    CHECK(validateProject(s.asProject(slow.cut)).empty());
}

namespace {

/// 120 BPM music of `bars` bars: quiet, then loud from bar `dropBar` on.
BeatGrid musicWithDrop(int bars, int dropBar, double bpm = 120.0) {
    BeatGrid grid = analysis::regularGrid(bpm, Time{}, Time::fromSecondsRounded(bars * 4 * 60.0 / bpm));
    for (std::size_t i = 0; i < grid.energy.size(); ++i) grid.energy[i] = i < static_cast<std::size_t>(dropBar) * 4 ? 0.3f : 1.0f;
    analysis::findParts(grid);
    return grid;
}

}  // namespace

TEST_CASE("the fast montage starts on the music's drop, with a cut, a riser and the bold transition", "[autoedit][drop]") {
    Setup setup(6, 120.0);
    // 80 bars (160 s); the music kicks in at bar 40 (80 s).
    setup.options.beats = musicWithDrop(80, 40);
    REQUIRE(setup.options.beats.drops() == std::vector<std::size_t>{160});
    const AutoEditResult result = autoEdit(setup.sources, setup.options);
    REQUIRE(result.error.empty());
    const Rate rate = setup.options.frameRate;
    const std::int64_t body = result.cut.bodyFrames();

    // The passage was chosen so the drop falls where the montage belongs.
    REQUIRE(result.dropFrame > 0);
    const double at = static_cast<double>(result.dropFrame) / static_cast<double>(body);
    CHECK(at >= 0.6);
    CHECK(at <= 0.88);
    // In the music's own time it is the drop: 80 s.
    CHECK((result.musicIn + rate.timeOf(result.dropFrame)).seconds() == Catch::Approx(80.0).margin(0.02));

    // A cut falls exactly on it; every shot after it is a quick one, and no quick ones come before.
    const std::int64_t beat = rate.indexAt(Time::fromSecondsRounded(0.5));
    bool cutOnDrop = false;
    for (const Clip& clip : result.cut.clips) {
        if (clip.timelineFrame == result.dropFrame) cutOnDrop = true;
        if (clip.timelineFrame >= result.dropFrame) {
            CHECK(clip.durationFrames <= beat + 1);
        } else {
            CHECK(clip.durationFrames >= beat * 2 - 1);
        }
    }
    CHECK(cutOnDrop);
    // The riser builds into the drop, and the shot on it arrives with a transition.
    CHECK(std::any_of(result.cut.soundEffects.begin(), result.cut.soundEffects.end(),
                      [&](const SoundEffect& e) { return e.kind == SfxKind::Riser && e.timelineFrame == result.dropFrame; }));
    const auto onDrop = std::find_if(result.cut.clips.begin(), result.cut.clips.end(), [&](const Clip& c) { return c.timelineFrame == result.dropFrame; });
    REQUIRE(onDrop != result.cut.clips.end());
    CHECK(onDrop->transition.type != TransitionType::Cut);
    CHECK(validateProject(setup.asProject(result.cut)).empty());
}

TEST_CASE("music with no drop is edited as before, and loops ignore drops", "[autoedit][drop]") {
    Setup setup;
    CHECK(autoEdit(setup.sources, setup.options).dropFrame == -1);  // no parts were looked for
    BeatGrid flat = analysis::regularGrid(120.0, Time{}, Time::fromSecondsRounded(160.0));
    analysis::findParts(flat);
    setup.options.beats = flat;
    CHECK(autoEdit(setup.sources, setup.options).dropFrame == -1);

    setup.options.beats = musicWithDrop(80, 40);
    setup.options.profile = PacingProfile::Loop;
    CHECK(autoEdit(setup.sources, setup.options).dropFrame == -1);
    setup.options.profile = PacingProfile::Teaser;
    const AutoEditResult teaser = autoEdit(setup.sources, setup.options);
    REQUIRE(teaser.error.empty());
    REQUIRE(teaser.dropFrame > 0);
    CHECK((teaser.musicIn + setup.options.frameRate.timeOf(teaser.dropFrame)).seconds() == Catch::Approx(80.0).margin(0.02));
}

TEST_CASE("a drop placed by hand is used instead of the ones found, on the nearest beat", "[autoedit][drop]") {
    Setup setup(6, 120.0);
    setup.options.beats = musicWithDrop(80, 40);
    // The user says the big moment is at 61.2 s. A break is not always whole bars long, so the nearest beat
    // (61.0 s) is taken, not the nearest bar line (62.0 s).
    setup.options.dropSeconds = 61.2;
    const AutoEditResult result = autoEdit(setup.sources, setup.options);
    REQUIRE(result.error.empty());
    REQUIRE(result.dropFrame > 0);
    CHECK((result.musicIn + setup.options.frameRate.timeOf(result.dropFrame)).seconds() == Catch::Approx(61.0).margin(0.02));
    CHECK(std::any_of(result.cut.clips.begin(), result.cut.clips.end(), [&](const Clip& c) { return c.timelineFrame == result.dropFrame; }));
    // It also works on music where nothing was found, such as a steady track.
    setup.options.beats = analysis::regularGrid(120.0, Time{}, Time::fromSecondsRounded(160.0));
    setup.options.dropSeconds = 100.0;
    const AutoEditResult steady = autoEdit(setup.sources, setup.options);
    REQUIRE(steady.error.empty());
    CHECK((steady.musicIn + setup.options.frameRate.timeOf(steady.dropFrame)).seconds() == Catch::Approx(100.0).margin(0.02));
    // The same seed still gives the same edit.
    CHECK(autoEdit(setup.sources, setup.options).cut == steady.cut);
}

TEST_CASE("slow music keeps its drop on its own bar line when cut in half-beats", "[autoedit][drop]") {
    Setup setup(6, 120.0);
    // 90 BPM: a bar is 2.667 s. 60 bars (160 s), the drop at bar 30 (80 s).
    setup.options.beats = musicWithDrop(60, 30, 90.0);
    const AutoEditResult result = autoEdit(setup.sources, setup.options);
    REQUIRE(result.error.empty());
    REQUIRE(result.dropFrame > 0);
    CHECK((result.musicIn + setup.options.frameRate.timeOf(result.dropFrame)).seconds() == Catch::Approx(80.0).margin(0.02));
    CHECK(std::any_of(result.cut.clips.begin(), result.cut.clips.end(), [&](const Clip& c) { return c.timelineFrame == result.dropFrame; }));
}

namespace {

/// Whether the window of `clip`'s footage that timeline offset `at` falls in is a hit.
bool onHit(const Setup& setup, const Clip& clip, std::int64_t at) {
    const auto source = std::find_if(setup.sources.begin(), setup.sources.end(), [&](const AutoEditSource& s) { return s.id == clip.source; });
    const FootageAnalysis& footage = *source->analysis;
    const FootageWindow& window = footage.windows[footage.windowAt(clip.sourceIn + setup.options.frameRate.timeOf(at))];
    return std::max(window.sound, window.flash) >= 0.75f;
}

std::vector<std::int64_t> impactFramesOf(const Cut& cut) {
    std::vector<std::int64_t> frames;
    for (const Clip& clip : cut.clips) {
        if (clip.impact.enabled) frames.push_back(clip.timelineFrame + clip.impact.atFrame);
    }
    return frames;
}

}  // namespace

TEST_CASE("the hardest hits get an impact frame: on a hit, with its sound, a few and well apart", "[autoedit][impact]") {
    Setup setup(6, 120.0);
    const AutoEditResult plain = autoEdit(setup.sources, setup.options);
    REQUIRE(plain.error.empty());
    CHECK(impactFramesOf(plain.cut).empty());  // none unless asked for

    setup.options.impactAmount = 1;
    const AutoEditResult result = autoEdit(setup.sources, setup.options);
    REQUIRE(result.error.empty());
    const Rate rate = setup.options.frameRate;
    const double fps = rate.perSecond();
    const std::vector<std::int64_t> frames = impactFramesOf(result.cut);
    REQUIRE_FALSE(frames.empty());
    CHECK(frames.size() <= static_cast<std::size_t>(static_cast<double>(result.cut.bodyFrames()) / fps / 12.0));  // "a few"
    for (std::size_t i = 1; i < frames.size(); ++i) CHECK(frames[i] - frames[i - 1] >= static_cast<std::int64_t>(fps * 5.0));
    for (const Clip& clip : result.cut.clips) {
        if (!clip.impact.enabled) continue;
        const ImpactTiming timing = impactTiming(clip);
        // On a hit of the footage, with room in the shot for the whole of it.
        CHECK(onHit(setup, clip, clip.impact.atFrame));
        CHECK(timing.hold == clip.impact.holdFrames);
        CHECK(timing.at + 2 * timing.hold < clip.durationFrames);
        CHECK(timing.at >= clip.transition.frames - clip.transition.frames / 2);
        // Never with slow motion, never in a shot too short to stop in.
        CHECK_FALSE(clip.ramp.enabled);
        CHECK(clip.durationFrames >= static_cast<std::int64_t>(fps * 0.7));
        // Its own impact sound lands with it.
        const std::int64_t at = clip.timelineFrame + clip.impact.atFrame;
        CHECK(std::any_of(result.cut.soundEffects.begin(), result.cut.soundEffects.end(),
                          [&](const SoundEffect& e) { return e.kind == SfxKind::Impact && e.timelineFrame == at; }));
    }
    // Everything else about the edit is as without them.
    REQUIRE(result.cut.clips.size() == plain.cut.clips.size());
    for (std::size_t i = 0; i < plain.cut.clips.size(); ++i) {
        Clip without = result.cut.clips[i];
        without.impact = {};
        CHECK(without == plain.cut.clips[i]);
    }
    CHECK(validateProject(setup.asProject(result.cut)).empty());
    // The same again, every time; and "more" is at least as many, closer together.
    CHECK(autoEdit(setup.sources, setup.options).cut == result.cut);
    setup.options.impactAmount = 2;
    const std::vector<std::int64_t> more = impactFramesOf(autoEdit(setup.sources, setup.options).cut);
    CHECK(more.size() >= frames.size());
    for (std::size_t i = 1; i < more.size(); ++i) CHECK(more[i] - more[i - 1] >= static_cast<std::int64_t>(fps * 2.5));
}

TEST_CASE("a locked clip keeps its impact frame and its sound when the edit is made again", "[autoedit][impact]") {
    Setup setup(6, 120.0);
    setup.options.impactAmount = 1;
    AutoEditResult first = autoEdit(setup.sources, setup.options);
    REQUIRE(first.error.empty());
    // The user puts one on a shot of their own choosing and locks it.
    const auto chosen = std::find_if(first.cut.clips.begin(), first.cut.clips.end(), [](const Clip& c) { return !c.impact.enabled && c.durationFrames >= 60; });
    REQUIRE(chosen != first.cut.clips.end());
    chosen->impact = defaultImpact(12, 60.0);
    chosen->locked = true;
    const Clip mine = *chosen;
    setup.options.keepLockedFrom = &first.cut;
    setup.options.seed = 99;
    const AutoEditResult again = autoEdit(setup.sources, setup.options);
    REQUIRE(again.error.empty());
    const auto kept = std::find_if(again.cut.clips.begin(), again.cut.clips.end(), [&](const Clip& c) { return c.id == mine.id; });
    REQUIRE(kept != again.cut.clips.end());
    CHECK(kept->impact == mine.impact);
    const std::int64_t at = kept->timelineFrame + mine.impact.atFrame;
    CHECK(std::any_of(again.cut.soundEffects.begin(), again.cut.soundEffects.end(),
                      [&](const SoundEffect& e) { return e.kind == SfxKind::Impact && e.timelineFrame == at; }));
    // The edit's own keep their distance from it.
    for (const std::int64_t frame : impactFramesOf(again.cut)) {
        if (frame != at) CHECK(std::llabs(frame - at) >= 300);
    }
}

namespace {

/// How hard the footage hits three tenths of a second into `clip`, 0 to 1.
float hitOf(const Setup& setup, const Clip& clip) {
    const auto source = std::find_if(setup.sources.begin(), setup.sources.end(), [&](const AutoEditSource& s) { return s.id == clip.source; });
    const FootageAnalysis& footage = *source->analysis;
    return footage.windows[footage.windowAt(clip.sourceIn + Time::fromSecondsRounded(0.3))].intensity;
}

/// The hardest-hitting usable window of all the footage.
float hardestHit(const Setup& setup) {
    float top = 0;
    for (const FootageAnalysis& footage : setup.analyses) {
        for (const FootageWindow& window : footage.windows) {
            if (window.usable) top = std::max(top, window.intensity);
        }
    }
    return top;
}

}  // namespace

TEST_CASE("a teaser and a loop open on the strongest moment of all the footage", "[autoedit][hook]") {
    for (const PacingProfile profile : {PacingProfile::Teaser, PacingProfile::Loop}) {
        Setup setup(6, 120.0);
        setup.options.profile = profile;
        const AutoEditResult plain = autoEdit(setup.sources, setup.options);
        REQUIRE(plain.error.empty());
        setup.options.hook = true;
        const AutoEditResult result = autoEdit(setup.sources, setup.options);
        REQUIRE(result.error.empty());
        const Clip& first = result.cut.clips.front();
        // The hit lands three tenths of a second in, and nothing in the footage hits much harder.
        CHECK(hitOf(setup, first) >= 0.9f * hardestHit(setup));
        CHECK(hitOf(setup, first) >= 0.95f * hitOf(setup, plain.cut.clips.front()));
        // No slow motion in it, and it is a shot like any other: same length, valid, on the beat.
        CHECK_FALSE(first.ramp.enabled);
        CHECK(first.timelineFrame == 0);
        CHECK(result.cut.bodyFrames() == plain.cut.bodyFrames());
        CHECK(result.cut.clips.size() == plain.cut.clips.size());
        CHECK(validateProject(setup.asProject(result.cut)).empty());
        // Whatever the seed, the opening is the same moment.
        setup.options.seed = 77;
        const AutoEditResult other = autoEdit(setup.sources, setup.options);
        CHECK(other.cut.clips.front().source == first.source);
        CHECK(other.cut.clips.front().sourceIn == first.sourceIn);
    }
}

TEST_CASE("the second and third openings are different moments, and trailers have no hook", "[autoedit][hook]") {
    Setup setup(6, 120.0);
    setup.options.profile = PacingProfile::Teaser;
    setup.options.hook = true;
    std::vector<Clip> openings;
    for (int rank = 0; rank < 3; ++rank) {
        setup.options.hookRank = rank;
        const AutoEditResult result = autoEdit(setup.sources, setup.options);
        REQUIRE(result.error.empty());
        CHECK(validateProject(setup.asProject(result.cut)).empty());
        openings.push_back(result.cut.clips.front());
    }
    // Each from another capture, or at least three seconds from the others; none much stronger than the one before.
    for (std::size_t a = 0; a < openings.size(); ++a) {
        for (std::size_t b = a + 1; b < openings.size(); ++b) {
            const bool apart = openings[a].source != openings[b].source ||
                               std::llabs((openings[a].sourceIn - openings[b].sourceIn).ticks()) >= Time::fromSeconds(3).ticks();
            CHECK(apart);
        }
    }
    // (The whole shot counts a little too, so the hits alone may be a hair out of order.)
    CHECK(hitOf(setup, openings[0]) >= 0.95f * hitOf(setup, openings[1]));
    CHECK(hitOf(setup, openings[1]) >= 0.95f * hitOf(setup, openings[2]));
    CHECK(hitOf(setup, openings[2]) >= 0.5f * hardestHit(setup));  // still a strong one

    // A trailer opens with its cards: the hook changes nothing in it.
    Setup trailer(6, 120.0);
    const AutoEditResult without = autoEdit(trailer.sources, trailer.options);
    trailer.options.hook = true;
    trailer.options.hookRank = 2;
    trailer.options.hookText = "NOT SHOWN";
    CHECK(autoEdit(trailer.sources, trailer.options).cut == without.cut);
}

TEST_CASE("the hook's words sit over the first two seconds, and its hit gets the first impact frame", "[autoedit][hook]") {
    Setup setup(6, 120.0);
    setup.options.profile = PacingProfile::Teaser;
    setup.options.hook = true;
    setup.options.hookText = "THIS BOSS HAS NO MERCY";
    setup.options.impactAmount = 1;
    const AutoEditResult result = autoEdit(setup.sources, setup.options);
    REQUIRE(result.error.empty());
    const double fps = setup.options.frameRate.perSecond();
    const auto words = std::find_if(result.cut.overlays.begin(), result.cut.overlays.end(), [](const Overlay& o) { return o.id == "hook"; });
    REQUIRE(words != result.cut.overlays.end());
    CHECK(words->text == "THIS BOSS HAS NO MERCY");
    CHECK(words->timelineFrame == 0);
    CHECK(static_cast<double>(words->durationFrames) / fps >= 1.5);
    CHECK(static_cast<double>(words->durationFrames) / fps <= 2.6);
    // It ends on a beat (120 BPM at 60 fps: every 30 frames), and no callout is on screen with it.
    CHECK(words->durationFrames % 30 == 0);
    for (const Overlay& overlay : result.cut.overlays) {
        if (overlay.id != "hook") CHECK(overlay.timelineFrame >= words->endFrame());
    }
    // The opening shot's hit is frozen, when the shot has a hit to freeze and room for it.
    const Clip& first = result.cut.clips.front();
    if (first.durationFrames >= static_cast<std::int64_t>(fps * 0.7)) {
        const std::vector<std::int64_t> frames = impactFramesOf(result.cut);
        const bool firstHasHit = std::any_of(setup.analyses.begin(), setup.analyses.end(), [](const FootageAnalysis&) { return true; }) &&
                                 onHit(setup, first, static_cast<std::int64_t>(fps * 0.375));
        if (firstHasHit) {
            REQUIRE_FALSE(frames.empty());
            CHECK(first.impact.enabled);
        }
    }
    CHECK(validateProject(setup.asProject(result.cut)).empty());

    // A first shot the user locked is left alone: no hook over their choice.
    AutoEditResult kept = result;
    kept.cut.clips.front().locked = true;
    const Clip mine = kept.cut.clips.front();
    setup.options.keepLockedFrom = &kept.cut;
    setup.options.hookRank = 2;
    const AutoEditResult again = autoEdit(setup.sources, setup.options);
    REQUIRE(again.error.empty());
    CHECK(again.cut.clips.front().source == mine.source);
    CHECK(again.cut.clips.front().sourceIn == mine.sourceIn);
}

TEST_CASE("the drop is the beat the music kicks in on, even when the break before it is not whole bars", "[autoedit][drop][beat]") {
    // 120 BPM; quiet until beat 159, one beat before the bar line at 160.
    BeatGrid grid = analysis::regularGrid(120.0, Time{}, Time::fromSecondsRounded(160.0));
    grid.levels.assign(grid.beats.size(), 0.0f);
    for (std::size_t i = 0; i < grid.energy.size(); ++i) grid.energy[i] = grid.levels[i] = i < 159 ? 0.3f : 1.0f;
    analysis::findParts(grid);
    REQUIRE(grid.drops() == std::vector<std::size_t>{159});
    Setup setup(6, 120.0);
    setup.options.beats = grid;
    const AutoEditResult result = autoEdit(setup.sources, setup.options);
    REQUIRE(result.error.empty());
    REQUIRE(result.dropFrame > 0);
    CHECK((result.musicIn + setup.options.frameRate.timeOf(result.dropFrame)).seconds() == Catch::Approx(79.5).margin(0.02));
    CHECK(std::any_of(result.cut.clips.begin(), result.cut.clips.end(), [&](const Clip& c) { return c.timelineFrame == result.dropFrame; }));
    CHECK(validateProject(setup.asProject(result.cut)).empty());
}

TEST_CASE("with too little footage the edit is planned shorter, whole, and says so", "[autoedit][short]") {
    Setup setup(2, 30.0);  // 60 s of footage, a fifth of it menus, for a 60 s trailer
    setup.options.beats = musicWithDrop(80, 40);
    const AutoEditResult result = autoEdit(setup.sources, setup.options);
    REQUIRE(result.error.empty());
    const Rate rate = setup.options.frameRate;
    const double seconds = rate.timeOf(result.cut.bodyFrames()).seconds();
    CHECK(seconds < 55.0);
    CHECK(seconds > 10.0);
    REQUIRE_FALSE(result.notes.empty());
    CHECK_THAT(result.notes.front(), Catch::Matchers::ContainsSubstring("enough usable footage for about"));
    // Whole: every shot is real footage inside its capture, none shown twice, and the drop is inside the edit.
    CHECK(result.dropFrame < result.cut.bodyFrames());
    for (const Clip& clip : result.cut.clips) {
        CHECK(clip.sourceIn + rate.timeOf(clip.durationFrames) <= Time::fromSeconds(30) + rate.timeOf(1));
    }
    for (std::size_t a = 0; a < result.cut.clips.size(); ++a) {
        for (std::size_t b = a + 1; b < result.cut.clips.size(); ++b) {
            const Clip &x = result.cut.clips[a], &y = result.cut.clips[b];
            if (x.source != y.source || x.ramp.enabled || y.ramp.enabled) continue;
            const bool overlap = x.sourceIn < y.sourceIn + rate.timeOf(y.durationFrames) && y.sourceIn < x.sourceIn + rate.timeOf(x.durationFrames);
            CHECK_FALSE(overlap);
        }
    }
    CHECK(validateProject(setup.asProject(result.cut)).empty());
}

TEST_CASE("a drop set early gives a burst, not a minute of montage; one that cannot be used is reported", "[autoedit][drop]") {
    Setup setup(8, 120.0);
    setup.options.beats = analysis::regularGrid(120.0, Time{}, Time::fromSecondsRounded(200.0));
    setup.options.dropSeconds = 8.0;
    const AutoEditResult early = autoEdit(setup.sources, setup.options);
    REQUIRE(early.error.empty());
    REQUIRE(early.dropFrame > 0);
    // Quick shots for four bars (8 s) from the drop, then the usual pace again until the closing montage.
    std::int64_t quickFrames = 0;
    bool calmAgain = false;
    for (const Clip& c : early.cut.clips) {
        if (c.durationFrames <= 31) quickFrames += c.durationFrames;
        if (c.timelineFrame >= early.dropFrame + 480 && c.durationFrames >= 59) calmAgain = true;
        if (c.timelineFrame >= early.dropFrame && c.timelineFrame < early.dropFrame + 480) CHECK(c.durationFrames <= 31);
    }
    CHECK(calmAgain);
    CHECK(quickFrames * 2 < early.cut.bodyFrames());
    setup.options.dropSeconds = 0.0;  // the very first beat: nothing to build up from
    const AutoEditResult none = autoEdit(setup.sources, setup.options);
    REQUIRE(none.error.empty());
    CHECK(none.dropFrame == -1);
    CHECK(std::any_of(none.notes.begin(), none.notes.end(), [](const std::string& n) { return n.find("big moment you set") != std::string::npos; }));
}

TEST_CASE("a must-use part leaves the hook its shot and its words", "[autoedit][hook][marks]") {
    Setup setup(6, 120.0);
    setup.options.profile = PacingProfile::Loop;
    setup.options.hook = true;
    setup.options.hookText = "NO MERCY";
    setup.sources[2].marks.push_back({MarkKind::Must, Time::fromSeconds(40), Time::fromSeconds(41)});
    std::vector<Time> openings;
    for (int rank = 0; rank < 3; ++rank) {
        setup.options.hookRank = rank;
        const AutoEditResult result = autoEdit(setup.sources, setup.options);
        REQUIRE(result.error.empty());
        CHECK(std::any_of(result.cut.overlays.begin(), result.cut.overlays.end(), [](const Overlay& o) { return o.id == "hook"; }));
        openings.push_back(result.cut.clips.front().sourceIn);
        // The marked part is still shown.
        CHECK(std::any_of(result.cut.clips.begin(), result.cut.clips.end(), [](const Clip& c) {
            return c.source == "s3" && c.sourceIn <= Time::fromSecondsRounded(40.5) && Time::fromSecondsRounded(40.5) < c.sourceIn + Time::fromSeconds(3);
        }));
    }
    CHECK((openings[0] != openings[1] || openings[1] != openings[2]));
}

TEST_CASE("every callout that fits is shown, after the song credit, none over another", "[autoedit][callouts]") {
    Setup setup(6, 120.0);
    setup.options.profile = PacingProfile::Teaser;
    setup.options.calloutsNotBeforeSeconds = 6.0;
    setup.options.callouts = {"ONE", "TWO"};
    const AutoEditResult result = autoEdit(setup.sources, setup.options);
    REQUIRE(result.error.empty());
    std::vector<Overlay> shown;
    for (const Overlay& o : result.cut.overlays) {
        if (o.style == "callout") shown.push_back(o);
    }
    REQUIRE(shown.size() == 2);
    CHECK(shown[0].timelineFrame >= 360);
    CHECK(shown[1].timelineFrame >= shown[0].endFrame());
}

TEST_CASE("short shots at a slow tempo can still freeze on a hit, and no hit follows a boom at once", "[autoedit][impact]") {
    Setup setup(6, 120.0);
    setup.options.profile = PacingProfile::Loop;
    setup.options.beats = music(120.0, 90.0);  // shots of 40 frames
    setup.options.impactAmount = 2;
    setup.options.hook = true;
    std::size_t found = 0;
    for (std::uint64_t seed = 1; seed <= 12; ++seed) {
        setup.options.seed = seed;
        const AutoEditResult result = autoEdit(setup.sources, setup.options);
        REQUIRE(result.error.empty());
        found += impactFramesOf(result.cut).size();
        for (const Clip& clip : result.cut.clips) {
            if (!clip.impact.enabled) continue;
            CHECK(impactTiming(clip).hold == clip.impact.holdFrames);
            const std::int64_t at = clip.timelineFrame + clip.impact.atFrame;
            for (const Clip& other : result.cut.clips) {
                const auto sound = transitionSound(other.transition.type);
                if (sound && sound->kind == SfxKind::Impact) CHECK(std::llabs(other.timelineFrame - at) >= 72);
            }
            CHECK(result.cut.bodyFrames() - at >= 72);
        }
    }
    CHECK(found > 0);
}

TEST_CASE("fights only: running is left out and the edit is shorter instead", "[autoedit][fights]") {
    // Two captures of a minute: ten seconds of fighting, twenty of running, and so on.
    Setup s(2, 60.0);
    const auto fighting = [](std::size_t window) { return (window / 40) % 3 == 0; };
    for (FootageAnalysis& a : s.analyses) {
        for (std::size_t i = 0; i < a.windows.size(); ++i) {
            a.windows[i].usable = true;
            a.windows[i].intensity = fighting(i) ? 0.8f : 0.3f;
        }
    }
    s.options.profile = PacingProfile::Trailer;
    s.options.bodySeconds = 60.0;
    const auto running = [&](const AutoEditResult& result) {
        double seconds = 0;
        for (const Clip& clip : result.cut.clips) {
            for (std::int64_t f = 0; f < clip.durationFrames; ++f) {
                const Time at = clip.sourceIn + s.options.frameRate.timeOf(static_cast<std::int64_t>(clipSourceFrames(clip, f)));
                if (!fighting(s.analyses[0].windowAt(at))) seconds += 1.0 / s.options.frameRate.perSecond();
            }
        }
        return seconds;
    };
    const AutoEditResult filled = autoEdit(s.sources, s.options);
    REQUIRE(filled.error.empty());
    CHECK(running(filled) > 15.0);  // forty seconds of fighting do not fill sixty
    s.options.fightsOnly = true;
    const AutoEditResult only = autoEdit(s.sources, s.options);
    REQUIRE(only.error.empty());
    const double length = s.options.frameRate.timeOf(only.cut.bodyFrames()).seconds();
    INFO(length << " s, of it running " << running(only));
    CHECK(length < 42.0);
    CHECK(length > 20.0);
    CHECK(running(only) < 0.12 * length);
    REQUIRE_FALSE(only.notes.empty());
    CHECK_THAT(only.notes.front(), Catch::Matchers::ContainsSubstring("enough fighting for about"));
    // A must-use part goes in although it is no fight.
    s.sources[0].marks = {{MarkKind::Must, Time::fromSeconds(20), Time::fromSecondsRounded(21.0)}};
    const AutoEditResult marked = autoEdit(s.sources, s.options);
    CHECK(std::any_of(marked.cut.clips.begin(), marked.cut.clips.end(), [](const Clip& c) {
        return c.source == "s1" && c.sourceIn < Time::fromSecondsRounded(20.6) && c.sourceIn > Time::fromSeconds(18);
    }));
    // The choice is kept with the project.
    Project project = s.asProject(only.cut);
    project.edit.fightsOnly = true;
    const ProjectLoadResult again = parseProject(projectToJson(project, "/tmp"), "/tmp");
    REQUIRE(again.ok());
    CHECK(again.project->edit.fightsOnly);
}

TEST_CASE("the cutting shifts gear with the drums, at one tempo and level", "[autoedit][busy]") {
    Setup setup;
    setup.options.musicFromStart = true;
    std::fill(setup.options.beats.energy.begin(), setup.options.beats.energy.end(), 0.5f);
    const auto shotsBefore = [&](float busy) {
        setup.options.beats.busy.assign(setup.options.beats.beats.size(), busy);
        const AutoEditResult result = autoEdit(setup.sources, setup.options);
        INFO(result.error);
        REQUIRE(result.error.empty());
        return result.cut.clips.size();
    };
    const std::size_t calm = shotsBefore(0.0f), usual = shotsBefore(0.5f), wild = shotsBefore(1.0f);
    CHECK(calm < usual);
    CHECK(usual < wild);
}

TEST_CASE("camera moves and effects are placed by themselves, change no shot, and leave locked clips alone", "[autoedit][camera]") {
    Setup s;
    const AutoEditResult plain = autoEdit(s.sources, s.options);
    const auto count = [](const Cut& cut) {
        std::pair<int, int> n{0, 0};
        for (const Clip& clip : cut.clips) {
            n.first += clip.camera.move != CameraMove::Still;
            n.second += clip.look.effect != ShotEffect::None;
        }
        return n;
    };
    CHECK(count(plain.cut) == std::pair{0, 0});
    std::pair<int, int> before{0, 0};
    for (int amount = 1; amount <= 2; ++amount) {
        s.options.cameraAmount = s.options.effectAmount = amount;
        s.options.impactAmount = 0;
        const AutoEditResult made = autoEdit(s.sources, s.options);
        REQUIRE(made.cut.clips.size() == plain.cut.clips.size());
        REQUIRE(validateProject(s.asProject(made.cut)).empty());
        CameraMove previous = CameraMove::Still;
        for (std::size_t i = 0; i < made.cut.clips.size(); ++i) {
            const Clip& clip = made.cut.clips[i];
            REQUIRE(clip.source == plain.cut.clips[i].source);
            REQUIRE(clip.sourceIn == plain.cut.clips[i].sourceIn);
            CHECK(clip.camera.move != CameraMove::Handheld);  // only ever by hand
            if (amount == 1 && previous != CameraMove::Still) CHECK(clip.camera.move == CameraMove::Still);
            previous = clip.camera.move;
        }
        const auto now = count(made.cut);
        CHECK(now.first > before.first);
        before = now;
    }
    CHECK(before.second >= 3);

    // Made again with a clip the user locked with a move of its own.
    Cut kept = plain.cut;
    const std::size_t mine = kept.clips.size() / 2;
    kept.clips[mine].locked = true;
    kept.clips[mine].camera = {CameraMove::Handheld, 1.7};
    kept.clips[mine].look = {ShotEffect::Comic, 0.6};
    s.options.keepLockedFrom = &kept;
    const AutoEditResult again = autoEdit(s.sources, s.options);
    const auto found = std::find_if(again.cut.clips.begin(), again.cut.clips.end(), [](const Clip& c) { return c.locked; });
    REQUIRE(found != again.cut.clips.end());
    CHECK(found->camera == kept.clips[mine].camera);
    CHECK(found->look == kept.clips[mine].look);
}

TEST_CASE("a long video builds up again and again, uses no footage twice, and is made quickly", "[autoedit][length]") {
    // Ten minutes of video from sixteen minutes of captures.
    Setup s(4, 240.0);
    s.options.beats = music(700.0, 140.0);
    s.options.bodySeconds = 600.0;
    s.options.cameraAmount = 1;
    const auto start = std::chrono::steady_clock::now();
    const AutoEditResult made = autoEdit(s.sources, s.options);
    const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    INFO(made.error << " took " << took << " s, " << made.cut.clips.size() << " shots");
    REQUIRE(made.error.empty());
    REQUIRE(validateProject(s.asProject(made.cut)).empty());
    CHECK(static_cast<double>(made.cut.bodyFrames()) / 60.0 == Catch::Approx(600.0).margin(5.0));
    CHECK(took < 60.0);

    std::map<std::string, std::vector<std::pair<Time, Time>>> shown;
    for (const Clip& clip : made.cut.clips) shown[clip.source].emplace_back(clip.sourceIn, clip.sourceIn + Time::fromSecondsRounded(clipSourceFrames(clip, clip.durationFrames) / 60.0 - 0.001));
    for (auto& [id, parts] : shown) {
        std::sort(parts.begin(), parts.end());
        for (std::size_t i = 1; i < parts.size(); ++i) REQUIRE(parts[i].first >= parts[i - 1].second);
    }
    // Neither a crawl nor flicker for minutes on end: every five minutes hold
    // both long shots and short ones.
    for (std::int64_t from = 0; from + 18000 <= made.cut.bodyFrames(); from += 18000) {
        std::int64_t longest = 0, shortest = 100000;
        for (const Clip& clip : made.cut.clips) {
            if (clip.timelineFrame < from || clip.timelineFrame >= from + 18000) continue;
            longest = std::max(longest, clip.durationFrames);
            shortest = std::min(shortest, clip.durationFrames);
        }
        CHECK(longest >= 90);
        CHECK(shortest <= 45);
    }
}

TEST_CASE("with no limit the edit is as long as the footage lasts", "[autoedit][length]") {
    Setup s(3, 60.0);
    s.options.beats = music(400.0);
    const double all = footageSeconds(s.sources, false), fights = footageSeconds(s.sources, true);
    CHECK(all > 120.0);
    CHECK(all <= 180.0);
    CHECK(fights > 0.0);
    CHECK(fights < all);
    s.sources[0].marks.push_back({MarkKind::Never, Time{}, Time::fromSeconds(60)});
    CHECK(footageSeconds(s.sources, false) < all - 30.0);
    s.sources[0].marks.clear();

    s.options.bodySeconds = all;
    s.options.allFootage = true;
    const AutoEditResult made = autoEdit(s.sources, s.options);
    REQUIRE(made.error.empty());
    const double seconds = static_cast<double>(made.cut.bodyFrames()) / 60.0;
    CHECK(seconds > all * 0.85);  // not half of it left in scraps too short to use
    CHECK(seconds <= all + 2.0);
    for (const std::string& note : made.notes) {
        CHECK(note.find("instead of") == std::string::npos);
        CHECK(note.find("shorter edit") == std::string::npos);
    }
    // Asking for far more than there is, in seconds, does not give more.
    s.options.allFootage = false;
    s.options.bodySeconds = 1000.0;
    CHECK(static_cast<double>(autoEdit(s.sources, s.options).cut.bodyFrames()) / 60.0 <= seconds + 1.0);
}

TEST_CASE("a card in the way of the user's own text moves on instead of being left out", "[autoedit][callouts][textcards]") {
    Setup setup(6, 120.0);
    setup.options.callouts = {"ONE", "", "THREE"};
    const AutoEditResult first = autoEdit(setup.sources, setup.options);
    REQUIRE(first.error.empty());
    const auto find = [](const Cut& cut, const std::string& id) -> const Overlay* {
        for (const Overlay& o : cut.overlays) {
            if (o.id == id) return &o;
        }
        return nullptr;
    };
    REQUIRE(find(first.cut, "callout1"));
    CHECK_FALSE(find(first.cut, "callout2"));  // no words, no card
    const Overlay* third = find(first.cut, "callout3");
    REQUIRE(third);
    // A text of the user's lies right where the third card was.
    Cut kept = first.cut;
    Overlay own = *third;
    own.id = "text1";
    own.locked = true;
    kept.overlays = {own};
    setup.options.keepLockedFrom = &kept;
    const AutoEditResult second = autoEdit(setup.sources, setup.options);
    REQUIRE(second.error.empty());
    const Overlay* moved = find(second.cut, "callout3");
    REQUIRE(moved);
    CHECK((moved->timelineFrame >= own.endFrame() || moved->endFrame() <= own.timelineFrame));
}
