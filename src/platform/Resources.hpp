// Locates the folder that holds assets/ and config/ at run time.
#pragma once

#include <filesystem>
#include <optional>
#include <string>

namespace tbr {

/// Returns the first directory containing "assets/fonts", searching in order:
/// `overrideDir` (the --root option), the TBR_STUDIO_ROOT environment
/// variable, then the executable's directory and each of its parents. The
/// last rule finds the repository when running from a build folder and finds
/// the install folder when the assets are shipped beside the program.
[[nodiscard]] std::optional<std::filesystem::path> findResourceRoot(const std::filesystem::path& overrideDir = {});

/// Where each run's log file goes: "logs" in the program's own settings
/// folder (on Linux ~/.local/share/Squashed Bug Games/TBR Trailer Studio/logs,
/// on macOS under ~/Library/Application Support, on Windows under %APPDATA%).
/// Empty if the system has no such folder.
[[nodiscard]] std::filesystem::path logFolder();

}  // namespace tbr
