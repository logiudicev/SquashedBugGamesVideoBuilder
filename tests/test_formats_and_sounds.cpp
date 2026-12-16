#include "core/BrandConfig.hpp"
#include "core/EditSession.hpp"
#include "core/OutputPreset.hpp"
#include "core/Project.hpp"
#include "core/Relink.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <fstream>

using namespace tbr;
namespace fs = std::filesystem;

namespace {
fs::path freshFolder(const char* name) {
    const fs::path folder = fs::temp_directory_path() / name;
    fs::remove_all(folder);
    fs::create_directories(folder);
    return folder;
}
}  // namespace

TEST_CASE("export names start with the brand's prefix or the game's initials", "[brand]") {
    BrandConfig brand;
    brand.gameTitle = "Titans: Blood Rage";
    CHECK(exportPrefix(brand) == "TBR");
    brand.gameTitle = "super  mega-game 2";
    CHECK(exportPrefix(brand) == "SMG2");
    brand.filePrefix = "My Studio/Promo_01";
    CHECK(exportPrefix(brand) == "MyStudioPromo_01");
    brand.filePrefix = "///";
    brand.gameTitle.clear();
    CHECK(exportPrefix(brand) == "video");

    // The prefix is kept in the profile.
    const fs::path folder = freshFolder("tbr_brand_prefix_test");
    brand.gameTitle = "Any Game";
    brand.filePrefix = "AG";
    REQUIRE_FALSE(saveBrandConfig(brand, folder / "brand.json"));
    const BrandLoadResult loaded = loadBrandConfig(folder / "brand.json");
    REQUIRE(loaded.ok());
    CHECK(loaded.config->filePrefix == "AG");
    CHECK(loaded.config->gameTitle == "Any Game");
    fs::remove_all(folder);
}

TEST_CASE("output formats can be replaced by a file", "[formats]") {
    resetOutputFormats();
    REQUIRE(outputPresets().size() == 8);
    const fs::path folder = freshFolder("tbr_formats_test");

    // No file: nothing changes and that is not an error.
    CHECK_FALSE(loadOutputFormats(folder / "none.json"));
    CHECK(outputPresets().size() == 8);

    std::ofstream(folder / "formats.json") << R"({ "formats": [
        { "id": "21x9-1080p", "label": "21:9 Banner", "width": 2560, "height": 1080, "platforms": "Steam library" },
        { "id": "story", "width": 720, "height": 1280 } ] })";
    REQUIRE_FALSE(loadOutputFormats(folder / "formats.json"));
    REQUIRE(outputPresets().size() == 2);
    const auto banner = findOutputPreset("21x9-1080p");
    REQUIRE(banner);
    CHECK(banner->label == "21:9 Banner");
    CHECK(banner->width == 2560);
    CHECK(banner->aspect == AspectClass::Landscape16x9);
    CHECK(banner->platforms == "Steam library");
    const auto story = findOutputPreset("story");
    REQUIRE(story);
    CHECK(story->label == "story");
    CHECK(story->aspect == AspectClass::Vertical9x16);
    CHECK_FALSE(findOutputPreset("16x9-1080p"));

    // A wrong file is reported and changes nothing.
    std::ofstream(folder / "odd.json") << R"({ "formats": [ { "id": "odd", "width": 1281, "height": 720 } ] })";
    CHECK(loadOutputFormats(folder / "odd.json"));
    std::ofstream(folder / "twice.json") << R"({ "formats": [ { "id": "a", "width": 640, "height": 360 }, { "id": "a", "width": 640, "height": 360 } ] })";
    CHECK(loadOutputFormats(folder / "twice.json"));
    std::ofstream(folder / "empty.json") << R"({ "formats": [] })";
    CHECK(loadOutputFormats(folder / "empty.json"));
    std::ofstream(folder / "bad.json") << "not json";
    CHECK(loadOutputFormats(folder / "bad.json"));
    CHECK(outputPresets().size() == 2);

    resetOutputFormats();
    CHECK(outputPresets().size() == 8);
    CHECK(nearestAspect(1080, 1350) == AspectClass::Portrait4x5);
    CHECK(nearestAspect(1000, 1000) == AspectClass::Square1x1);
    fs::remove_all(folder);
}

