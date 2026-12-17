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
    preferences.savedAreas = {{"Titans", {{0.0, 0.0, 0.3, 0.1}, {0.8, 0.9, 0.2, 0.1}}}, {"Kart", {}}};
    preferences.recentProjects = {folder / "Trailers" / "launch \xc3\xa9t\xc3\xa9.tbrproj", folder / "demo.tbrproj"};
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

TEST_CASE("saved areas that are damaged are skipped or kept in range", "[preferences]") {
    const fs::path folder = fs::temp_directory_path() / "tbr_preferences_test3";
    fs::remove_all(folder);
    fs::create_directories(folder);
    std::ofstream(folder / "p.json") << R"({"saved_areas":[{"name":"ok","areas":[{"x":2,"y":-1,"width":0.5,"height":"tall"}]},
        {"name":""},{"areas":[]},5]})";
    const Preferences read = loadPreferences(folder / "p.json");
    REQUIRE(read.savedAreas.size() == 1);
    CHECK(read.savedAreas[0].name == "ok");
    CHECK(read.savedAreas[0].areas == std::vector<CoverRect>{{1.0, 0.0, 0.5, 0.0}});
    fs::remove_all(folder);
}

TEST_CASE("the recent projects list is read back in order, capped, and skips what is not a path", "[preferences]") {
    const fs::path folder = fs::temp_directory_path() / "tbr_preferences_recent_test";
    fs::remove_all(folder);
    fs::create_directories(folder);
    const fs::path file = folder / "preferences.json";
    {
        std::ofstream out(file);
        out << R"({"recent_projects": ["/a/one.tbrproj", 5, "", null, "/b/two.tbrproj")";
        for (int i = 0; i < 20; ++i) out << ", \"/c/" << i << ".tbrproj\"";
        out << "]}";
    }
    const Preferences read = loadPreferences(file);
    REQUIRE(read.recentProjects.size() == kMaxRecentProjects);
    CHECK(read.recentProjects[0] == fs::path("/a/one.tbrproj"));
    CHECK(read.recentProjects[1] == fs::path("/b/two.tbrproj"));
    CHECK(read.recentProjects[2] == fs::path("/c/0.tbrproj"));
    fs::remove_all(folder);
}
