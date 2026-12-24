#include "core/BrandConfig.hpp"
#include "core/PathText.hpp"
#include "core/Project.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>

using namespace tbr;
using Catch::Matchers::ContainsSubstring;
namespace fs = std::filesystem;

namespace {

Project sample(const fs::path& dir) {
    Project project;
    project.name = "Launch trailer";
    project.frameRate = rates::fps59_94;
    project.seed = 18446744073709551615ull;  // the largest seed must survive a round trip
    project.music = dir / "music" / "theme.wav";
    project.musicGainDb = -3.5;
    project.gameSoundGainDb = -6.0;
    project.effectsGainDb = 2.5;
    project.musicIn = Time{123456789};
    project.musicCredit = {true, "We're Comin' For Ya", "Vincent Renzo LoGiudice", "Titans: Blood Rage OST"};
    project.sources.push_back({"boss", dir / "captures" / "boss fight.mp4", true, 1.08, ColorOverride::BT601, RangeOverride::Full, {}, {}, {}, {{0.0, 0.0, 0.3, 0.1}}});
    project.sources.push_back({"intro", dir / "captures" / "intro.mkv", false, 1.0, ColorOverride::Auto, RangeOverride::Auto, {}, {}, {}, {}});

    project.sources[0].trim = EdgeTrim{0.15, 0.0, 0.05, 0.02};
    project.sources[0].covers = {{0.5, 0.75, 0.25, 0.125}};
    project.sources[0].marks = {{MarkKind::Never, Time{kTicksPerSecond * 3}, Time{kTicksPerSecond * 5 + 11}},
                                {MarkKind::Must, Time{kTicksPerSecond * 40}, Time{kTicksPerSecond * 42}},
                                {MarkKind::Allow, Time{kTicksPerSecond * 50}, Time{kTicksPerSecond * 61}}};

    Cut cut;
    cut.id = "main";
    cut.name = "Trailer 60s";
    Clip a;
    a.id = "c1";
    a.source = "intro";
    a.timelineFrame = 0;
    a.durationFrames = 90;
    a.locked = true;
    a.framing["9:16"] = Framing{FramingMode::BlurFit, 0.5, 0.5, 1.0, {}, {}};
    Clip b;
    b.id = "c2";
    b.source = "boss";
    b.sourceIn = Time{kTicksPerSecond * 12 + 7};
    b.timelineFrame = 90;
    b.durationFrames = 45;
    b.speed = 0.4;
    b.gameAudioMuted = true;
    b.framing["9:16"] = Framing{FramingMode::Fill, 0.62, 0.5, 1.25, {}, {{0, 0.4}, {30, 0.7}}};
    b.transition = Transition{TransitionType::WhipLeft, 12};
    b.ramp = SpeedRamp{true, 20, 18, 0.35, 1.8};
    b.impact = ImpactFrame{true, 12, 7, 1.5};
    cut.clips = {a, b};
    Overlay text;
    text.id = "t1";
    text.text = "BRUTAL 2.5D COMBAT\nNO MERCY";
    text.style = "title";
    text.anchor = Anchor::Center;
    text.animation = TextAnimation::Glitch;
    text.timelineFrame = 30;
    text.durationFrames = 60;
    Overlay logo;
    logo.id = "l1";
    logo.kind = OverlayKind::GameLogo;
    logo.anchor = Anchor::TopRight;
    logo.scale = 0.5;
    logo.durationFrames = 135;
    cut.overlays = {text, logo};
    cut.soundEffects.push_back({"fx1", SfxKind::Whoosh, 90, -3.0, true});
    cut.soundEffects.push_back({"fx2", SfxKind::Riser, 135, 0.0, false});
    cut.endCard.callToAction = 2;
    project.cuts.push_back(cut);
    return project;
}

std::string errorOf(const std::string& json) { return parseProject(json, fs::temp_directory_path()).error; }

}  // namespace