TEST_CASE("the formats file that ships with the program matches the built-in list", "[formats]") {
    resetOutputFormats();
    std::vector<std::string> builtIn;
    for (const OutputPreset& preset : outputPresets()) {
        builtIn.push_back(std::string(preset.id) + "|" + std::string(preset.label) + "|" + std::to_string(preset.width) + "x" +
                          std::to_string(preset.height) + "|" + std::to_string(static_cast<int>(preset.aspect)) + "|" + std::string(preset.platforms));
    }
    REQUIRE_FALSE(loadOutputFormats(fs::path(TBR_SOURCE_DIR) / "config" / "formats.json"));
    std::vector<std::string> shipped;
    for (const OutputPreset& preset : outputPresets()) {
        shipped.push_back(std::string(preset.id) + "|" + std::string(preset.label) + "|" + std::to_string(preset.width) + "x" +
                          std::to_string(preset.height) + "|" + std::to_string(static_cast<int>(preset.aspect)) + "|" + std::string(preset.platforms));
    }
    resetOutputFormats();
    CHECK(shipped == builtIn);
}

TEST_CASE("a project keeps its own effect sounds", "[project][sound]") {
    const fs::path folder = freshFolder("tbr_project_sounds_test");
    std::ofstream(folder / "Big Boom.wav") << "x";
    std::ofstream(folder / "swish.ogg") << "x";

    EditSession session;
    session.newProject();
    CHECK(session.addSound(SfxKind::Impact, folder / "Big Boom.wav"));
    CHECK(session.addSound(SfxKind::Whoosh, folder / "swish.ogg"));
    CHECK_FALSE(session.addSound(SfxKind::Impact, folder / "Big Boom.wav"));  // already there
    CHECK(session.addSound(SfxKind::Riser, folder / "Big Boom.wav"));         // the same file for another kind is fine
    REQUIRE(session.project().sounds.size() == 3);

    // Saved with the project and read back, with paths relative to it.
    REQUIRE_FALSE(session.saveAs(folder / "p.tbrproj"));
    const ProjectLoadResult loaded = loadProject(folder / "p.tbrproj");
    REQUIRE(loaded.ok());
    CHECK(loaded.project->sounds == session.project().sounds);
    std::string text;
    {
        // Closed again before the folder is removed: Windows will not delete an open file.
        std::ifstream in(folder / "p.tbrproj");
        text.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }
    CHECK(text.find("\"file\": \"Big Boom.wav\"") != std::string::npos);
    CHECK(text.find("\"kind\": \"riser\"") != std::string::npos);

    // Removing is one step that undo brings back.
    CHECK(session.removeSound(0));
    CHECK(session.project().sounds.size() == 2);
    CHECK_FALSE(session.removeSound(7));
    session.undo();
    CHECK(session.project().sounds.size() == 3);

    // A sound that has moved is found again like footage is.
    fs::create_directories(folder / "moved");
    fs::rename(folder / "swish.ogg", folder / "moved" / "swish.ogg");
    Project project = session.project();
    CHECK(missingFiles(project) == std::vector<std::string>{"swish.ogg"});
    const RelinkResult relinked = relinkMissing(project, {folder});
    CHECK(relinked.found == 1);
    CHECK(missingFiles(project).empty());

    CHECK(sfxKindFromName("riser") == SfxKind::Riser);
    CHECK_FALSE(sfxKindFromName("boom"));
    CHECK(std::string(sfxKindName(SfxKind::Whoosh)) == "whoosh");
    fs::remove_all(folder);
}

TEST_CASE("a picture can be put on screen and travels with the project", "[project][overlay]") {
    const fs::path folder = freshFolder("tbr_project_picture_test");
    std::ofstream(folder / "award.png") << "x";

    EditSession session;
    session.newProject();
    CHECK(session.addPictureOverlay({}, 0, 60).empty());
    const std::string id = session.addPictureOverlay(folder / "award.png", 30, 120);
    REQUIRE_FALSE(id.empty());
    REQUIRE(session.cut().overlays.size() == 1);
    const Overlay& overlay = session.cut().overlays.front();
    CHECK(overlay.kind == OverlayKind::Picture);
    CHECK(overlay.file == folder / "award.png");
    CHECK(overlay.timelineFrame == 30);

    REQUIRE_FALSE(session.saveAs(folder / "p.tbrproj"));
    const ProjectLoadResult loaded = loadProject(folder / "p.tbrproj");
    REQUIRE(loaded.ok());
    CHECK(loaded.project->cuts.front().overlays == session.cut().overlays);

    // A picture overlay must name a file.
    Project broken = session.project();
    broken.cuts.front().overlays.front().file.clear();
    CHECK_FALSE(parseProject(projectToJson(broken, folder), folder).ok());

    // Moved pictures are found again.
    fs::create_directories(folder / "art");
    fs::rename(folder / "award.png", folder / "art" / "award.png");
    Project project = session.project();
    CHECK(missingFiles(project) == std::vector<std::string>{"award.png"});
    CHECK(relinkMissing(project, {folder}).found == 1);
    CHECK(project.cuts.front().overlays.front().file == folder / "art" / "award.png");
    fs::remove_all(folder);
}

