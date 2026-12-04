#include "core/Preferences.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <fstream>

using namespace tbr;
namespace fs = std::filesystem;

TEST_CASE("preferences survive being saved and read back", "[preferences]") {
    const fs::path folder = fs::temp_directory_path() / "tbr_preferences_test";
    fs::remove_all(folder);
    const fs::path file = folder / "deeper" / "preferences.json";

    Preferences preferences;
    preferences.interfaceZoom = 1.3;
    preferences.exportPresets = std::vector<std::string>{"9x16-1080p", "1x1-1080p"};
    preferences.exportDraft = true;
    preferences.exportThumbnail = false;
    preferences.fullEditor = true;
    preferences.builtInFileWindow = true;
    REQUIRE_FALSE(savePreferences(preferences, file));
    CHECK(loadPreferences(file) == preferences);

    // Nothing ticked is remembered as nothing ticked, not as "use the default".
    preferences.exportPresets = std::vector<std::string>{};
    REQUIRE_FALSE(savePreferences(preferences, file));
    REQUIRE(loadPreferences(file).exportPresets.has_value());
    CHECK(loadPreferences(file).exportPresets->empty());
    fs::remove_all(folder);
}

TEST_CASE("missing or damaged preferences fall back to the defaults", "[preferences]") {
    const fs::path folder = fs::temp_directory_path() / "tbr_preferences_test2";
    fs::remove_all(folder);
    fs::create_directories(folder);
    CHECK(loadPreferences(folder / "none.json") == Preferences{});

    std::ofstream(folder / "bad.json") << "{ this is not json";
    CHECK(loadPreferences(folder / "bad.json") == Preferences{});

    // Wrong types are ignored one by one; a wild size is brought into range.
    std::ofstream(folder / "odd.json") << R"({"interface_zoom": 40, "export_draft": "yes", "export_presets": ["a", 3], "export_thumbnail": false})";
    const Preferences odd = loadPreferences(folder / "odd.json");
    CHECK(odd.interfaceZoom == Catch::Approx(2.0));
    CHECK_FALSE(odd.exportDraft);
    CHECK_FALSE(odd.exportThumbnail);
    REQUIRE(odd.exportPresets.has_value());
    CHECK(*odd.exportPresets == std::vector<std::string>{"a"});
    fs::remove_all(folder);
}