TEST_CASE("a project survives saving and loading unchanged", "[project]") {
    const fs::path dir = fs::temp_directory_path() / ("tbr_project_test_" + std::to_string(std::rand()));
    fs::create_directories(dir);
    Project project = sample(dir);
    project.edit = {0, 22.5, 2, 174.0, 3, false, false};
    REQUIRE(validateProject(project).empty());
    const fs::path file = dir / "trailer.tbrproj";
    REQUIRE_FALSE(saveProject(project, file));

    const ProjectLoadResult loaded = loadProject(file);
    INFO(loaded.error);
    REQUIRE(loaded.ok());
    CHECK(*loaded.project == project);
    // Marks are written only for footage that has them.
    const std::string marksJson = projectToJson(project, dir);
    CHECK(marksJson.find("\"marks\"") == marksJson.rfind("\"marks\""));
    CHECK(marksJson.find("\"kind\": \"must\"") != std::string::npos);

    // The project's own brand values round trip, with the logo kept beside the project.
    {
        Project branded = project;
        // Kept in canonical form (keys sorted), as the editor makes it.
        branded.brandOverrides = brandOverridePaths("{\"game\":{\"title\":\"Squash Kart\",\"logo\":\"" + pathToUtf8(dir / "art" / "kart.png") + "\"}}", dir, true);
        REQUIRE_FALSE(saveProject(branded, file));
        const ProjectLoadResult again = loadProject(file);
        INFO(again.error);
        REQUIRE(again.ok());
        CHECK(*again.project == branded);
        std::ifstream in(file);
        const std::string onDisk((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        CHECK(onDisk.find("\"art/kart.png\"") != std::string::npos);
        CHECK(projectToJson(project, dir).find("\"brand\"") == std::string::npos);  // none: not written
    }

    // Per-shape places round trip, and only overlays that have them write them.
    {
        Project placed = project;
        placed.cuts.front().overlays.front().perShape["9:16"] = {Anchor::Top, 0.75};
        placed.cuts.front().overlays.front().perShape["1:1"] = {Anchor::BottomRight, 1.5};
        REQUIRE_FALSE(saveProject(placed, file));
        const ProjectLoadResult again = loadProject(file);
        REQUIRE(again.ok());
        CHECK(*again.project == placed);
        const Overlay& o = again.project->cuts.front().overlays.front();
        CHECK(o.placedFor(AspectClass::Vertical9x16).anchor == Anchor::Top);
        CHECK(o.placedFor(AspectClass::Vertical9x16).scale == 0.75);
        CHECK(o.placedFor(AspectClass::Landscape16x9).anchor == o.anchor);
        CHECK(o.placedFor(AspectClass::Landscape16x9).scale == o.scale);
        const std::string json = projectToJson(placed, dir);
        CHECK(json.find("\"per_shape\"") == json.rfind("\"per_shape\""));
    }

    // Every arrival animation keeps its name through a save.
    for (TextAnimation animation : {TextAnimation::Auto, TextAnimation::Fade, TextAnimation::Slam, TextAnimation::Rise,
                                    TextAnimation::Glitch, TextAnimation::Wipe, TextAnimation::Letters}) {
        Project changed = project;
        changed.cuts.front().overlays.front().animation = animation;
        const ProjectLoadResult again = parseProject(projectToJson(changed, dir), dir);
        INFO(again.error);
        REQUIRE(again.ok());
        CHECK(again.project->cuts.front().overlays.front().animation == animation);
    }
    CHECK_THAT(errorOf(R"({"schema_version":1,"cuts":[{"id":"m","overlays":[{"id":"o","text":"A","animation":"letter","timeline_frame":0,"duration_frames":5}]}]})"),
               ContainsSubstring("animation"));

    // Paths are stored relative to the project file, so the folder can be moved.
    const std::string text = projectToJson(project, dir);
    CHECK_THAT(text, ContainsSubstring("\"captures/boss fight.mp4\""));
    CHECK_THAT(text, !ContainsSubstring(dir.filename().string()));
    fs::remove_all(dir);
}

TEST_CASE("timeline queries", "[project]") {
    const Project project = sample("/p");
    const Cut& cut = project.cuts.front();
    CHECK(cut.bodyFrames() == 135);
    CHECK(cut.totalFrames() == 135 + 210);
    REQUIRE(cut.clipAt(0));
    CHECK(cut.clipAt(0)->id == "c1");
    CHECK(cut.clipAt(89)->id == "c1");
    CHECK(cut.clipAt(90)->id == "c2");
    CHECK(cut.clipAt(134)->id == "c2");
    CHECK(cut.clipAt(135) == nullptr);
    CHECK(cut.clipAt(-1) == nullptr);
    CHECK(cut.clips[1].framingFor(AspectClass::Vertical9x16).centerX == 0.62);
    CHECK(cut.clips[1].framingFor(AspectClass::Square1x1) == Framing{});
    CHECK(project.findSource("boss") != nullptr);
    CHECK(project.findSource("nope") == nullptr);
    CHECK(project.findCut("main") == &cut);
}

TEST_CASE("a song title is taken from the music file's name", "[project]") {
    CHECK(songTitleFromFile("/music/We're Comin' For Ya - Rev2 Oct 2025 - v2.mp3") == "We're Comin' For Ya");
    CHECK(songTitleFromFile("theme.wav") == "theme");
    CHECK(songTitleFromFile("A-B.flac") == "A-B");
}

TEST_CASE("the smallest valid project", "[project]") {
    const ProjectLoadResult result = parseProject(R"({"schema_version": 1})", "/p");
    INFO(result.error);
    REQUIRE(result.ok());
    CHECK(result.project->frameRate == rates::fps60);
    CHECK(result.project->cuts.empty());
}

TEST_CASE("mistakes are reported with the exact location", "[project]") {
    CHECK_THAT(errorOf("{"), ContainsSubstring("not valid JSON"));
    CHECK_THAT(errorOf("[]"), ContainsSubstring("the document must be an object"));
    CHECK_THAT(errorOf("{}"), ContainsSubstring("schema_version is missing"));
    CHECK_THAT(errorOf(R"({"schema_version": 3})"), ContainsSubstring("newer than this build"));
    CHECK_THAT(errorOf(R"({"schema_version":1,"frame_rate":[61,7]})"), ContainsSubstring("frame_rate is not a supported"));
    CHECK_THAT(errorOf(R"({"schema_version":1,"frame_rate":60})"), ContainsSubstring("frame_rate must be two whole numbers"));
    CHECK_THAT(errorOf(R"({"schema_version":1,"sources":[{"id":"a"}]})"), ContainsSubstring("sources[0].file is missing"));
    CHECK_THAT(errorOf(R"({"schema_version":1,"sources":[{"id":"a","file":"x.mp4"},{"id":"a","file":"y.mp4"}]})"),
               ContainsSubstring("sources[1].id \"a\" is used twice"));
    CHECK_THAT(errorOf(R"({"schema_version":1,"sources":[{"id":"a","file":"x.mp4","hud_crop":2}]})"),
               ContainsSubstring("sources[0].hud_crop must be between 1 and 1.15"));
    CHECK_THAT(errorOf(R"({"schema_version":1,"sources":[{"id":"a","file":"x.mp4","color_matrix":"pal"}]})"),
               ContainsSubstring("expected one of: auto, bt709, bt601"));

    const std::string head = R"({"schema_version":1,"sources":[{"id":"a","file":"x.mp4"}],"cuts":[{"id":"m","clips":[)";
    const std::string tail = "]}]}";
    CHECK_THAT(errorOf(head + R"({"id":"c","source":"zzz","timeline_frame":0,"duration_frames":10})" + tail),
               ContainsSubstring("cuts[0].clips[0].source \"zzz\" is not the id of any source"));
    CHECK_THAT(errorOf(head + R"({"id":"c","source":"a","timeline_frame":0,"duration_frames":0})" + tail),
               ContainsSubstring("cuts[0].clips[0].duration_frames must be between 1"));
    CHECK_THAT(errorOf(head + R"({"id":"c","source":"a","timeline_frame":0,"duration_frames":1.5})" + tail),
               ContainsSubstring("duration_frames must be a whole number"));
    CHECK_THAT(errorOf(head + R"({"id":"c","source":"a","timeline_frame":0,"duration_frames":10},)" +
                       R"({"id":"d","source":"a","timeline_frame":5,"duration_frames":10})" + tail),
               ContainsSubstring("cuts[0].clips[1] starts at frame 5, before the previous clip ends at frame 10"));
    CHECK_THAT(errorOf(head + R"({"id":"c","source":"a","timeline_frame":0,"duration_frames":10},)" +
                       R"({"id":"c","source":"a","timeline_frame":10,"duration_frames":10})" + tail),
               ContainsSubstring("is used twice in this cut"));
    CHECK_THAT(errorOf(head + R"({"id":"c","source":"a","timeline_frame":0,"duration_frames":10,"framing":{"21:9":{}}})" + tail),
               ContainsSubstring("framing.21:9 is not an output shape"));
    CHECK_THAT(errorOf(head + R"({"id":"c","source":"a","timeline_frame":0,"duration_frames":10,"framing":{"9:16":{"mode":"stretch"}}})" + tail),
               ContainsSubstring("expected one of: fill, blur_fit, fit"));
    CHECK_THAT(errorOf(R"({"schema_version":1,"cuts":[{"id":"m","overlays":[{"id":"o","timeline_frame":0,"duration_frames":5}]}]})"),
               ContainsSubstring("cuts[0].overlays[0] is a text overlay with no text"));
    CHECK_THAT(errorOf(head + R"({"id":"c","source":"a","timeline_frame":0,"duration_frames":10,"transition":{"type":"wipe"}})" + tail),
               ContainsSubstring("expected one of: cut, whip_left"));
    CHECK_THAT(errorOf(head + R"({"id":"c","source":"a","timeline_frame":0,"duration_frames":10,"transition":{"type":"cut","frames":5}})" + tail),
               ContainsSubstring("is a cut, so its frames must be 0"));
    CHECK_THAT(errorOf(R"({"schema_version":1,"cuts":[{"id":"m","sound_effects":[{"id":"f","kind":"boom","timeline_frame":0}]}]})"),
               ContainsSubstring("expected one of: whoosh, impact, riser"));
    CHECK_THAT(errorOf(head + R"({"id":"c","source":"a","timeline_frame":0,"duration_frames":10,"ramp":{"enabled":true,"slow_at_frame":5,"slow_frames":40}})" + tail),
               ContainsSubstring("ramp.slow_frames must be between 1 and the clip's length"));
    CHECK_THAT(errorOf(R"({"schema_version":1,"sources":[{"id":"a","file":"x.mp4","marks":[{"kind":"maybe","in_ticks":0,"out_ticks":9}]}]})"),
               ContainsSubstring("expected one of: never, must, allow"));
    CHECK_THAT(errorOf(R"({"schema_version":1,"sources":[{"id":"a","file":"x.mp4","marks":[{"kind":"never","in_ticks":9,"out_ticks":9}]}]})"),
               ContainsSubstring("sources[0].marks[0].out_ticks must be after in_ticks"));
    CHECK_THAT(errorOf(R"({"schema_version":1,"sources":[{"id":"a","file":"x.mp4","marks":[{"kind":"must","out_ticks":9}]}]})"),
               ContainsSubstring("sources[0].marks[0].in_ticks is missing"));
    CHECK_THAT(errorOf(R"({"schema_version":1,"cuts":[{"id":"m","overlays":[{"id":"o","text":"A","timeline_frame":0,"duration_frames":5,"per_shape":{"21:9":{}}}]}]})"),
               ContainsSubstring("per_shape.21:9 is not an output shape"));
    CHECK_THAT(errorOf(R"({"schema_version":1,"cuts":[{"id":"m","overlays":[{"id":"o","text":"A","timeline_frame":0,"duration_frames":5,"per_shape":{"9:16":{"scale":40}}}]}]})"),
               ContainsSubstring("per_shape.9:16.scale must be between 0.1 and 10"));
    {
        // A shape given only a new size keeps the usual position, and the other way round.
        const ProjectLoadResult partial = parseProject(
            R"({"schema_version":1,"cuts":[{"id":"m","overlays":[{"id":"o","text":"A","anchor":"left","scale":2,"timeline_frame":0,"duration_frames":5,"per_shape":{"9:16":{"scale":0.5},"1:1":{"anchor":"top"}}}]}]})",
            fs::temp_directory_path());
        REQUIRE(partial.ok());
        const Overlay& o = partial.project->cuts.front().overlays.front();
        CHECK(o.perShape.at("9:16") == OverlayPlacement{Anchor::Left, 0.5});
        CHECK(o.perShape.at("1:1") == OverlayPlacement{Anchor::Top, 2.0});
    }
    CHECK_THAT(errorOf(R"({"schema_version":1,"brand":{"colors":{"primary":"red"}}})"), ContainsSubstring("brand has a mistake: \"colors.primary\" is \"red\""));
    CHECK_THAT(errorOf(R"({"schema_version":1,"brand":["x"]})"), ContainsSubstring("brand must be an object"));
    CHECK(parseProject(R"({"schema_version":1,"brand":{}})", fs::temp_directory_path()).project->brandOverrides.empty());
    CHECK_THAT(loadProject("/no/such/file.tbrproj").error, ContainsSubstring("cannot open"));

    // An invalid project built in memory is refused rather than written.
    Project broken = sample("/p");
    broken.cuts[0].clips[1].timelineFrame = 10;
    Project badMark = sample("/p");
    badMark.sources[1].marks = {{MarkKind::Must, Time{100}, Time{50}}};
    CHECK_THAT(validateProject(badMark), ContainsSubstring("sources[1].marks must end after they start"));
    badMark.sources[1].marks.assign(kMaxSourceMarks + 1, SourceMark{MarkKind::Never, Time{0}, Time{1}});
    CHECK_THAT(validateProject(badMark), ContainsSubstring("marks may hold at most 64"));
    Project badKeys = sample("/p");
    badKeys.cuts[0].clips[1].framing["9:16"].keys = {{30, 0.4}, {10, 0.6}};
    CHECK_THAT(validateProject(badKeys), ContainsSubstring("keys must be in frame order"));
    badKeys.cuts[0].clips[1].framing["9:16"].keys = {{10, 1.4}};
    CHECK_THAT(validateProject(badKeys), ContainsSubstring("x must be between 0 and 1"));
    CHECK_THAT(errorOf(R"({"schema_version":1,"cuts":[{"id":"m","clips":[{"id":"c","source":"s","timeline_frame":0,"source_in_ticks":0,"duration_frames":10,"framing":{"9:16":{"keys":[1,2]}}}]}]})"),
               ContainsSubstring("[frame, x] pairs"));
    const auto saved = saveProject(broken, fs::temp_directory_path() / "tbr_should_not_exist.tbrproj");
    REQUIRE(saved);
    CHECK_THAT(*saved, ContainsSubstring("was not saved"));
    CHECK_FALSE(fs::exists(fs::temp_directory_path() / "tbr_should_not_exist.tbrproj"));
}

TEST_CASE("the automatic edit's settings: defaults when absent, mistakes named", "[project]") {
    const char* start = R"({"schema_version":1,"cuts":[{"id":"main"}])";
    const ProjectLoadResult plain = parseProject(std::string(start) + "}", "/");
    REQUIRE(plain.ok());
    CHECK(plain.project->edit == EditChoices{});
    // A project that chose nothing does not mention them.
    CHECK_THAT(projectToJson(*plain.project, "/"), !ContainsSubstring("auto_edit"));

    const ProjectLoadResult some = parseProject(std::string(start) + R"(,"auto_edit":{"bpm":128.5,"kind":2}})", "/");
    INFO(some.error);
    REQUIRE(some.ok());
    CHECK(some.project->edit.bpm == 128.5);
    CHECK(some.project->edit.kind == 2);
    CHECK(some.project->edit.studioCard);

    CHECK_THAT(parseProject(std::string(start) + R"(,"auto_edit":{"kind":7}})", "/").error, ContainsSubstring("kind"));
    CHECK_THAT(parseProject(std::string(start) + R"(,"auto_edit":{"bar_shift":4}})", "/").error, ContainsSubstring("bar_shift"));
    CHECK_THAT(parseProject(std::string(start) + R"(,"auto_edit":{"bpm":-1}})", "/").error, ContainsSubstring("bpm"));
}

TEST_CASE("a character spotlight survives saving and loading unchanged", "[project][spotlight]") {
    const fs::path dir = fs::temp_directory_path() / ("tbr_spotlight_test_" + std::to_string(std::rand()));
    fs::create_directories(dir);
    Project project = sample(dir);
    project.mode = ProjectMode::Spotlight;
    project.links = {{"Wishlist on Steam", "https://store.steampowered.com/app/1", true}, {"Linktree", "https://linktr.ee/x", false}};
    project.spotlight.character = "Kara";
    project.spotlight.subtitle = "The Blade";
    project.spotlight.portrait = dir / "art" / "kara.png";
    project.spotlight.portraitOpacity = 0.7;
    project.spotlight.reveal = RevealStyle::Torn;
    project.spotlight.beatSync = false;
    project.spotlight.cutSpeed = 2.0;
    project.spotlight.coldOpen = false;
    project.spotlight.intensity = Intensity::Wild;
    project.spotlight.look = SpotlightLook::Arcade;
    project.spotlight.endCardSeconds = 10.5;
    project.cuts.front().chapters = {{"Intro", 0}, {"Rising Slash", 720}, {"Finisher", 2400}};
    Move slash{"m1", "Rising Slash", 4.0, {}};
    slash.instances.push_back({"boss", Time{kTicksPerSecond * 3}, Time{kTicksPerSecond * 5 + 11}});
    slash.instances.push_back({"intro", Time{0}, Time{kTicksPerSecond}});
    project.spotlight.moves = {slash, Move{"m2", "", 0.0, {{"boss", Time{kTicksPerSecond * 9}, Time{kTicksPerSecond * 10}}}}};
    REQUIRE(validateProject(project).empty());
    const fs::path file = dir / "spotlight.tbrproj";
    REQUIRE_FALSE(saveProject(project, file));
    const ProjectLoadResult loaded = loadProject(file);
    INFO(loaded.error);
    REQUIRE(loaded.ok());
    CHECK(*loaded.project == project);
    CHECK_THAT(projectToJson(project, dir), ContainsSubstring("\"art/kara.png\""));
    fs::remove_all(dir);
}

TEST_CASE("a version 1 project loads as a trailer", "[project][spotlight]") {
    const ProjectLoadResult result = parseProject(R"({"schema_version": 1, "name": "Old"})", "/p");
    REQUIRE(result.ok());
    CHECK(result.project->mode == ProjectMode::Trailer);
    CHECK(result.project->links.empty());
    CHECK(result.project->spotlight == Spotlight{});
    CHECK_THAT(projectToJson(*result.project, "/p"), ContainsSubstring("\"schema_version\": 2"));
}

TEST_CASE("cut speeds map to shot lengths in beats", "[project][spotlight]") {
    CHECK(beatsPerShotAt(0.5) == 8);
    CHECK(beatsPerShotAt(1.0) == 4);
    CHECK(beatsPerShotAt(2.0) == 2);
    CHECK(beatsPerShotAt(4.0) == 1);
    CHECK(validCutSpeed(0.5));
    CHECK(validCutSpeed(4.0));
    CHECK_FALSE(validCutSpeed(3.0));
    CHECK_FALSE(validCutSpeed(0.0));
}

TEST_CASE("spotlight mistakes are reported", "[project][spotlight]") {
    const std::string sources = R"("sources":[{"id":"a","file":"a.mp4"}])";
    CHECK_THAT(errorOf(R"({"schema_version":2,"mode":"movie"})"), ContainsSubstring("mode"));
    CHECK_THAT(errorOf(R"({"schema_version":2,"spotlight":{"cut_speed":3}})"), ContainsSubstring("cut_speed"));
    CHECK_THAT(errorOf(R"({"schema_version":2,"spotlight":{"portrait_opacity":0.05}})"), ContainsSubstring("portrait_opacity"));
    CHECK_THAT(errorOf(R"({"schema_version":2,"spotlight":{"reveal":"spin"}})"), ContainsSubstring("reveal"));
    CHECK_THAT(errorOf(R"({"schema_version":2,"spotlight":{"intensity":"mild"}})"), ContainsSubstring("intensity"));
    CHECK_THAT(errorOf(R"({"schema_version":2,"spotlight":{"look":"sepia"}})"), ContainsSubstring("look"));
    CHECK_THAT(errorOf(R"({"schema_version":2,"spotlight":{"end_card_seconds":45}})"), ContainsSubstring("end_card_seconds"));
    CHECK_THAT(errorOf(R"({"schema_version":2,"cuts":[{"id":"c","chapters":[{"title":"A","frame":50},{"title":"B","frame":10}]}]})"),
               ContainsSubstring("before the chapter before it"));
    CHECK_THAT(errorOf(R"({"schema_version":2,)" + sources + R"(,"spotlight":{"moves":[{"id":"m","instances":[{"source":"b","in_ticks":0,"out_ticks":10}]}]}})"),
               ContainsSubstring("source"));
    CHECK_THAT(errorOf(R"({"schema_version":2,)" + sources + R"(,"spotlight":{"moves":[{"id":"m","instances":[{"source":"a","in_ticks":10,"out_ticks":10}]}]}})"),
               ContainsSubstring("ends before it starts"));
    CHECK_THAT(errorOf(R"({"schema_version":2,"spotlight":{"moves":[{"id":"m"},{"id":"m"}]}})"), ContainsSubstring("m"));
}

TEST_CASE("songs after the first, the crossfade and the music plan round trip", "[project][music]") {
    const fs::path dir = fs::temp_directory_path() / "tbr_music_plan";
    Project project = sample(dir);
    project.music = dir / "music" / "one.mp3";
    project.moreMusic = {dir / "music" / "two.mp3", dir / "three.wav"};
    project.musicCrossfadeSeconds = 1.25;
    project.musicPlan = {{0, Time{}, Time{}, Time::fromSeconds(60)},
                         {1, Time::fromSecondsRounded(0.9), Time::fromSeconds(60), Time::fromSeconds(88)},
                         {2, Time{}, Time::fromSeconds(148), Time::fromSeconds(30)}};
    REQUIRE(validateProject(project).empty());
    const std::string text = projectToJson(project, dir);
    CHECK(text.find("music/two.mp3") != std::string::npos);
    const ProjectLoadResult loaded = parseProject(text, dir);
    REQUIRE(loaded.project);
    CHECK(loaded.project->moreMusic == project.moreMusic);
    CHECK(loaded.project->musicCrossfadeSeconds == 1.25);
    CHECK(loaded.project->musicPlan == project.musicPlan);
}

TEST_CASE("a broken music plan is refused", "[project][music]") {
    const std::string music = R"("music":{"file":"a.mp3")";
    CHECK_THAT(errorOf(R"({"schema_version":2,)" + music + R"(,"plan":[{"track":1,"at_ticks":0,"length_ticks":10}]}})"), ContainsSubstring("track"));
    CHECK_THAT(errorOf(R"({"schema_version":2,)" + music + R"(,"plan":[{"track":0,"at_ticks":5,"length_ticks":10}]}})"), ContainsSubstring("start at zero"));
    CHECK_THAT(errorOf(R"({"schema_version":2,)" + music +
                       R"(,"plan":[{"track":0,"at_ticks":0,"length_ticks":10},{"track":0,"at_ticks":11,"length_ticks":10}]}})"),
               ContainsSubstring("where the piece before it ends"));
    CHECK_THAT(errorOf(R"({"schema_version":2,)" + music + R"(,"crossfade_seconds":9}})"), ContainsSubstring("crossfade_seconds"));
    CHECK_THAT(errorOf(R"({"schema_version":2,"music":{"file":"","then":[{"file":"b.mp3"}]}})"), ContainsSubstring("first song"));
}

TEST_CASE("a link still being typed is kept", "[project][spotlight]") {
    // The editor adds a link before its address is typed; the project keeps it.
    auto result = parseProject(R"({"schema_version":2,"links":[{"label":"Wishlist","url":""}]})", fs::temp_directory_path());
    REQUIRE(result.project);
    REQUIRE(result.project->links.size() == 1);
    CHECK(result.project->links[0].url.empty());
    CHECK(validateProject(*result.project).empty());
}

TEST_CASE("each cut's own timing is checked and read", "[project][cuts]") {
    const std::string two = R"({"schema_version":2,"music":{"file":"song.wav","in_ticks":100},"seed":5,
        "cuts":[{"id":"main","clips":[]},{"id":"loop","timing":{"music_in_ticks":900,"seed":7,"kind":2,"seconds":15}}]})";
    const ProjectLoadResult loaded = parseProject(two, "/p");
    INFO(loaded.error);
    REQUIRE(loaded.ok());
    const Project& project = *loaded.project;
    CHECK(project.musicIn == Time{100});
    CHECK(project.seed == 5);
    CHECK(project.timingOf(project.cuts[0]).musicIn == Time{100});  // a cut with no timing has the project's
    CHECK(project.cuts[1].timing.musicIn == Time{900});
    CHECK(project.cuts[1].timing.seed == 7);
    CHECK(project.cuts[1].timing.kind == 2);
    CHECK(project.cuts[1].timing.seconds == 15.0);

    // A single cut's timing is ignored: the project's own fields are used.
    const ProjectLoadResult one = parseProject(R"({"schema_version":2,"cuts":[{"id":"main","timing":{"music_in_ticks":900}}]})", "/p");
    REQUIRE(one.ok());
    CHECK(one.project->musicIn == Time{});
    CHECK(one.project->cuts[0].timing == CutTiming{});

    const auto withLoop = [](const std::string& timing) {
        return std::string(R"({"schema_version":2,"cuts":[{"id":"main"},{"id":"loop","timing":)") + timing + "}]}";
    };
    CHECK_THAT(parseProject(withLoop(R"({"kind":3})"), "/").error, ContainsSubstring("kind"));
    CHECK_THAT(parseProject(withLoop(R"({"seconds":-2})"), "/").error, ContainsSubstring("seconds"));
    CHECK_THAT(parseProject(withLoop(R"({"seed":-1})"), "/").error, ContainsSubstring("seed"));
    CHECK_THAT(parseProject(withLoop(R"({"music_plan":[{"at_ticks":0,"length_ticks":10}]})"), "/").error, ContainsSubstring("music.file"));
    CHECK_THAT(parseProject(withLoop(R"(5)"), "/").error, ContainsSubstring("timing"));
}

