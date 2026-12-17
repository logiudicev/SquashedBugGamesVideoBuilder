#include "core/Log.hpp"
#include "core/PathText.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <thread>

using namespace tbr;
namespace fs = std::filesystem;

namespace {

std::string readAll(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

std::size_t logCount(const fs::path& folder) {
    std::size_t count = 0;
    for (const auto& entry : fs::directory_iterator(folder)) count += entry.path().extension() == ".log";
    return count;
}

}  // namespace

TEST_CASE("Each run gets its own log file and old ones are cleared away", "[log]") {
    const fs::path folder = fs::temp_directory_path() / ("tbr_log_test_" + std::to_string(std::rand())) / "logs";
    fs::remove_all(folder.parent_path());

    // The folder is made when it is missing.
    const fs::path first = log::openSessionFile(folder, "render", 3);
    REQUIRE_FALSE(first.empty());
    CHECK(first.parent_path() == folder);
    CHECK(first.filename().string().rfind("render-", 0) == 0);
    CHECK(first.extension() == ".log");
    CHECK(log::currentFile() == first);

    // Messages reach the file; toFile() writes there and not to the screen.
    log::info("the first run says {}", 42);
    log::toFile(log::Level::Error, "render failed: no disk");
    log::toFile(log::Level::Debug, "below the minimum level");
    const std::string text = readAll(first);
    CHECK(text.find("the first run says 42") != std::string::npos);
    CHECK(text.find("ERROR render failed: no disk") != std::string::npos);
    CHECK(text.find("below the minimum level") == std::string::npos);

    // Runs started at the same moment still get separate files.
    std::set<fs::path> files{first};
    for (int i = 0; i < 5; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(15));  // distinct modification times
        const fs::path next = log::openSessionFile(folder, "studio", 3);
        REQUIRE_FALSE(next.empty());
        log::info("run {}", i);
        CHECK(files.insert(next).second);
    }
    // Only the newest three are kept, and the current one is among them.
    CHECK(logCount(folder) == 3);
    CHECK(fs::exists(log::currentFile()));
    CHECK_FALSE(fs::exists(first));
    // Other files in the folder are left alone.
    std::ofstream(folder / "notes.txt") << "mine";
    log::openSessionFile(folder, "studio", 1);
    CHECK(logCount(folder) == 1);
    CHECK(fs::exists(folder / "notes.txt"));

    // A folder that cannot be made leaves the program without a file, not stuck.
    std::ofstream(folder.parent_path() / "blocker") << "a file, not a folder";
    CHECK(log::openSessionFile(folder.parent_path() / "blocker" / "logs", "studio").empty());

    log::openFile({});
    fs::remove_all(folder.parent_path());
}

TEST_CASE("File addresses escape spaces and work for Windows drive paths", "[log]") {
    CHECK(fileUrl(fs::path("/home/me/.local/share/Squashed Bug Games/logs")) ==
          "file:///home/me/.local/share/Squashed%20Bug%20Games/logs");
    CHECK(fileUrl(pathFromUtf8("/tmp/caf\xC3\xA9#1")) == "file:///tmp/caf%C3%A9%231");
    CHECK(fileUrl(fs::path("C:/Users/me/AppData")) == "file:///C:/Users/me/AppData");
}
