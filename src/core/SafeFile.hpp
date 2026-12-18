// Replacing a file safely: write a temporary file beside it, then rename.
//
// On Windows a file that was just written is often held open for a moment by
// an antivirus scanner or the search indexer, and renaming over it fails with
// a sharing violation. That is not an error worth showing: it passes in a few
// milliseconds. And nothing here may throw: a failed save is reported, never
// a reason to close the program.
#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace tbr {

/// Writes `content` to `file` through a temporary file beside it, so a crash
/// or a full disk never leaves half a file. Retries the rename for a short
/// while when the file is briefly locked. Never throws. Returns why it could
/// not, or nothing.
[[nodiscard]] std::optional<std::string> replaceFileContents(const std::filesystem::path& file, std::string_view content);

/// Renames `temp` over `target`, retrying briefly while either is locked.
/// Removes `temp` if it still cannot. Never throws.
[[nodiscard]] std::optional<std::string> replaceFileWith(const std::filesystem::path& temp, const std::filesystem::path& target);

}  // namespace tbr