TEST_CASE("areas that are not action are checked", "[project]") {
    using Catch::Matchers::ContainsSubstring;
    const auto with = [](const std::string& areas) {
        return std::string(R"({"schema_version":2,"sources":[{"id":"a","file":"a.mp4","ignore":)") + areas + "}],\"cuts\":[{\"id\":\"main\"}]}";
    };
    const ProjectLoadResult good = parseProject(with(R"([{"x":0.1,"y":0.0,"width":0.2,"height":0.1}])"), "/p");
    INFO(good.error);
    REQUIRE(good.ok());
    REQUIRE(good.project->sources[0].ignore.size() == 1);
    CHECK(good.project->sources[0].ignore[0] == CoverRect{0.1, 0.0, 0.2, 0.1});
    CHECK_THAT(parseProject(with(R"([{"x":1.5}])"), "/p").error, ContainsSubstring("x"));
    CHECK_THAT(parseProject(with(R"([5])"), "/p").error, ContainsSubstring("ignore"));
    Project project = *good.project;
    project.sources[0].ignore.assign(kMaxCovers + 1, CoverRect{0, 0, 0.1, 0.1});
    CHECK_THAT(validateProject(project), ContainsSubstring("ignore"));
}

TEST_CASE("every transition has a name, a label, a hint, a length and a place in a style", "[project][transitions]") {
    const fs::path dir = fs::temp_directory_path();
    std::set<std::string> labels;
    std::uint32_t inStyles = 0;
    for (int style = 0; style < kTransitionStyleCount - 1; ++style) {  // the built-in ones, not Custom
        const auto pool = transitionPool(static_cast<TransitionStyle>(style), 0);
        CHECK(pool.size() >= 5);
        CHECK(std::string(transitionStyleLabel(static_cast<TransitionStyle>(style))).size() > 2);
        for (TransitionType type : pool) {
            CHECK(type != TransitionType::Cut);
            inStyles |= transitionBit(type);
        }
    }
    for (int i = 0; i < kTransitionTypeCount; ++i) {
        const auto type = static_cast<TransitionType>(i);
        INFO(transitionLabel(type));
        CHECK(labels.insert(transitionLabel(type)).second);  // told apart in the menu
        CHECK(std::string(transitionHint(type)).size() > 10);
        if (type == TransitionType::Cut) continue;
        CHECK(defaultTransitionSeconds(type) >= 0.1);
        CHECK(defaultTransitionSeconds(type) <= 0.6);
        CHECK((inStyles & transitionBit(type)) != 0);  // the automatic edit can use every one
        // Only the dips are silent.
        CHECK(transitionSound(type).has_value() == (type != TransitionType::DipToBlack && type != TransitionType::DipToWhite));
        // Each keeps its name through a save.
        Project project;
        project.sources.push_back({"a", dir / "a.mp4", false, 1.0, ColorOverride::Auto, RangeOverride::Auto, {}, {}, {}, {}});
        Cut cut;
        cut.id = "m";
        cut.clips.push_back({});
        cut.clips.push_back({});
        cut.clips[0].id = "c1";
        cut.clips[1].id = "c2";
        for (Clip& clip : cut.clips) clip.source = "a", clip.durationFrames = 60;
        cut.clips[1].timelineFrame = 60;
        cut.clips[1].transition = {type, 20};
        project.cuts.push_back(cut);
        REQUIRE(validateProject(project).empty());
        const ProjectLoadResult again = parseProject(projectToJson(project, dir), dir);
        INFO(again.error);
        REQUIRE(again.ok());
        CHECK(again.project->cuts.front().clips[1].transition == Transition{type, 20});
    }
    CHECK_FALSE(transitionSound(TransitionType::Cut).has_value());
    // Custom is exactly what was ticked, never a plain cut.
    CHECK(transitionPool(TransitionStyle::Custom, transitionBit(TransitionType::Blinds) | transitionBit(TransitionType::Cut)) ==
          std::vector<TransitionType>{TransitionType::Blinds});
    CHECK(transitionPool(TransitionStyle::Custom, 0).empty());
    CHECK(transitionPool(TransitionStyle::Custom, defaultTransitionPick()) == transitionPool(TransitionStyle::Mixed, 0));
}

