// What the built-in file window shows: the folders and files of one folder,
// and the short list of places a user starts from. No drawing here, so it
// can be tested without a screen.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace tbr {

struct FolderEntry {
    std::string name;  ///< UTF-8, as shown
    std::filesystem::path path;
    bool folder = false;
    std::uintmax_t bytes = 0;  ///< files only
};

/// Splits a file-dialog pattern such as "mp4;mov;mkv" into lower-case
/// extensions with their dot (".mp4"). "*" or nothing means every file: an empty list.
[[nodiscard]] std::vector<std::string> extensionsOf(const std::string& pattern);

/// True when `file` ends in one of `extensions` (any letter case), or when the list is empty.
[[nodiscard]] bool hasExtension(const std::filesystem::path& file, const std::vector<std::string>& extensions);

/// The folders, then the files with one of `extensions`, of `folder`, each
/// sorted by name without regard to letter case. Hidden entries (a leading
/// dot) are left out. A folder that cannot be read gives nothing and sets `error`.
[[nodiscard]] std::vector<FolderEntry> listFolder(const std::filesystem::path& folder, const std::vector<std::string>& extensions,
                                                  std::string* error = nullptr);

struct Place {
    std::string name;
    std::filesystem::path folder;
};

/// The places worth one click: the given folders that exist (in order,
/// repeats dropped), then plugged-in and mounted drives.
[[nodiscard]] std::vector<Place> usefulPlaces(const std::vector<Place>& wanted);

/// The folder to start in: `wanted` if it is a folder, else its nearest
/// parent that is, else the folder the program runs in.
[[nodiscard]] std::filesystem::path nearestFolder(const std::filesystem::path& wanted);

/// "3.2 GB", "410 MB", "12 KB".
[[nodiscard]] std::string sizeLabel(std::uintmax_t bytes);

}  // namespace tbr
