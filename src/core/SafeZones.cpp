#include "core/SafeZones.hpp"

#include "core/JsonRead.hpp"
#include "core/PathText.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>

namespace tbr {
namespace {

// Text is never closer to an edge than this, on any platform.
constexpr double kTitleSafe = 0.07;

AspectClass aspectFromKey(const json::Node& node, const std::string& key) {
    for (const AspectClass aspect : {AspectClass::Landscape16x9, AspectClass::Vertical9x16, AspectClass::Square1x1, AspectClass::Portrait4x5}) {
        if (key == aspectLabel(aspect)) return aspect;
    }
    node.fail("is \"" + key + "\"; expected one of: 16:9, 9:16, 1:1, 4:5");
}

}  // namespace

Margins SafeZones::textMargins(AspectClass aspect) const {
    Margins margins{kTitleSafe, kTitleSafe, kTitleSafe, kTitleSafe};
    for (const PlatformZone& zone : platforms) {
        if (zone.aspect != aspect) continue;
        margins.top = std::max(margins.top, zone.covered.top);
        margins.bottom = std::max(margins.bottom, zone.covered.bottom);
        margins.left = std::max(margins.left, zone.covered.left);
        margins.right = std::max(margins.right, zone.covered.right);
    }
    return margins;
}

SafeZones SafeZones::defaults() {
    // Approximate figures for the phone apps' full-screen players: a caption
    // and account block along the bottom, a column of buttons on the right,
    // and tabs or a search bar at the top. Check them against the platforms'
    // current guidance before a campaign; edit config/safe_zones.json to change them.
    SafeZones zones;
    zones.platforms = {
        {"TikTok", AspectClass::Vertical9x16, {0.11, 0.21, 0.04, 0.13}, ""},
        {"Instagram Reels", AspectClass::Vertical9x16, {0.12, 0.20, 0.04, 0.12}, ""},
        {"YouTube Shorts", AspectClass::Vertical9x16, {0.10, 0.19, 0.04, 0.13}, ""},
        {"Instagram feed", AspectClass::Portrait4x5, {0.07, 0.09, 0.07, 0.07}, ""},
        {"Instagram feed", AspectClass::Square1x1, {0.07, 0.08, 0.07, 0.07}, ""},
        {"YouTube", AspectClass::Landscape16x9, {0.07, 0.10, 0.07, 0.07}, ""},
    };
    return zones;
}

SafeZonesResult loadSafeZones(const std::filesystem::path& file) {
    SafeZonesResult result;
    result.zones = SafeZones::defaults();
    std::ifstream stream(file, std::ios::binary);
    if (!stream) {
        result.warning = "cannot open " + pathToUtf8(file) + "; using the built-in safe zones";
        return result;
    }
    std::ostringstream text;
    text << stream.rdbuf();
    try {
        const json::Json root = json::Json::parse(text.str(), nullptr, true, true);
        const json::Node node(root, "");
        node.requireObject();
        SafeZones zones;
        node.each("platforms", [&](const json::Node& item) {
            item.requireObject();
            PlatformZone zone;
            zone.platform = item.string("platform");
            zone.aspect = aspectFromKey(item.at("shape"), item.string("shape"));
            zone.covered.top = item.number("top", 0.0, 0.45, 0.0);
            zone.covered.bottom = item.number("bottom", 0.0, 0.45, 0.0);
            zone.covered.left = item.number("left", 0.0, 0.45, 0.0);
            zone.covered.right = item.number("right", 0.0, 0.45, 0.0);
            zone.checked = item.string("checked", "");
            zones.platforms.push_back(std::move(zone));
        });
        result.zones = std::move(zones);
    } catch (const std::exception& e) {
        result.warning = pathToUtf8(file) + ": " + e.what() + "; using the built-in safe zones";
    }
    return result;
}

std::string safeZonesToJson(const SafeZones& zones) {
    nlohmann::ordered_json root;
    root["platforms"] = nlohmann::ordered_json::array();
    for (const PlatformZone& zone : zones.platforms) {
        root["platforms"].push_back({{"platform", zone.platform},
                                     {"shape", std::string(aspectLabel(zone.aspect))},
                                     {"top", zone.covered.top},
                                     {"bottom", zone.covered.bottom},
                                     {"left", zone.covered.left},
                                     {"right", zone.covered.right},
                                     {"checked", zone.checked}});
    }
    return root.dump(2) + "\n";
}

}  // namespace tbr
