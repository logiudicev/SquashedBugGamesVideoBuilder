#include "core/Relink.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>

using namespace tbr;
namespace fs = std::filesystem;

TEST_CASE("moved footage and music are found by name under the given folders", "[relink]") {
    const fs::path dir = fs::temp_directory_path() / ("tbr_relink_test_" + std::to_string(std::rand()));
    fs::create_directories(dir / "old");
    fs::create_directories(dir / "new" / "captures" / "day two");
    fs::create_directories(dir / "new" / "sound");
    const auto touch = [](const fs::path& file) { std::ofstream(file) << "x"; };
    touch(dir / "old" / "still here.mp4");
    touch(dir / "new" / "captures" / "day two" / "Boss Fight.MP4");
    touch(dir / "new" / "sound" / "song.wav");

    Project project;
    ProjectSource a, b, c;
    a.id = "a", a.file = dir / "old" / "still here.mp4";
    b.id = "b", b.file = dir / "old" / "boss fight.mp4";   // moved, and the letter case changed
    c.id = "c", c.file = dir / "old" / "gone forever.mp4";
    project.sources = {a, b, c};
    project.music = dir / "old" / "song.wav";

    CHECK(missingFiles(project) == std::vector<std::string>{"boss fight.mp4", "gone forever.mp4", "song.wav"});

    const RelinkResult result = relinkMissing(project, {dir / "new"});
    CHECK(result.found == 2);
    CHECK(result.stillMissing == std::vector<std::string>{"gone forever.mp4"});
    CHECK(project.sources[0].file == dir / "old" / "still here.mp4");  // untouched
    CHECK(project.sources[1].file == dir / "new" / "captures" / "day two" / "Boss Fight.MP4");
    CHECK(project.sources[2].file == dir / "old" / "gone forever.mp4");
    CHECK(project.music == dir / "new" / "sound" / "song.wav");

    // Nothing missing: nothing happens, even with a folder that does not exist.
    Project fine;
    fine.sources = {a};
    CHECK(relinkMissing(fine, {dir / "nowhere"}).found == 0);
    CHECK(missingFiles(fine).empty());
    fs::remove_all(dir);
}