TEST_CASE("the automatic transition settings survive a save, and defaults are not written", "[project][transitions]") {
    const fs::path dir = fs::temp_directory_path();
    Project project;
    CHECK(projectToJson(project, dir).find("\"transitions\"") == std::string::npos);
    project.edit.transitions = 3;
    project.edit.transitionStyle = static_cast<int>(TransitionStyle::Custom);
    project.edit.transitionPick = transitionBit(TransitionType::Shutter) | transitionBit(TransitionType::Impact) | transitionBit(TransitionType::WhipUp);
    project.edit.transitionLength = 1.75;
    project.edit.transitionSounds = false;
    project.edit.transitionAtDrop = false;
    project.edit.impacts = 2;
    project.edit.hook = false;
    project.edit.hookText = "THIS BOSS HAS \"NO\" MERCY";
    project.edit.opening = 2;
    // The music's big moment, placed by hand: written only then.
    CHECK(projectToJson(project, dir).find("\"drop\"") == std::string::npos);
    project.edit.drop = 102.375;
    const std::string json = projectToJson(project, dir);
    CHECK(json.find("\"drop\"") != std::string::npos);
    CHECK(json.find("\"shutter\"") != std::string::npos);  // ticked ones by name, so they survive new types
    const ProjectLoadResult again = parseProject(json, dir);
    INFO(again.error);
    REQUIRE(again.ok());
    CHECK(again.project->edit == project.edit);
    for (int style = 0; style < kTransitionStyleCount; ++style) {
        Project styled;
        styled.edit.transitionStyle = style;
        const ProjectLoadResult loaded = parseProject(projectToJson(styled, dir), dir);
        REQUIRE(loaded.ok());
        CHECK(loaded.project->edit.transitionStyle == style);
    }
    // Out of range values are refused or brought into range, never kept as they are.
    const ProjectLoadResult wild = parseProject(R"({"schema_version":1,"auto_edit":{"transitions":{"amount":9,"length":7}}})", dir);
    if (wild.ok()) {
        CHECK(wild.project->edit.transitions <= 3);
        CHECK(wild.project->edit.transitionLength <= 2.0);
    }
    CHECK_FALSE(parseProject(R"({"schema_version":1,"auto_edit":{"transitions":{"pick":["no_such_effect"]}}})", dir).ok());
}

