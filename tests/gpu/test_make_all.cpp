// "make" runs real tbr_studio processes from captures to finished files.

#include "app/MakeAll.hpp"
#include "core/PathText.hpp"
#include "media/ImageFile.hpp"
#include "media/MediaInfo.hpp"
#include "media/TestPattern.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

using namespace tbr;
namespace fs = std::filesystem;

TEST_CASE("make turns captures into rendered movies, a thumbnail and a project", "[make]") {
    const fs::path dir = fs::temp_directory_path() / ("tbr_make_test_" + std::to_string(std::rand()));
    fs::create_directories(dir);
    media::MovieSettings source;
    source.width = 320;
    source.height = 180;
    source.speed = media::EncodeSpeed::Draft;
    REQUIRE(media::writeTestPattern(dir / "bars.mp4", source, 6).empty());

    MakeAllOptions options;
    options.files = {pathToUtf8(dir / "bars.mp4")};
    options.folder = dir / "Out there";
    options.profile = "loop";
    options.presetIds = {"1x1-1080p"};
    options.draft = true;
    options.variations = 2;
    options.autoArgs = {"--length", "2", "--no-studio-card"};
    options.filePrefix = "TBR";  // as the command line takes it from the brand profile
    options.commonArgs = {"--root", TBR_SOURCE_DIR};
    if (const char* backend = std::getenv("TBR_TEST_BACKEND"); backend && *backend) {
        options.commonArgs.insert(options.commonArgs.end(), {"--backend", backend});
    }
    REQUIRE(makeAll(options) == 0);

    CHECK(fs::exists(options.folder / "Out there.tbrproj"));
    const media::ProbeResult movie = media::probe(options.folder / "TBR_Out-there_main_1x1-1080p_60fps_v01.mp4");
    REQUIRE(movie.ok());
    CHECK(movie.info->video->width == 1080);
    CHECK(movie.info->video->height == 1080);
    // The second edit has its own project file and the next version number.
    CHECK(fs::exists(options.folder / "Out there - edit 2.tbrproj"));
    CHECK(media::probe(options.folder / "TBR_Out-there_main_1x1-1080p_60fps_v02.mp4").ok());
    // A report beside the movie records how it was made and what the sound measured.
    {
        std::ifstream stream(options.folder / "TBR_Out-there_main_1x1-1080p_60fps_v01.json");
        const std::string text((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
        CHECK(text.find("\"preset\": \"1x1-1080p\"") != std::string::npos);
        CHECK(text.find("\"project\": \"Out there\"") != std::string::npos);
        CHECK(text.find("\"loudness_lufs\": -14.0") != std::string::npos);
        CHECK(text.find("\"draft\": true") != std::string::npos);
    }
    std::string error;
    CHECK(media::loadImage(options.folder / "TBR_Out-there_thumbnail_v01.png", error).width == 1280);
    CHECK(media::loadImage(options.folder / "TBR_Out-there_thumbnails_v01" / "tiktok-reels-shorts-B-close-up.jpg", error).height == 1920);

    // An unknown format is refused before anything is written.
    options.presetIds = {"3x2-1080p"};
    options.folder = dir / "never";
    CHECK(makeAll(options) == 2);
    CHECK_FALSE(fs::exists(options.folder));
    fs::remove_all(dir);
}
