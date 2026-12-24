#include "core/BrandConfig.hpp"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <filesystem>
#include <fstream>

using namespace tbr;
using Catch::Matchers::ContainsSubstring;
namespace fs = std::filesystem;

namespace {
const fs::path kRepo = TBR_SOURCE_DIR;
}

TEST_CASE("hex colors", "[brand]") {
    CHECK(parseHexColor("#C8102E") == Color{0xC8, 0x10, 0x2E, 0xFF});
    CHECK(parseHexColor("#c8102e80") == Color{0xC8, 0x10, 0x2E, 0x80});
    CHECK_FALSE(parseHexColor("C8102E"));
    CHECK_FALSE(parseHexColor("#C8102"));
    CHECK_FALSE(parseHexColor("#GG102E"));
    CHECK_FALSE(parseHexColor(""));
    CHECK(toHexColor({0xC8, 0x10, 0x2E, 0xFF}) == "#C8102E");
    CHECK(toHexColor({0, 0, 0, 0x80}) == "#00000080");
}

TEST_CASE("the shipped brand profile loads and its fonts exist", "[brand]") {
    const BrandLoadResult result = loadBrandConfig(kRepo / "config" / "brand_config.json");
    INFO(result.error);
    REQUIRE(result.ok());
    const BrandConfig& config = *result.config;
    CHECK(config.studioName == "Squashed Bug Games");
    CHECK(config.gameTitle == "Titans: Blood Rage");
    CHECK(config.callsToAction.size() == 3);
    CHECK(config.platformBadges.size() == 4);
    CHECK(config.primary == Color{0xC4, 0x16, 0x1C, 0xFF});
    CHECK(fs::is_regular_file(config.displayFont));
    CHECK(fs::is_regular_file(config.bodyFont));
    CHECK(config.displayFont.is_absolute());
    for (const std::string& warning : result.warnings) {
        // Logos are supplied by the studio; nothing else may be missing.
        CHECK_THAT(warning, ContainsSubstring("logo"));
    }
}

TEST_CASE("an empty object gives the defaults, with warnings", "[brand]") {
    const BrandLoadResult result = parseBrandConfig("{}", kRepo);
    REQUIRE(result.ok());
    CHECK(result.config->callsToAction.front() == "WISHLIST NOW ON STEAM");
    CHECK_FALSE(result.warnings.empty());
}

TEST_CASE("problems are reported with the key that caused them", "[brand]") {
    CHECK_THAT(parseBrandConfig("{ nope", kRepo).error, ContainsSubstring("not valid JSON"));
    CHECK_THAT(parseBrandConfig("[]", kRepo).error, ContainsSubstring("top level"));
    CHECK_THAT(parseBrandConfig(R"({"colors":{"primary":"red"}})", kRepo).error,
               ContainsSubstring("colors.primary"));
    CHECK_THAT(parseBrandConfig(R"({"studio":{"name":7}})", kRepo).error, ContainsSubstring("studio.name"));
    CHECK_THAT(parseBrandConfig(R"({"default_lut":7})", kRepo).error, ContainsSubstring("\"default_lut\""));
    CHECK_THAT(parseBrandConfig(R"({"calls_to_action":[]})", kRepo).error, ContainsSubstring("must not be empty"));
    CHECK_THAT(parseBrandConfig(R"({"default_call_to_action":3})", kRepo).error, ContainsSubstring("index"));
    CHECK_THAT(parseBrandConfig(R"({"schema_version":99})", kRepo).error, ContainsSubstring("newer"));
    CHECK_THAT(parseBrandConfig(R"({"end_card":{"hold_seconds":0}})", kRepo).error,
               ContainsSubstring("hold_seconds"));
    CHECK_THAT(parseBrandConfig(R"({"content_notice":{"seconds":30}})", kRepo).error, ContainsSubstring("content_notice.seconds"));
    CHECK_THAT(parseBrandConfig(R"({"content_notice":{"text":5}})", kRepo).error, ContainsSubstring("content_notice.text"));
    // A rating picture that is not there is worth a warning, not a refusal.
    const BrandLoadResult missing = parseBrandConfig(R"({"content_notice":{"image":"no/such/rating.png"}})", kRepo);
    REQUIRE(missing.ok());
    CHECK(missing.config->hasNotice());
    CHECK(std::any_of(missing.warnings.begin(), missing.warnings.end(),
                      [](const std::string& w) { return w.find("Rating picture") != std::string::npos; }));
    // No notice by default.
    CHECK_FALSE(parseBrandConfig("{}", kRepo).config->hasNotice());
    CHECK_THAT(loadBrandConfig(kRepo / "config" / "missing.json").error, ContainsSubstring("cannot open"));
}

