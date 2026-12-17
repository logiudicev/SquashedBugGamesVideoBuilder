#include "core/Preferences.hpp"

#include "core/PathText.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>

namespace tbr {

Preferences loadPreferences(const std::filesystem::path& file) {
    Preferences preferences;
    std::ifstream in(file, std::ios::binary);
    if (!in) return preferences;
    const nlohmann::json root = nlohmann::json::parse(in, nullptr, false);
    if (!root.is_object()) return preferences;
    if (const auto it = root.find("interface_zoom"); it != root.end() && it->is_number()) {
        preferences.interfaceZoom = std::clamp(it->get<double>(), 0.7, 2.0);
    }
    if (const auto it = root.find("export_presets"); it != root.end() && it->is_array()) {
        std::vector<std::string> ids;
        for (const auto& id : *it) {
            if (id.is_string()) ids.push_back(id.get<std::string>());
        }
        preferences.exportPresets = std::move(ids);
    }
    if (const auto it = root.find("export_draft"); it != root.end() && it->is_boolean()) preferences.exportDraft = it->get<bool>();
    if (const auto it = root.find("export_thumbnail"); it != root.end() && it->is_boolean()) preferences.exportThumbnail = it->get<bool>();
    if (const auto it = root.find("full_editor"); it != root.end() && it->is_boolean()) preferences.fullEditor = it->get<bool>();
    if (const auto it = root.find("built_in_file_window"); it != root.end() && it->is_boolean()) preferences.builtInFileWindow = it->get<bool>();
    if (const auto it = root.find("speech_model"); it != root.end() && it->is_string()) preferences.speechModel = pathFromUtf8(it->get<std::string>());
    if (const auto it = root.find("saved_areas"); it != root.end() && it->is_array()) {
        for (const auto& item : *it) {
            if (!item.is_object() || !item.contains("name") || !item["name"].is_string() || !item.contains("areas") || !item["areas"].is_array()) continue;
            SavedAreas saved;
            saved.name = item["name"].get<std::string>();
            for (const auto& area : item["areas"]) {
                const auto value = [&](const char* key) {
                    return area.is_object() && area.contains(key) && area[key].is_number() ? std::clamp(area[key].get<double>(), 0.0, 1.0) : 0.0;
                };
                if (saved.areas.size() < kMaxCovers) saved.areas.push_back({value("x"), value("y"), value("width"), value("height")});
            }
            if (!saved.name.empty() && preferences.savedAreas.size() < kMaxSavedAreas) preferences.savedAreas.push_back(std::move(saved));
        }
    }
    if (const auto it = root.find("recent_projects"); it != root.end() && it->is_array()) {
        for (const auto& item : *it) {
            if (item.is_string() && !item.get<std::string>().empty() && preferences.recentProjects.size() < kMaxRecentProjects) {
                preferences.recentProjects.push_back(pathFromUtf8(item.get<std::string>()));
            }
        }
    }
    return preferences;
}

std::optional<std::string> savePreferences(const Preferences& preferences, const std::filesystem::path& file) {
    nlohmann::json root = {{"interface_zoom", preferences.interfaceZoom},
                           {"export_draft", preferences.exportDraft},
                           {"export_thumbnail", preferences.exportThumbnail},
                           {"full_editor", preferences.fullEditor},
                           {"built_in_file_window", preferences.builtInFileWindow},
                           {"speech_model", pathToUtf8(preferences.speechModel)}};
    if (preferences.exportPresets) root["export_presets"] = *preferences.exportPresets;
    if (!preferences.recentProjects.empty()) {
        root["recent_projects"] = nlohmann::json::array();
        for (const std::filesystem::path& recent : preferences.recentProjects) root["recent_projects"].push_back(pathToUtf8(recent));
    }
    if (!preferences.savedAreas.empty()) {
        root["saved_areas"] = nlohmann::json::array();
        for (const SavedAreas& saved : preferences.savedAreas) {
            nlohmann::json areas = nlohmann::json::array();
            for (const CoverRect& area : saved.areas) areas.push_back({{"x", area.x}, {"y", area.y}, {"width", area.width}, {"height", area.height}});
            root["saved_areas"].push_back({{"name", saved.name}, {"areas", std::move(areas)}});
        }
    }
    std::error_code ec;
    if (file.has_parent_path()) std::filesystem::create_directories(file.parent_path(), ec);
    // Written beside the real file and renamed, so a crash cannot leave half a file.
    std::filesystem::path temporary = file;
    temporary += ".tmp";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        out << root.dump(2) << '\n';
        if (!out) return "cannot write the preferences file";
    }
    std::filesystem::rename(temporary, file, ec);
    if (ec) return "cannot write the preferences file: " + ec.message();
    return std::nullopt;
}

}  // namespace tbr
