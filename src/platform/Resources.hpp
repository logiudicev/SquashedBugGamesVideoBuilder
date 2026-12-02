// Locates the folder that holds assets/ and config/ at run time.
#pragma once

#include <filesystem>
#include <optional>

namespace tbr {

/// Returns the first directory containing "assets/fonts", searching in order:
/// `overrideDir` (the --root option), the TBR_STUDIO_ROOT environment
/// variable, then the executable's directory and each of its parents. The
/// last rule finds the repository when running from a build folder and finds
/// the install folder when the assets are shipped beside the program.
[[nodiscard]] std::optional<std::filesystem::path> findResourceRoot(const std::filesystem::path& overrideDir = {});

}  // namespace tbr