TEST_CASE("any sound can be put on the timeline and travels with the project", "[project][sound]") {
    const fs::path folder = freshFolder("tbr_project_audio_clip_test");
    std::ofstream(folder / "voice.wav") << "x";

    EditSession session;
    session.newProject();
    CHECK(session.addAudioClip({}, 0, 60).empty());
    CHECK(session.addAudioClip(folder / "voice.wav", 0, 0).empty());
    const std::string id = session.addAudioClip(folder / "voice.wav", 30, 120);
    REQUIRE_FALSE(id.empty());
    REQUIRE(session.cut().audioClips.size() == 1);
    CHECK(session.cut().audioClips.front().duckMusic);
    CHECK(session.cut().audioClips.front().endFrame() == 150);

    // Changed by id; a drag is one undo step.
    AudioClip changed = session.cut().audioClips.front();
    changed.gainDb = -6.0;
    changed.duckMusic = false;
    changed.timelineFrame = 45;
    REQUIRE(session.updateAudioClip(changed, true));
    changed.timelineFrame = 60;
    REQUIRE(session.updateAudioClip(changed, true));
    CHECK(session.cut().audioClips.front() == changed);
    changed.id = "nobody";
    CHECK_FALSE(session.updateAudioClip(changed));

    REQUIRE_FALSE(session.saveAs(folder / "p.tbrproj"));
    const ProjectLoadResult loaded = loadProject(folder / "p.tbrproj");
    REQUIRE(loaded.ok());
    CHECK(loaded.project->cuts.front().audioClips == session.cut().audioClips);

    // The automatic editor replaces the shots but leaves the user's sounds alone.
    Cut rolled = session.cut();
    rolled.audioClips.clear();
    REQUIRE(session.applyAutoEdit(rolled, Time{}, 7, {}));
    REQUIRE(session.cut().audioClips.size() == 1);
    CHECK(session.cut().audioClips.front().timelineFrame == 60);

    // A sound must name a file and play for some time.
    Project broken = session.project();
    broken.cuts.front().audioClips.front().file.clear();
    CHECK_FALSE(parseProject(projectToJson(broken, folder), folder).ok());
    broken = session.project();
    broken.cuts.front().audioClips.front().durationFrames = 0;
    CHECK_FALSE(parseProject(projectToJson(broken, folder), folder).ok());

    // Moved sounds are found again.
    fs::create_directories(folder / "audio");
    fs::rename(folder / "voice.wav", folder / "audio" / "voice.wav");
    Project project = session.project();
    CHECK(missingFiles(project) == std::vector<std::string>{"voice.wav"});
    CHECK(relinkMissing(project, {folder}).found == 1);
    CHECK(project.cuts.front().audioClips.front().file == folder / "audio" / "voice.wav");

    REQUIRE(session.removeAudioClip(id));
    CHECK(session.cut().audioClips.empty());
    CHECK_FALSE(session.removeAudioClip(id));
    fs::remove_all(folder);
}

