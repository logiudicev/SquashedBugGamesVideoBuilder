// The export queue starts real tbr_studio processes; this test waits for them.

#include "app/ExportQueue.hpp"
#include "media/ImageFile.hpp"
#include "media/MediaInfo.hpp"
#include "media/TestPattern.hpp"

#include <SDL3/SDL.h>
#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>

using namespace tbr;
namespace fs = std::filesystem;

TEST_CASE("exports run in the background, report progress and can be canceled", "[export]") {
    const fs::path dir = fs::temp_directory_path() / ("tbr_export_test_" + std::to_string(std::rand()));
    fs::create_directories(dir);
    media::MovieSettings source;
    source.width = 320;
    source.height = 180;
    source.speed = media::EncodeSpeed::Draft;
    REQUIRE(media::writeTestPattern(dir / "bars.mp4", source, 1).empty());

    Project project;
    project.name = "Queue test: demo";
    project.sources.push_back({"bars", dir / "bars.mp4", false, 1.0, ColorOverride::Auto, RangeOverride::Auto, {}, {}, {}, {}});
    Cut cut;
    cut.id = "main";
    Clip clip;
    clip.id = "c1";
    clip.source = "bars";
    clip.durationFrames = 20;
    cut.clips.push_back(clip);
    cut.endCard.durationFrames = 10;
    project.cuts.push_back(cut);

    const char* backendEnv = std::getenv("TBR_TEST_BACKEND");
    ExportQueue queue;
    queue.configure(TBR_SOURCE_DIR, fs::path(TBR_SOURCE_DIR) / "config" / "brand_config.json",
                    backendEnv && *backendEnv ? backendEnv : "auto");
    CHECK(queue.add(project, "main", {}, dir / "out", true) == "choose at least one format to export");
    {
        // A moved capture is named before anything starts.
        Project moved = project;
        moved.sources[0].file = dir / "moved.mp4";
        const std::string error = queue.add(moved, "main", {*findOutputPreset("16x9-1080p")}, dir / "out", true);
        CHECK(error.starts_with("Cannot export: moved.mp4 is missing."));
        CHECK(queue.addStill(moved, "main", *findOutputPreset("16x9-1080p"), 0, dir / "out") == error);
        CHECK(queue.jobs().empty());
        // So is a voice-over or a picture: without it the video is not the one that was made.
        Project voiced = project;
        AudioClip voice;
        voice.id = "voice";
        voice.file = dir / "voice-over.wav";
        voice.durationFrames = 10;
        voiced.cuts[0].audioClips.push_back(voice);
        CHECK(queue.add(voiced, "main", {*findOutputPreset("16x9-1080p")}, dir / "out", true).starts_with("Cannot export: voice-over.wav is missing."));
        Project pictured = project;
        Overlay mark;
        mark.id = "mark";
        mark.kind = OverlayKind::Picture;
        mark.file = dir / "watermark.png";
        mark.durationFrames = 10;
        pictured.cuts[0].overlays.push_back(mark);
        CHECK(queue.add(pictured, "main", {*findOutputPreset("16x9-1080p")}, dir / "out", true).starts_with("Cannot export: watermark.png is missing."));
        CHECK(queue.jobs().empty());
    }

    const std::vector<OutputPreset> presets = {*findOutputPreset("16x9-1080p"), *findOutputPreset("9x16-1080p")};
    REQUIRE(queue.add(project, "main", presets, dir / "out", true).empty());
    REQUIRE(queue.jobs().size() == 2);
    // Names are distinct, versioned, and free of characters that trouble file systems.
    CHECK(queue.jobs()[0].output.filename() == "TBR_Queue-test-demo_main_16x9-1080p_60fps_v01.mp4");
    CHECK(queue.jobs()[1].output.filename() == "TBR_Queue-test-demo_main_9x16-1080p_60fps_v01.mp4");
    // Exported again before the first is written: the next version, never the same file twice.
    REQUIRE(queue.add(project, "main", {presets[0]}, dir / "out", false).empty());
    REQUIRE(queue.jobs().size() == 3);
    CHECK(queue.jobs()[2].output.filename() == "TBR_Queue-test-demo_main_16x9-1080p_60fps_v02.mp4");
    REQUIRE(queue.addStill(project, "main", presets[0], 3, dir / "out").empty());
    REQUIRE(queue.addStill(project, "main", presets[0], 3, dir / "out").empty());
    CHECK(queue.jobs()[3].output.filename() == "TBR_Queue-test-demo_main_16x9-1080p_frame00003.png");
    CHECK(queue.jobs()[4].output.filename() == "TBR_Queue-test-demo_main_16x9-1080p_frame00003_v02.png");

    bool sawProgress = false;
    for (int i = 0; i < 6000 && queue.busy(); ++i) {
        queue.update();
        if (queue.jobs()[0].state == ExportJob::State::Running && queue.jobs()[0].progress > 0.0) sawProgress = true;
        SDL_Delay(20);
    }
    for (const ExportJob& job : queue.jobs()) {
        INFO(job.label << ": " << job.message);
        REQUIRE(job.state == ExportJob::State::Done);
        CHECK(fs::exists(job.output));
        CHECK(job.warning.empty());
        if (job.stillFrame >= 0) continue;  // a picture
        const media::ProbeResult probed = media::probe(job.output);
        REQUIRE(probed.ok());
        CHECK(probed.info->video->duration == rates::fps60.timeOf(30));
    }
    CHECK(sawProgress);
    CHECK(media::probe(queue.jobs()[1].output).info->video->height == 1920);
    // The project snapshot is removed when the batch is finished.
    int leftovers = 0;
    for (const auto& entry : fs::directory_iterator(dir / "out")) leftovers += entry.path().extension() == ".tbrproj";
    CHECK(leftovers == 0);

    // A set of thumbnails is written next to the movies; two queued together never share a folder.
    CHECK(thumbnailFolderName(dir / "out", project, "X", {dir / "out" / "X_Queue-test-demo_thumbnails_v01"}).filename() == "X_Queue-test-demo_thumbnails_v02");
    REQUIRE(queue.addThumbnails(project, "main", dir / "out").empty());
    CHECK(queue.jobs().back().output.filename() == "TBR_Queue-test-demo_thumbnails_v01");
    for (int i = 0; i < 6000 && queue.busy(); ++i) {
        queue.update();
        SDL_Delay(20);
    }
    INFO(queue.jobs().back().message);
    REQUIRE(queue.jobs().back().state == ExportJob::State::Done);
    {
        std::string imageError;
        const media::Image thumbnail = media::loadImage(queue.jobs().back().output / "youtube-A-big-hit.jpg", imageError);
        CHECK(thumbnail.width == 3840);
        CHECK(thumbnail.height == 2160);
    }

    // One frame at full size, as a picture.
    REQUIRE(queue.addStill(project, "main", presets[1], 12, dir / "out").empty());
    CHECK(queue.jobs().back().output.filename() == "TBR_Queue-test-demo_main_9x16-1080p_frame00012.png");
    for (int i = 0; i < 6000 && queue.busy(); ++i) {
        queue.update();
        SDL_Delay(20);
    }
    INFO(queue.jobs().back().message);
    REQUIRE(queue.jobs().back().state == ExportJob::State::Done);
    {
        std::string imageError;
        const media::Image still = media::loadImage(queue.jobs().back().output, imageError);
        CHECK(still.width == 1080);
        CHECK(still.height == 1920);
    }

    // Another export of the same thing gets the next version number (two are written by now).
    REQUIRE(queue.add(project, "main", {presets[0]}, dir / "out", true).empty());
    CHECK(queue.jobs().back().output.filename() == "TBR_Queue-test-demo_main_16x9-1080p_60fps_v03.mp4");
    // Cancel it as soon as it is running: nothing may be left behind.
    for (int i = 0; i < 500 && queue.jobs().back().state == ExportJob::State::Waiting; ++i) {
        queue.update();
        SDL_Delay(5);
    }
    queue.cancelAll();
    CHECK(queue.jobs().back().state == ExportJob::State::Canceled);
    CHECK_FALSE(queue.busy());
    CHECK_FALSE(fs::exists(queue.jobs().back().output));
    fs::path part = queue.jobs().back().output;
    part += ".part";
    CHECK_FALSE(fs::exists(part));

    // A capture that is there but cannot be read fails with the reason, and the queue carries on.
    { std::ofstream(dir / "broken.mp4") << "not a movie"; }
    Project broken = project;
    broken.sources[0].file = dir / "broken.mp4";
    REQUIRE(queue.add(broken, "main", {presets[0]}, dir / "out", true).empty());
    for (int i = 0; i < 3000 && queue.busy(); ++i) {
        queue.update();
        SDL_Delay(10);
    }
    CHECK(queue.jobs().back().state == ExportJob::State::Failed);
    CHECK(queue.jobs().back().message.find("cannot open") != std::string::npos);
    queue.clearFinished();
    CHECK(queue.jobs().empty());
    fs::remove_all(dir);
}

TEST_CASE("what an export says it left out is kept, whatever the warning holds", "[export]") {
    CHECK(exportWarning("warning: Sound voice.wav not used: cannot open it") == "Sound voice.wav not used: cannot open it");
    // A percent sign in a text or a file name is no progress line.
    CHECK(exportWarning("warning: Text \"100% UNCUT\": the font lacks 1 of its characters") == "Text \"100% UNCUT\": the font lacks 1 of its characters");
    CHECK(exportWarning("Wrote out/trailer.mp4").empty());
    CHECK(exportWarning("progress 0.42").empty());
    CHECK(exportWarning("libEGL warning: DRI3 error").empty());
}
