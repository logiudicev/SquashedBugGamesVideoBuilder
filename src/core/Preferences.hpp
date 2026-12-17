// What the editor remembers between runs: choices about the program itself,
// not about any one project. Kept in a small JSON file in the user's own
// settings folder.
#pragma once

#include "core/Project.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace tbr {

/// Areas that are not action, saved under a name (usually the game's) to use again.
struct SavedAreas {
    std::string name;
    std::vector<CoverRect> areas;
    bool operator==(const SavedAreas&) const = default;
};
inline constexpr std::size_t kMaxSavedAreas = 32;
inline constexpr std::size_t kMaxRecentProjects = 10;

struct Preferences {
    double interfaceZoom = 1.0;              ///< Text and button size; 0.7 to 2.
    /// Ids of the formats ticked in the Export panel. Nothing stored: the program's own first choice.
    std::optional<std::vector<std::string>> exportPresets;
    bool exportDraft = false;
    bool exportThumbnail = true;
    /// False: the simple screen (preview, the automatic edit, export). True: timeline, inspector and all.
    bool fullEditor = false;
    /// True: always the built-in file window, never the desktop's own.
    bool builtInFileWindow = false;
    /// The speech model chosen for captions; empty: the downloaded one.
    std::filesystem::path speechModel;
    /// Named sets of areas that are not action, newest last; at most kMaxSavedAreas.
    std::vector<SavedAreas> savedAreas;
    /// Projects opened or saved lately, newest first; at most kMaxRecentProjects.
    std::vector<std::filesystem::path> recentProjects;
    bool operator==(const Preferences&) const = default;
};

/// Reads preferences. A missing, damaged or partly wrong file is not an
/// error: whatever cannot be read keeps its default.
[[nodiscard]] Preferences loadPreferences(const std::filesystem::path& file);

/// Writes preferences, creating the folder if need be. Returns an error or nothing.
[[nodiscard]] std::optional<std::string> savePreferences(const Preferences& preferences, const std::filesystem::path& file);

}  // namespace tbr
