#include "core/SafeZones.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>

using namespace tbr;
namespace fs = std::filesystem;

TEST_CASE("text margins clear every platform of a shape and never go below title-safe", "[safezones]") {
    const SafeZones zones = SafeZones::defaults();
    const Margins vertical = zones.textMargins(AspectClass::Vertical9x16);
    // The largest of TikTok, Reels and Shorts on each side.
    CHECK(vertical.top == 0.12);
    CHECK(vertical.bottom == 0.21);
    CHECK(vertical.right == 0.13);
    CHECK(vertical.left == 0.07);  // the apps cover less than title-safe on the left
    const Margins landscape = zones.textMargins(AspectClass::Landscape16x9);
    CHECK(landscape.top == 0.07);
    CHECK(landscape.bottom == 0.10);
    SafeZones none;
    CHECK(none.textMargins(AspectClass::Square1x1) == Margins{0.07, 0.07, 0.07, 0.07});
}

TEST_CASE("safe zones load from a file, and a bad file falls back with a reason", "[safezones]") {
    const fs::path dir = fs::temp_directory_path() / ("tbr_zones_test_" + std::to_string(std::rand()));
    fs::create_directories(dir);
    const fs::path file = dir / "safe_zones.json";
    { std::ofstream(file) << safeZonesToJson(SafeZones::defaults()); }
    const SafeZonesResult loaded = loadSafeZones(file);
    CHECK(loaded.warning.empty());
    CHECK(loaded.zones.platforms == SafeZones::defaults().platforms);

    { std::ofstream(file) << R"({"platforms":[{"platform":"X","shape":"3:2","top":0.1}]})"; }
    const SafeZonesResult bad = loadSafeZones(file);
    CHECK_THAT(bad.warning, Catch::Matchers::ContainsSubstring("expected one of: 16:9"));
    CHECK(bad.zones.platforms == SafeZones::defaults().platforms);

    { std::ofstream(file) << R"({"platforms":[{"platform":"X","shape":"9:16","bottom":0.9}]})"; }
    CHECK_THAT(loadSafeZones(file).warning, Catch::Matchers::ContainsSubstring("platforms[0].bottom must be between 0 and 0.45"));
    CHECK_THAT(loadSafeZones(dir / "missing.json").warning, Catch::Matchers::ContainsSubstring("cannot open"));
    fs::remove_all(dir);
}

TEST_CASE("the shipped safe-zone file is valid", "[safezones]") {
    const SafeZonesResult shipped = loadSafeZones(fs::path(TBR_SOURCE_DIR) / "config" / "safe_zones.json");
    CHECK(shipped.warning.empty());
    CHECK(shipped.zones.platforms.size() >= 6);
}
