#include "core/ExportReport.hpp"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

using namespace tbr;

TEST_CASE("the export report is valid JSON with rounded measurements", "[report]") {
    ExportReport report;
    report.programVersion = "1.2.3";
    report.writtenUtc = "2026-12-02T21:30:00Z";
    report.file = "TBR_demo_main_9x16-1080p_60fps_v01.mp4";
    report.project = "Demo \"quoted\"";
    report.cut = "main";
    report.seed = 42;
    report.preset = "9x16-1080p";
    report.width = 1080;
    report.height = 1920;
    report.framesPerSecond = 60000.0 / 1001.0;
    report.frames = 1800;
    report.seconds = 30.03;
    report.container = "mp4";
    report.videoEncoder = "libx264";
    report.hasSound = true;
    report.loudnessLufs = -14.04;
    report.truePeakDb = -1.37;
    report.warnings = {"the studio logo is missing"};

    const nlohmann::json parsed = nlohmann::json::parse(exportReportToJson(report));
    CHECK(parsed["program"] == "tbr_studio 1.2.3");
    CHECK(parsed["project"] == "Demo \"quoted\"");
    CHECK(parsed["seed"] == 42);
    CHECK(parsed["format"]["height"] == 1920);
    CHECK(parsed["format"]["frames_per_second"] == 59.94);
    CHECK(parsed["sound"]["loudness_lufs"] == -14.0);
    CHECK(parsed["sound"]["true_peak_dbtp"] == -1.4);
    CHECK(parsed["warnings"].size() == 1);
    CHECK_FALSE(parsed.contains("youtube_chapters"));
    CHECK_FALSE(parsed.contains("description"));

    report.hasSound = false;
    report.youtubeChapters = "0:00 Intro\n0:12 Slash\n0:40 End\n";
    report.description = "Steam: https://x.io\n\n" + report.youtubeChapters;
    const nlohmann::json second = nlohmann::json::parse(exportReportToJson(report));
    CHECK(second["sound"].is_null());
    CHECK(second["youtube_chapters"] == report.youtubeChapters);
    CHECK(second["description"] == report.description);
    CHECK_FALSE(second.contains("chapters"));

    // Every chapter is listed with its time, even those YouTube would not take.
    report.chapters = {{"Intro", 0.0}, {"Combat", 8.7}, {"Boss fight", 64.55}};
    const nlohmann::json third = nlohmann::json::parse(exportReportToJson(report));
    REQUIRE(third["chapters"].size() == 3);
    CHECK(third["chapters"][1]["title"] == "Combat");
    CHECK(third["chapters"][1]["time"] == "0:08");
    CHECK(third["chapters"][2]["time"] == "1:04");
    CHECK(third["chapters"][2]["seconds"] == 64.55);
}

TEST_CASE("the report's time stamp is UTC in ISO form", "[report]") {
    const std::string now = utcNow();
    REQUIRE(now.size() == 20);
    CHECK(now[4] == '-');
    CHECK(now[10] == 'T');
    CHECK(now.back() == 'Z');
}
