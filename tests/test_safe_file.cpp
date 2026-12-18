#include "core/BrandConfig.hpp"
#include "core/CrashLog.hpp"
#include "core/SafeFile.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

using namespace tbr;
namespace fs = std::filesystem;

namespace {

std::string contents(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

struct Folder {
    fs::path path = fs::temp_directory_path() / ("tbr_safe_file_" + std::to_string(std::rand()));
    Folder() { fs::create_directories(path); }
    ~Folder() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

}  // namespace

TEST_CASE("a file is replaced whole, and a failed save is reported, never thrown", "[safefile]") {
    Folder folder;
    const fs::path file = folder.path / "brand.json";
    REQUIRE_FALSE(replaceFileContents(file, "first"));
    CHECK(contents(file) == "first");
    REQUIRE_FALSE(replaceFileContents(file, "second, longer"));
    CHECK(contents(file) == "second, longer");
    CHECK_FALSE(fs::exists(folder.path / "brand.json.tmp"));

    // A folder where the file should be: the rename cannot happen. Reported, and the temporary file is cleaned up.
    const fs::path blocked = folder.path / "blocked.json";
    fs::create_directories(blocked / "inside");
    std::optional<std::string> error;
    CHECK_NOTHROW(error = replaceFileContents(blocked, "text"));
    REQUIRE(error);
    CHECK(error->find("blocked.json") != std::string::npos);
    CHECK_FALSE(fs::exists(folder.path / "blocked.json.tmp"));

    // A folder that does not exist: reported too.
    CHECK_NOTHROW(error = replaceFileContents(folder.path / "missing" / "brand.json", "text"));
    CHECK(error);

    // The brand profile goes through the same path: a save that cannot happen never closes the program.
    BrandConfig brand;
    CHECK_NOTHROW(error = saveBrandConfig(brand, blocked));
    CHECK(error);
    REQUIRE_FALSE(saveBrandConfig(brand, file));
    CHECK(loadBrandConfig(file).ok());
}

TEST_CASE("a run that does not end cleanly is reported by the next one", "[safefile]") {
    Folder folder;
    const fs::path firstLog = folder.path / "studio-1.log";
    CHECK_FALSE(markRunStarted(folder.path, firstLog));  // nothing before it
    // It crashes: markRunEnded() is never called.
    const auto previous = markRunStarted(folder.path, folder.path / "studio-2.log");
    REQUIRE(previous);
    CHECK(*previous == firstLog);
    markRunEnded();  // the second run closes normally
    CHECK_FALSE(markRunStarted(folder.path, folder.path / "studio-3.log"));
    markRunEnded();
}