TEST_CASE("a saved profile reloads identically, with relative paths", "[brand]") {
    const fs::path dir = fs::temp_directory_path() / "tbr_brand_test";
    fs::create_directories(dir / "logos");
    { std::ofstream(dir / "logos" / "game.png") << "x"; }

    BrandConfig config;
    config.gameLogo = dir / "logos" / "game.png";
    config.tagline = "Blood. Steel. Titans.";
    config.secondary = Color{1, 2, 3, 4};
    config.defaultCallToAction = 2;
    config.platformBadges.push_back({"steam", "Steam", {}});
    config.endCardHoldSeconds = 4.0;
    // The studio's own backgrounds and stock sounds.
    config.endCardBackground = dir / "logos" / "game.png";
    config.studioCardBackground = dir / "logos" / "game.png";
    config.impactSounds = {dir / "logos" / "game.png", dir / "hit two.wav"};
    config.riserSounds = {dir / "rise.wav"};
    // The content notice that opens a trailer.
    config.noticeText = "This trailer contains intense violence and blood.";
    config.noticeImage = dir / "logos" / "game.png";
    config.noticeSeconds = 4.5;

    const fs::path file = dir / "brand.json";
    REQUIRE_FALSE(saveBrandConfig(config, file));

    std::string text;
    {
        // Closed before the folder is removed: Windows will not delete an open file.
        std::ifstream stream(file);
        text.assign((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
    }
    CHECK_THAT(text, ContainsSubstring("\"logos/game.png\""));

    const BrandLoadResult reloaded = loadBrandConfig(file);
    REQUIRE(reloaded.ok());
    CHECK(reloaded.config->gameLogo == config.gameLogo);
    CHECK(reloaded.config->endCardBackground == config.endCardBackground);
    CHECK(reloaded.config->studioCardBackground == config.studioCardBackground);
    CHECK(reloaded.config->impactSounds == config.impactSounds);
    CHECK(reloaded.config->riserSounds == config.riserSounds);
    CHECK(reloaded.config->noticeText == config.noticeText);
    CHECK(reloaded.config->noticeImage == config.noticeImage);
    CHECK(reloaded.config->noticeSeconds == config.noticeSeconds);
    CHECK(reloaded.config->whooshSounds.empty());
    CHECK(reloaded.config->tagline == config.tagline);
    CHECK(reloaded.config->secondary == config.secondary);
    CHECK(reloaded.config->defaultCallToAction == 2);
    CHECK(reloaded.config->platformBadges.size() == 1);
    CHECK(reloaded.config->endCardHoldSeconds == 4.0);
    fs::remove_all(dir);
}

TEST_CASE("files that come with the program are saved as {app} paths, kept when it moves", "[brand]") {
    const fs::path dir = fs::temp_directory_path() / "tbr_brand_app_test";
    fs::remove_all(dir);
    fs::create_directories(dir / "old" / "assets" / "brand");
    fs::create_directories(dir / "new" / "assets" / "brand");
    fs::create_directories(dir / "prefs");
    fs::create_directories(dir / "mine");
    for (const char* version : {"old", "new"}) std::ofstream(dir / version / "assets" / "brand" / "logo.png") << "x";
    std::ofstream(dir / "mine" / "game.png") << "x";
    struct Reset {
        ~Reset() { setBrandAppFolder({}); }
    } reset;

    setBrandAppFolder(dir / "old");
    BrandConfig config;
    config.studioLogo = dir / "old" / "assets" / "brand" / "logo.png";
    config.gameLogo = dir / "mine" / "game.png";
    const fs::path file = dir / "prefs" / "brand_config.json";
    REQUIRE_FALSE(saveBrandConfig(config, file));
    std::string text;
    {
        std::ifstream stream(file);
        text.assign((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
    }
    CHECK_THAT(text, ContainsSubstring("\"{app}/assets/brand/logo.png\""));
    // The user's own files stay relative to the profile.
    CHECK_THAT(text, ContainsSubstring("\"../mine/game.png\""));

    // A new version in another folder: the profile now names its files.
    setBrandAppFolder(dir / "new");
    const BrandLoadResult reloaded = loadBrandConfig(file);
    REQUIRE(reloaded.ok());
    CHECK(reloaded.config->studioLogo == (dir / "new" / "assets" / "brand" / "logo.png").lexically_normal());
    CHECK(reloaded.config->gameLogo == (dir / "mine" / "game.png").lexically_normal());
    for (const std::string& warning : reloaded.warnings) CHECK_THAT(warning, !ContainsSubstring("logo"));
    fs::remove_all(dir);
}

TEST_CASE("a project's own brand values go over the profile, and only differences are kept", "[brand][project-brand]") {
    const BrandLoadResult loaded = loadBrandConfig(kRepo / "config" / "brand_config.json");
    REQUIRE(loaded.ok());
    const BrandConfig& base = *loaded.config;
    // Nothing differs: nothing to keep, and nothing changes.
    CHECK(brandOverridesBetween(base, base).empty());
    const BrandLoadResult same = applyBrandOverrides(base, "");
    REQUIRE(same.ok());
    CHECK(*same.config == base);

    // Another game of the same studio: its title, a color, its notice and one call to action.
    BrandConfig other = base;
    other.gameTitle = "Squash Kart";
    other.secondary = Color{0x20, 0xC0, 0x40, 0xFF};
    other.noticeText = "Mild cartoon violence";
    other.callsToAction = {"PLAY FREE"};
    other.defaultCallToAction = 0;
    other.gameLogo = kRepo / "assets" / "brand" / "kart.png";
    const std::string overrides = brandOverridesBetween(base, other);
    INFO(overrides);
    CHECK_THAT(overrides, ContainsSubstring("Squash Kart"));
    CHECK_THAT(overrides, ContainsSubstring("#20C040"));
    CHECK_THAT(overrides, !ContainsSubstring("Squashed Bug Games"));  // the studio is the profile's
    CHECK_THAT(overrides, !ContainsSubstring("primary"));             // unchanged colors stay out
    const BrandLoadResult applied = applyBrandOverrides(base, overrides);
    REQUIRE(applied.ok());
    CHECK(*applied.config == other);

    // The profile changes later: what the project did not set follows it.
    BrandConfig newer = base;
    newer.studioName = "Squashed Bug Studios";
    newer.primary = Color{0x10, 0x10, 0x90, 0xFF};
    const BrandLoadResult followed = applyBrandOverrides(newer, overrides);
    REQUIRE(followed.ok());
    CHECK(followed.config->studioName == "Squashed Bug Studios");
    CHECK(followed.config->primary == newer.primary);
    CHECK(followed.config->gameTitle == "Squash Kart");
    CHECK(followed.config->secondary == other.secondary);

    // Mistakes are named; text that is not an object is refused.
    CHECK_THAT(applyBrandOverrides(base, R"({"colors":{"primary":"red"}})").error, ContainsSubstring("colors.primary"));
    CHECK_THAT(applyBrandOverrides(base, "[1]").error, ContainsSubstring("must be an object"));
    CHECK_THAT(applyBrandOverrides(base, "{").error, ContainsSubstring("not valid JSON"));
}

TEST_CASE("file paths in a project's brand values are written relative to the project", "[brand][project-brand]") {
    const fs::path root = fs::temp_directory_path() / "tbr_brand_paths";
    const auto text = [](const fs::path& p) { return p.lexically_normal().generic_string(); };
    const fs::path project = root / "games" / "kart";
    const std::string absolute = "{\"game\":{\"logo\":\"" + text(project / "art" / "logo.png") + "\",\"title\":\"Kart\"}," +
                                 "\"sounds\":{\"impact\":[\"" + text(root / "sfx" / "hit.wav") + "\"]}," +
                                 "\"platform_badges\":[{\"id\":\"steam\",\"label\":\"Steam\",\"image\":\"" + text(project / "badges" / "steam.png") + "\"}]}";
    const std::string relative = brandOverridePaths(absolute, project, false);
    INFO(relative);
    CHECK_THAT(relative, ContainsSubstring("\"art/logo.png\""));
    CHECK_THAT(relative, ContainsSubstring("\"../../sfx/hit.wav\""));
    CHECK_THAT(relative, ContainsSubstring("\"badges/steam.png\""));
    CHECK_THAT(relative, ContainsSubstring("\"Kart\""));  // not a path: untouched
    // Read back from another folder (the project moved with its files): absolute again, in the new place.
    const fs::path elsewhere = root / "moved" / "kart";
    const std::string moved = brandOverridePaths(relative, elsewhere, true);
    CHECK_THAT(moved, ContainsSubstring(text(elsewhere / "art" / "logo.png")));
    CHECK(brandOverridePaths(relative, project, true) == brandOverridePaths(absolute, project, true));
    CHECK(brandOverridePaths("", project, true).empty());
}

TEST_CASE("a project's own brand values are named in words", "[project-brand]") {
    using tbr::brandOverrideNames;
    CHECK(brandOverrideNames("").empty());
    CHECK(brandOverrideNames("not json").empty());
    const auto names = brandOverrideNames(R"({"colors":{"primary":"#ff0000","text":"#ffffff"},"game":{"title":"Kart","tagline":"Go"},"studio":{"name":"Two"}})");
    REQUIRE(names.size() == 4);
    CHECK(names[0] == "colors");
    CHECK(names[1] == "tagline");  // keys come in the order the JSON keeps: sorted
    CHECK(names[2] == "game title");
    CHECK(names[3] == "studio name");
}

TEST_CASE("callouts have a font of their own, or the titles', and the grade a strength", "[brand]") {
    BrandConfig config = *parseBrandConfig("{}", kRepo).config;
    config.displayFont = kRepo / "assets/fonts/Anton/Anton-Regular.ttf";
    CHECK(config.fontForCallouts() == config.displayFont);
    CHECK(config.gradeStrength == 1.0);
    BrandConfig edited = config;
    edited.calloutFont = kRepo / "assets/fonts/RoadRage/RoadRage-Regular.ttf";
    edited.gradeStrength = 1.5;
    // Kept by a project as its own, and read back.
    const BrandLoadResult back = applyBrandOverrides(config, brandOverridesBetween(config, edited));
    INFO(back.error);
    REQUIRE(back.ok());
    CHECK(back.config->fontForCallouts() == edited.calloutFont);
    CHECK(back.config->gradeStrength == 1.5);
    CHECK_THAT(parseBrandConfig(R"({"grade_strength":3})", kRepo).error, ContainsSubstring("grade_strength"));
}