TEST_CASE("an impact frame is saved with its clip, left out when there is none, and checked", "[project][impact]") {
    const fs::path dir = fs::temp_directory_path();
    Project project;
    project.sources.push_back({"a", dir / "a.mp4", false, 1.0, ColorOverride::Auto, RangeOverride::Auto, {}, {}, {}, {}});
    Cut cut;
    cut.id = "main";
    Clip plain;
    plain.id = "c1";
    plain.source = "a";
    plain.durationFrames = 60;
    Clip hit = plain;
    hit.id = "c2";
    hit.timelineFrame = 60;
    hit.impact = ImpactFrame{true, 20, 8, 1.25};
    cut.clips = {plain, hit};
    project.cuts.push_back(cut);
    REQUIRE(validateProject(project).empty());
    const std::string json = projectToJson(project, dir);
    CHECK(json.find("\"impact\"") != std::string::npos);
    CHECK(json.find("\"impact\"") == json.rfind("\"impact\""));  // only the clip that has one
    const ProjectLoadResult again = parseProject(json, dir);
    INFO(again.error);
    REQUIRE(again.ok());
    CHECK(again.project->cuts.front().clips[0].impact == ImpactFrame{});
    CHECK(again.project->cuts.front().clips[1].impact == hit.impact);

    // A hit placed past the end of a clip is not an error: it is simply not played.
    project.cuts.front().clips[1].impact.atFrame = 500;
    CHECK(validateProject(project).empty());
    project.cuts.front().clips[1].impact.holdFrames = 0;
    CHECK_THAT(validateProject(project), ContainsSubstring("impact.hold_frames"));
    project.cuts.front().clips[1].impact = ImpactFrame{true, 20, 8, 9.0};
    CHECK_THAT(validateProject(project), ContainsSubstring("impact.strength"));
}

