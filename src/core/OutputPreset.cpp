#include "core/OutputPreset.hpp"

#include <nlohmann/json.hpp>

#include <array>
#include <cmath>
#include <deque>
#include <fstream>
#include <set>
#include <vector>

namespace tbr {
namespace {

using enum AspectClass;

constexpr std::array<OutputPreset, 8> kPresets{{
    {"16x9-2160p", "16:9 Landscape 4K", Landscape16x9, 3840, 2160, "Steam store, YouTube, X"},
    {"9x16-2160p", "9:16 Vertical 4K", Vertical9x16, 2160, 3840, "TikTok, YouTube Shorts, Instagram Reels"},
    {"1x1-2160p", "1:1 Square 4K", Square1x1, 2160, 2160, "Instagram feed, Facebook, X"},
    {"4x5-2160p", "4:5 Portrait 4K", Portrait4x5, 2160, 2700, "Instagram and Facebook mobile feeds"},
    {"16x9-1080p", "16:9 Landscape 1080p", Landscape16x9, 1920, 1080, "Steam store, YouTube, X"},
    {"9x16-1080p", "9:16 Vertical 1080p", Vertical9x16, 1080, 1920, "TikTok, YouTube Shorts, Instagram Reels"},
    {"1x1-1080p", "1:1 Square 1080p", Square1x1, 1080, 1080, "Instagram feed, Facebook, X"},
    {"4x5-1080p", "4:5 Portrait 1080p", Portrait4x5, 1080, 1350, "Instagram and Facebook mobile feeds"},
}};

// Formats loaded from a file. The strings live in `loadedText`, which never
// moves its elements, so the views in `loaded` stay valid.
std::vector<OutputPreset> loaded;
std::deque<std::string> loadedText;

}  // namespace

std::span<const OutputPreset> outputPresets() {
    if (!loaded.empty()) return loaded;
    return kPresets;
}

AspectClass nearestAspect(int width, int height) {
    const double ratio = static_cast<double>(width) / static_cast<double>(std::max(height, 1));
    AspectClass best = Landscape16x9;
    double bestDistance = 1e9;
    for (const auto& [aspect, value] : {std::pair{Landscape16x9, 16.0 / 9.0}, std::pair{Vertical9x16, 9.0 / 16.0},
                                        std::pair{Square1x1, 1.0}, std::pair{Portrait4x5, 4.0 / 5.0}}) {
        // Compared as ratios of ratios, so that 21:9 is "near 16:9", not "far from everything".
        const double distance = std::fabs(std::log(ratio / value));
        if (distance < bestDistance) best = aspect, bestDistance = distance;
    }
    return best;
}

void resetOutputFormats() {
    loaded.clear();
    loadedText.clear();
}

std::optional<std::string> loadOutputFormats(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return std::nullopt;
    const nlohmann::json root = nlohmann::json::parse(in, nullptr, false, true);
    if (!root.is_object() || !root.contains("formats") || !root["formats"].is_array()) {
        return "the formats file must be a JSON object with a \"formats\" list";
    }
    std::vector<OutputPreset> formats;
    std::deque<std::string> text;
    std::set<std::string> ids;
    for (const nlohmann::json& item : root["formats"]) {
        const std::string where = "format " + std::to_string(formats.size() + 1);
        if (!item.is_object()) return where + " must be an object";
        const auto textOf = [&](const char* key) { return item.contains(key) && item[key].is_string() ? item[key].get<std::string>() : std::string(); };
        const auto sizeOf = [&](const char* key) { return item.contains(key) && item[key].is_number_integer() ? item[key].get<int>() : 0; };
        const std::string id = textOf("id");
        if (id.empty()) return where + " needs an \"id\"";
        for (const char ch : id) {
            if (!((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '_')) {
                return where + ": the id \"" + id + "\" may only use lower-case letters, digits, '-' and '_'";
            }
        }
        if (!ids.insert(id).second) return "two formats share the id \"" + id + "\"";
        const int width = sizeOf("width"), height = sizeOf("height");
        for (const int size : {width, height}) {
            if (size < 16 || size > 8192 || size % 2 != 0) return where + " (\"" + id + "\"): width and height must be even numbers from 16 to 8192";
        }
        std::string label = textOf("label");
        if (label.empty()) label = id;
        const std::string_view idView = text.emplace_back(id);
        const std::string_view labelView = text.emplace_back(std::move(label));
        const std::string_view platformsView = text.emplace_back(textOf("platforms"));
        formats.push_back({idView, labelView, nearestAspect(width, height), width, height, platformsView});
    }
    if (formats.empty()) return "the formats file lists no formats";
    loaded = std::move(formats);
    loadedText = std::move(text);
    return std::nullopt;
}

std::optional<OutputPreset> findOutputPreset(std::string_view id) {
    for (const OutputPreset& preset : outputPresets()) {
        if (preset.id == id) return preset;
    }
    return std::nullopt;
}

std::string_view aspectLabel(AspectClass aspect) {
    switch (aspect) {
        case Landscape16x9: return "16:9";
        case Vertical9x16: return "9:16";
        case Square1x1: return "1:1";
        case Portrait4x5: return "4:5";
    }
    return "?";
}

}  // namespace tbr
