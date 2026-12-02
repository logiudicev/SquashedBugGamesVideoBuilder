// Finding footage and music that were moved after a project was saved.
#pragma once

#include "core/Project.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace tbr {

struct RelinkResult {
    int found = 0;                          ///< Files located and re-pointed.
    std::vector<std::string> stillMissing;  ///< File names that could not be found.
};

/// The names of the project's footage and music files that do not exist.
[[nodiscard]] std::vector<std::string> missingFiles(const Project& project);

/// For every missing footage or music file, looks for a file of the same name
/// (ignoring letter case) in `folders` and up to four levels below them, and
/// points the project at it. Files that exist are left alone.
RelinkResult relinkMissing(Project& project, const std::vector<std::filesystem::path>& folders);

}  // namespace tbr
