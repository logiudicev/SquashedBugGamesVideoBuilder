#include "analysis/HudDetect.hpp"
#include "media/TestPattern.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>

#include <cstdlib>
#include <filesystem>

using namespace tbr;
using Catch::Approx;
namespace fs = std::filesystem;

namespace {

constexpr int kW = 320, kH = 180;

/// A persistence map with solid "always an edge here" boxes.
std::vector<float> mapWith(std::initializer_list<std::array<int, 4>> boxes) {
    std::vector<float> map(static_cast<std::size_t>(kW) * kH, 0.05f);  // the moving world: an edge now and then
    for (const auto& b : boxes) {
        for (int y = b[1]; y < b[1] + b[3]; ++y) {
            for (int x = b[0]; x < b[0] + b[2]; ++x) map[static_cast<std::size_t>(y) * kW + x] = 0.95f;
        }
    }
    return map;
}

}  // namespace

TEST_CASE("edges that stay put are counted, moving ones are not", "[hud]") {
    analysis::EdgePersistence persistence(64, 32);
    std::vector<std::uint8_t> gray(64 * 32);
    for (int frame = 0; frame < 20; ++frame) {
        std::fill(gray.begin(), gray.end(), std::uint8_t{40});
        for (int y = 4; y < 8; ++y) {
            for (int x = 10; x < 20; ++x) gray[static_cast<std::size_t>(y) * 64 + x] = 220;  // a fixed bar
        }
        for (int y = 16; y < 28; ++y) gray[static_cast<std::size_t>(y) * 64 + 3 + frame * 3] = 220;  // a line sweeping across
        persistence.add(gray.data());
    }
    const std::vector<float> fractions = persistence.fractions();
    CHECK(persistence.frames() == 20);
    CHECK(fractions[4 * 64 + 10] == 1.0f);          // the bar's corner
    CHECK(fractions[6 * 64 + 15] == 0.0f);          // inside the bar there is no edge
    CHECK(fractions[20 * 64 + 30] <= 0.1f);         // the sweeping line passes once
    // Only the band the line sweeps through changes: 12 of 32 rows, 20 of 64 columns.
    CHECK(persistence.movingFraction() > 0.08);
    CHECK(persistence.movingFraction() < 0.15);
}

TEST_CASE("a HUD spread across the top is trimmed, a small corner read-out is blurred", "[hud]") {
    // Like a brawler: status block top left, a boss label top center, debug
    // text top right, and a small stats block in the bottom-right corner.
    const std::vector<float> map = mapWith({{4, 4, 100, 20}, {150, 10, 12, 5}, {305, 1, 14, 3}, {292, 158, 26, 12}});
    const analysis::HudSuggestion fix = analysis::suggestHudFix(map, kW, kH);
    // The top HUD reaches down to row 24 of 180 (13.3 %), plus the margin, rounded up.
    CHECK(fix.trim.top == Approx(0.15));
    CHECK(fix.trim.bottom == 0.0);
    CHECK(fix.trim.left == 0.0);
    REQUIRE(fix.covers.size() == 1);
    const CoverRect& patch = fix.covers.front();
    // The patch covers the stats block with a little room around it.
    CHECK(patch.x <= 292.0 / kW);
    CHECK(patch.y <= 158.0 / kH);
    CHECK(patch.x + patch.width >= 318.0 / kW);
    CHECK(patch.y + patch.height >= 170.0 / kH);
    CHECK(patch.width * patch.height < 0.03);
    CHECK(fix.describe() == "trim the top 15 %, blur 1 area");
}

TEST_CASE("a panel that comes and goes beside the HUD is blurred along with its bar", "[hud]") {
    // The fixed HUD across the top, and under it an enemy panel that is on
    // screen about half the time, with a health bar that is rarely full.
    std::vector<float> map = mapWith({{4, 4, 100, 20}});
    const auto fill = [&](int x, int y, int w, int h, float value) {
        for (int yy = y; yy < y + h; ++yy) {
            for (int xx = x; xx < x + w; ++xx) map[static_cast<std::size_t>(yy) * kW + xx] = value;
        }
    };
    fill(10, 25, 22, 15, 0.5f);   // the panel's frame, right under the HUD
    fill(34, 34, 20, 4, 0.35f);   // the full part of its bar
    fill(54, 34, 20, 4, 0.2f);    // the part that is often empty
    // Scenery that also shows up now and then, far from any HUD, is left alone.
    fill(40, 120, 200, 2, 0.5f);

    const analysis::HudSuggestion fix = analysis::suggestHudFix(map, kW, kH);
    CHECK(fix.trim.top == Approx(0.15));
    REQUIRE(fix.covers.size() == 1);
    const CoverRect& patch = fix.covers.front();
    CHECK(patch.y == Approx(0.15));                    // starts where the trim ends
    CHECK(patch.x <= 10.0 / kW);
    CHECK(patch.x + patch.width >= 74.0 / kW);         // reaches the end of the bar
    CHECK(patch.x + patch.width < 0.30);               // and stops there
    CHECK(patch.y + patch.height >= 40.0 / kH);
}

TEST_CASE("an isolated element near the top gets a patch rather than a trim", "[hud]") {
    const analysis::HudSuggestion fix = analysis::suggestHudFix(mapWith({{10, 6, 30, 8}}), kW, kH);
    CHECK_FALSE(fix.trim.any());
    CHECK(fix.covers.size() == 1);
}

TEST_CASE("nothing fixed, specks, and still scenes give no suggestion", "[hud]") {
    CHECK_FALSE(analysis::suggestHudFix(mapWith({}), kW, kH).any());
    CHECK(analysis::suggestHudFix(mapWith({}), kW, kH).describe() == "no fixed interface found");
    CHECK_FALSE(analysis::suggestHudFix(mapWith({{100, 90, 2, 2}}), kW, kH).any());
    // A locked-off shot: edges everywhere stay put. That is scenery, not a HUD.
    CHECK_FALSE(analysis::suggestHudFix(mapWith({{0, 0, 320, 90}}), kW, kH).any());
    // A map of the wrong size is refused quietly.
    CHECK_FALSE(analysis::suggestHudFix(std::vector<float>(10, 1.0f), kW, kH).any());
}

TEST_CASE("detection reads real files and reports unreadable ones", "[hud]") {
    const fs::path dir = fs::temp_directory_path() / ("tbr_hud_test_" + std::to_string(std::rand()));
    fs::create_directories(dir);
    media::MovieSettings settings;
    settings.width = 320;
    settings.height = 180;
    settings.speed = media::EncodeSpeed::Draft;
    REQUIRE(media::writeTestPattern(dir / "bars.mp4", settings, 3).empty());
    // Color bars hardly move: a still scene, so no HUD is claimed.
    const analysis::HudDetectResult still = analysis::detectHud({dir / "bars.mp4"});
    CHECK(still.error.empty());
    CHECK_FALSE(still.suggestion.any());

    CHECK_FALSE(analysis::detectHud({dir / "missing.mp4"}).error.empty());
    CHECK_FALSE(analysis::detectHud({}).suggestion.any());
    fs::remove_all(dir);
}
