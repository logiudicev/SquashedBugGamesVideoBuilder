#include "core/FolderListing.hpp"

#include "core/PathText.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>

namespace tbr {

namespace fs = std::filesystem;

namespace {

std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

void addDrivesUnder(const fs::path& parent, std::vector<Place>& places) {
    std::error_code ec;
    std::vector<Place> found;
    for (fs::directory_iterator it(parent, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code isFolder;
        if (it->is_directory(isFolder)) found.push_back({pathToUtf8(it->path().filename()), it->path()});
    }
    std::sort(found.begin(), found.end(), [](const Place& a, const Place& b) { return lower(a.name) < lower(b.name); });
    places.insert(places.end(), found.begin(), found.end());
}

}  // namespace

std::vector<std::string> extensionsOf(const std::string& pattern) {
    std::vector<std::string> extensions;
    std::size_t start = 0;
    while (start <= pattern.size()) {
        const std::size_t end = std::min(pattern.find(';', start), pattern.size());
        std::string one = lower(pattern.substr(start, end - start));
        if (one == "*") return {};
        if (!one.empty()) extensions.push_back(one.front() == '.' ? one : "." + one);
        start = end + 1;
    }
    return extensions;
}

bool hasExtension(const fs::path& file, const std::vector<std::string>& extensions) {
    if (extensions.empty()) return true;
    const std::string extension = lower(pathToUtf8(file.extension()));
    return std::find(extensions.begin(), extensions.end(), extension) != extensions.end();
}

std::vector<FolderEntry> listFolder(const fs::path& folder, const std::vector<std::string>& extensions, std::string* error) {
    std::vector<FolderEntry> entries;
    std::error_code ec;
    fs::directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec);
    if (ec) {
        if (error) *error = "This folder cannot be opened: " + ec.message();
        return entries;
    }
    for (const fs::directory_iterator end; !ec && it != end; it.increment(ec)) {
        FolderEntry entry;
        entry.path = it->path();
        entry.name = pathToUtf8(entry.path.filename());
        if (entry.name.empty() || entry.name.front() == '.') continue;
        std::error_code kind;
        entry.folder = it->is_directory(kind);
        if (!entry.folder) {
            if (!it->is_regular_file(kind) || !hasExtension(entry.path, extensions)) continue;
            entry.bytes = it->file_size(kind);
            if (kind) entry.bytes = 0;
        }
        entries.push_back(std::move(entry));
    }
    std::sort(entries.begin(), entries.end(), [](const FolderEntry& a, const FolderEntry& b) {
        if (a.folder != b.folder) return a.folder;
        const std::string la = lower(a.name);
        const std::string lb = lower(b.name);
        return la != lb ? la < lb : a.name < b.name;
    });
    return entries;
}

std::vector<Place> usefulPlaces(const std::vector<Place>& wanted) {
    std::vector<Place> places;
    std::error_code ec;
    for (const Place& place : wanted) {
        if (place.folder.empty() || !fs::is_directory(place.folder, ec)) continue;
        const fs::path same = fs::weakly_canonical(place.folder, ec);
        const bool repeat = std::any_of(places.begin(), places.end(), [&](const Place& have) {
            std::error_code compare;
            return fs::weakly_canonical(have.folder, compare) == same;
        });
        if (!repeat) places.push_back(place);
    }
#if defined(_WIN32)
    for (char letter = 'A'; letter <= 'Z'; ++letter) {
        const fs::path drive = std::string(1, letter) + ":\\";
        if (fs::exists(drive, ec)) places.push_back({std::string(1, letter) + ":", drive});
    }
#elif defined(__APPLE__)
    addDrivesUnder("/Volumes", places);
#else
    if (const char* user = std::getenv("USER"); user && *user) {
        addDrivesUnder(fs::path("/media") / user, places);
        addDrivesUnder(fs::path("/run/media") / user, places);
    }
    addDrivesUnder("/mnt", places);
    places.push_back({"Computer", "/"});
#endif
    return places;
}

fs::path nearestFolder(const fs::path& wanted) {
    std::error_code ec;
    fs::path folder = wanted;
    while (!folder.empty()) {
        if (fs::is_directory(folder, ec)) return folder;
        const fs::path parent = folder.parent_path();
        if (parent == folder) break;
        folder = parent;
    }
    return fs::current_path(ec);
}

std::string sizeLabel(std::uintmax_t bytes) {
    char text[32];
    const double size = static_cast<double>(bytes);
    if (size >= 1e9) {
        std::snprintf(text, sizeof text, "%.1f GB", size / 1e9);
    } else if (size >= 1e6) {
        std::snprintf(text, sizeof text, "%.0f MB", size / 1e6);
    } else {
        std::snprintf(text, sizeof text, "%.0f KB", std::max(size / 1e3, 1.0));
    }
    return text;
}

}  // namespace tbr