TEST_CASE("sound effects are placed, moved and removed by hand", "[project][sound]") {
    EditSession session;
    session.newProject();
    CHECK(session.addSoundEffect(SfxKind::Riser, -1).empty());
    const std::string id = session.addSoundEffect(SfxKind::Riser, 120);
    REQUIRE_FALSE(id.empty());
    REQUIRE(session.cut().soundEffects.size() == 1);
    // Placed by hand, so a re-roll keeps it.
    CHECK(session.cut().soundEffects.front().locked);
    CHECK(session.cut().soundEffects.front().kind == SfxKind::Riser);

    // An automatic effect that is moved becomes the user's.
    Cut cut = session.cut();
    cut.soundEffects.push_back({"auto1", SfxKind::Whoosh, 40, 0.0, false});
    REQUIRE(session.applyAutoEdit(cut, Time{}, 3, {}));
    SoundEffect moved = session.cut().soundEffects.back();
    REQUIRE_FALSE(moved.locked);
    moved.timelineFrame = 55;
    REQUIRE(session.updateSoundEffect(moved, true));
    CHECK(session.cut().soundEffects.back().timelineFrame == 55);
    CHECK(session.cut().soundEffects.back().locked);
    // ...and can be handed back.
    moved = session.cut().soundEffects.back();
    moved.locked = false;
    REQUIRE(session.updateSoundEffect(moved));
    CHECK_FALSE(session.cut().soundEffects.back().locked);

    // Out-of-range levels are refused and leave no trace.
    moved.gainDb = 40.0;
    CHECK_FALSE(session.updateSoundEffect(moved));
    CHECK(session.cut().soundEffects.back().gainDb == 0.0);
    moved.id = "nobody";
    CHECK_FALSE(session.updateSoundEffect(moved));

    // A new effect never takes an id already in use.
    const std::string second = session.addSoundEffect(SfxKind::Impact, 10);
    CHECK(second != id);
    CHECK(second != "auto1");

    REQUIRE(session.removeSoundEffect(id));
    CHECK(session.cut().soundEffects.size() == 2);
    CHECK_FALSE(session.removeSoundEffect(id));
    session.undo();
    CHECK(session.cut().soundEffects.size() == 3);
}

TEST_CASE("parts of the sound track can be muted, and that is kept with the project", "[project][sound]") {
    const fs::path folder = freshFolder("tbr_project_mute_test");
    EditSession session;
    session.newProject();
    CHECK_FALSE(session.project().muted.any());
    MixMutes muted;
    muted.music = true;
    muted.sounds = true;
    REQUIRE(session.setMuted(muted));
    REQUIRE(session.setSoundsGain(-4.5));
    CHECK_FALSE(session.setSoundsGain(99.0));
    CHECK(session.project().soundsGainDb == -4.5);

    REQUIRE_FALSE(session.saveAs(folder / "p.tbrproj"));
    const ProjectLoadResult loaded = loadProject(folder / "p.tbrproj");
    REQUIRE(loaded.ok());
    CHECK(loaded.project->muted == muted);
    CHECK(loaded.project->soundsGainDb == -4.5);

    session.undo();  // the level
    session.undo();  // the mutes
    CHECK_FALSE(session.project().muted.any());
    fs::remove_all(folder);
}

TEST_CASE("a crop can follow its subject through a shot", "[project][framing]") {
    Framing framing;
    framing.centerX = 0.3;
    CHECK(framing.centerXAt(0) == 0.3);
    CHECK(framing.centerXAt(500) == 0.3);
    // A point every kFollowStep frames; between them the crop glides, and
    // before the first and after the last it holds.
    framing.follow = {0.40, 0.50, 0.44};
    CHECK(framing.centerXAt(0) == 0.40);
    CHECK(std::abs(framing.centerXAt(Framing::kFollowStep / 2) - 0.45) < 1e-9);
    CHECK(std::abs(framing.centerXAt(Framing::kFollowStep) - 0.50) < 1e-9);
    CHECK(std::abs(framing.centerXAt(Framing::kFollowStep * 2) - 0.44) < 1e-9);
    CHECK(std::abs(framing.centerXAt(10000) - 0.44) < 1e-9);
    CHECK(framing.centerXAt(-5) == 0.40);

    // The path is kept with the project.
    const fs::path folder = freshFolder("tbr_project_follow_test");
    std::ofstream(folder / "a.mp4") << "x";
    EditSession session;
    session.newProject();
    const std::string source = session.addSource(folder / "a.mp4");
    REQUIRE_FALSE(source.empty());
    Cut cut = session.cut();
    Clip clip;
    clip.id = "c1";
    clip.source = source;
    clip.durationFrames = 12;
    clip.framing["9:16"] = framing;
    cut.clips.push_back(clip);
    REQUIRE(session.applyAutoEdit(cut, Time{}, 1, {}));
    REQUIRE_FALSE(session.saveAs(folder / "p.tbrproj"));
    const ProjectLoadResult loaded = loadProject(folder / "p.tbrproj");
    REQUIRE(loaded.ok());
    CHECK(loaded.project->cuts.front().clips.front().framingFor(AspectClass::Vertical9x16).follow == framing.follow);

    // Points outside the picture are refused.
    Project broken = session.project();
    broken.cuts.front().clips.front().framing["9:16"].follow = {0.5, 1.5};
    CHECK_FALSE(parseProject(projectToJson(broken, folder), folder).ok());
    fs::remove_all(folder);
}