TEST_CASE("every song is credited once, when it is first heard", "[project][music][credit]") {
    const Rate rate = rates::fps60;
    const auto at = [](std::size_t track, int from, int length) { return MusicPiece{track, Time{}, Time::fromSeconds(from), Time::fromSeconds(length)}; };
    // One song, as it always was: 0.6 s in, or just after the opening cards, for 5 s.
    CHECK(creditTimes({}, Time{}, rate, 0, 3600) == std::vector<CreditTime>{{0, 36, 300}});
    CHECK(creditTimes({}, Time{}, rate, 240, 3600) == std::vector<CreditTime>{{0, 258, 300}});
    // Three songs, the first of them coming back: no second credit for it.
    CHECK(creditTimes({at(0, 0, 20), at(1, 20, 20), at(0, 40, 10), at(2, 50, 20)}, Time{}, rate, 0, 3600) ==
          std::vector<CreditTime>{{0, 36, 300}, {1, 1200, 300}, {2, 3000, 300}});
    // A video that starts in the second song credits that one, not the first.
    CHECK(creditTimes({at(0, 0, 20), at(1, 20, 20), at(2, 40, 20)}, Time::fromSeconds(25), rate, 0, 3600) ==
          std::vector<CreditTime>{{1, 36, 300}, {2, 900, 300}});
    // Quick changes: each stays long enough to read, none over another, none is lost.
    const auto quick = creditTimes({at(0, 0, 2), at(1, 2, 2), at(2, 4, 20)}, Time{}, rate, 0, 3600);
    REQUIRE(quick.size() == 3);
    for (std::size_t i = 0; i < quick.size(); ++i) {
        CHECK(quick[i].frames >= 150);
        if (i > 0) CHECK(quick[i].start >= quick[i - 1].start + quick[i - 1].frames);
    }
    // Nothing runs into the end card, and nothing only blinks before it.
    CHECK(creditTimes({at(0, 0, 58), at(1, 58, 20)}, Time{}, rate, 0, 3600).back() == CreditTime{1, 3480, 120});
    CHECK(creditTimes({at(0, 0, 59), at(1, 59, 20)}, Time{}, rate, 0, 3570).size() == 1);
}

TEST_CASE("later songs have credits of their own, filled in where blank", "[project][music][credit]") {
    const fs::path dir = fs::temp_directory_path() / "tbr_credits";
    Project project = sample(dir);
    project.music = dir / "one.mp3";
    project.moreMusic = {dir / "two.mp3", dir / "three.wav"};
    project.moreCredits = {{}, {true, "Third", "Someone Else", ""}};
    project.musicCredit = {true, "First", "The Band", "The Album"};
    const ProjectLoadResult loaded = parseProject(projectToJson(project, dir), dir);
    REQUIRE(loaded.project);
    CHECK(loaded.project->moreCredits == project.moreCredits);
    CHECK(creditFor(*loaded.project, 0) == project.musicCredit);
    CHECK(creditFor(*loaded.project, 1) == MusicCredit{true, songTitleFromFile("two.mp3"), "The Band", "The Album"});
    CHECK(creditFor(*loaded.project, 2) == MusicCredit{true, "Third", "Someone Else", "The Album"});
    // One switch for all of them.
    project.musicCredit.show = false;
    CHECK_FALSE(creditFor(project, 2).visible());
}
