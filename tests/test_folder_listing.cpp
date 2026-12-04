#include "core/FolderListing.hpp"

#include <catch2/catch_test_macros.hpp>

#include <fstream>

namespace fs = std::filesystem;
using namespace tbr;

namespace {

fs::path freshFolder(const char* name) {
    const fs::path folder = fs::temp_directory_path() / name;
    fs::remove_all(folder);
    fs::create_directories(folder);
    return folder;
}

void touch(const fs::path& file, std::size_t bytes = 1) { std::ofstream(file, std::ios::binary) << std::string(bytes, 'x'); }

}  // namespace

TEST_CASE("A dialog pattern becomes a list of extensions") {
    CHECK(extensionsOf("mp4;MOV;.mkv") == std::vector<std::string>{".mp4", ".mov", ".mkv"});
    CHECK(extensionsOf("*").empty());
    CHECK(extensionsOf("").empty());
    CHECK(hasExtension("a/Clip.MP4", extensionsOf("mp4;mov")));
    CHECK_FALSE(hasExtension("a/notes.txt", extensionsOf("mp4;mov")));
    CHECK(hasExtension("a/notes.txt", {}));
}

TEST_CASE("A folder lists its folders first, then the files of the wanted kind, by name") {
    const fs::path folder = freshFolder("tbr_listing_test");
    fs::create_directories(folder / "zeta");
    fs::create_directories(folder / "Alpha");
    fs::create_directories(folder / ".cache");
    touch(folder / "b.mp4", 2500);
    touch(folder / "A.MOV");
    touch(folder / "song.mp3");
    touch(folder / ".hidden.mp4");

    const auto videos = listFolder(folder, extensionsOf("mp4;mov"));
    REQUIRE(videos.size() == 4);
    CHECK(videos[0].name == "Alpha");
    CHECK(videos[0].folder);
    CHECK(videos[1].name == "zeta");
    CHECK(videos[2].name == "A.MOV");
    CHECK(videos[3].name == "b.mp4");
    CHECK(videos[3].bytes == 2500);
    CHECK(videos[3].path == folder / "b.mp4");

    CHECK(listFolder(folder, {}).size() == 5);  // every file, hidden ones still left out

    std::string error;
    CHECK(listFolder(folder / "missing", {}, &error).empty());
    CHECK_FALSE(error.empty());
    fs::remove_all(folder);
}

TEST_CASE("Places keep only folders that exist, once each") {
    const fs::path folder = freshFolder("tbr_places_test");
    const auto places = usefulPlaces({{"Here", folder}, {"Gone", folder / "nothing"}, {"Here again", folder / "."}, {"Empty", {}}});
    REQUIRE_FALSE(places.empty());
    CHECK(places[0].name == "Here");
    int mine = 0;
    for (const Place& place : places) mine += place.name == "Here" || place.name == "Gone" || place.name == "Here again" || place.name == "Empty";
    CHECK(mine == 1);
    fs::remove_all(folder);
}

TEST_CASE("The starting folder is the nearest one that exists") {
    const fs::path folder = freshFolder("tbr_nearest_test");
    touch(folder / "file.txt");
    CHECK(nearestFolder(folder) == folder);
    CHECK(nearestFolder(folder / "file.txt") == folder);
    CHECK(nearestFolder(folder / "no" / "such" / "place") == folder);
    CHECK(nearestFolder({}) == fs::current_path());
    fs::remove_all(folder);
}

TEST_CASE("Sizes read the way people say them") {
    CHECK(sizeLabel(3'200'000'000ULL) == "3.2 GB");
    CHECK(sizeLabel(410'000'000ULL) == "410 MB");
    CHECK(sizeLabel(12'000) == "12 KB");
    CHECK(sizeLabel(10) == "1 KB");
}
