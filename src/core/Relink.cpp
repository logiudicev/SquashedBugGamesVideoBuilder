#include "core/Relink.hpp"

#include "core/PathText.hpp"

#include <algorithm>
#include <map>
#include <system_error>

namespace tbr {
namespace fs = std::filesystem;
namespace {

constexpr int kMaxDepth = 4;
// A stop for folders that turn out to be a whole disk.
constexpr int kMaxEntries = 50000;

std::string lowerName(const fs::path& file) {
    std::string name = pathToUtf8(file.filename());
    for (char& c : name) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return name;
}

bool isFile(const fs::path& file) {
    std::error_code ec;
    return fs::is_regular_file(file, ec);
}

}  // namespace

std::vector<std::string> missingFiles(const Project& project) {
    std::vector<std::string> names;
    for (const ProjectSource& source : project.sources) {
        if (!isFile(source.file)) names.push_back(pathToUtf8(source.file.filename()));
    }
    if (!project.music.empty() && !isFile(project.music)) names.push_back(pathToUtf8(project.music.filename()));
    for (const fs::path& song : project.moreMusic) {
        if (!isFile(song)) names.push_back(pathToUtf8(song.filename()));
    }
    for (const ProjectSound& sound : project.sounds) {
        if (!isFile(sound.file)) names.push_back(pathToUtf8(sound.file.filename()));
    }
    if (!project.spotlight.portrait.empty() && !isFile(project.spotlight.portrait)) names.push_back(pathToUtf8(project.spotlight.portrait.filename()));
    for (const Cut& cut : project.cuts) {
        for (const Overlay& overlay : cut.overlays) {
            if (!overlay.file.empty() && !isFile(overlay.file)) names.push_back(pathToUtf8(overlay.file.filename()));
        }
        for (const AudioClip& clip : cut.audioClips) {
            if (!isFile(clip.file)) names.push_back(pathToUtf8(clip.file.filename()));
        }
    }
    return names;
}

RelinkResult relinkMissing(Project& project, const std::vector<fs::path>& folders) {
    RelinkResult result;
    // What is wanted, by lower-case file name.
    std::map<std::string, fs::path> wanted;
    for (const ProjectSource& source : project.sources) {
        if (!isFile(source.file)) wanted.emplace(lowerName(source.file), fs::path{});
    }
    const bool musicMissing = !project.music.empty() && !isFile(project.music);
    if (musicMissing) wanted.emplace(lowerName(project.music), fs::path{});
    for (const fs::path& song : project.moreMusic) {
        if (!isFile(song)) wanted.emplace(lowerName(song), fs::path{});
    }
    for (const ProjectSound& sound : project.sounds) {
        if (!isFile(sound.file)) wanted.emplace(lowerName(sound.file), fs::path{});
    }
    const bool portraitMissing = !project.spotlight.portrait.empty() && !isFile(project.spotlight.portrait);
    if (portraitMissing) wanted.emplace(lowerName(project.spotlight.portrait), fs::path{});
    for (const Cut& cut : project.cuts) {
        for (const Overlay& overlay : cut.overlays) {
            if (!overlay.file.empty() && !isFile(overlay.file)) wanted.emplace(lowerName(overlay.file), fs::path{});
        }
        for (const AudioClip& clip : cut.audioClips) {
            if (!isFile(clip.file)) wanted.emplace(lowerName(clip.file), fs::path{});
        }
    }
    if (wanted.empty()) return result;

    int entries = 0;
    std::size_t open = wanted.size();
    for (const fs::path& folder : folders) {
        std::error_code ec;
        fs::recursive_directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec), end;
        for (; !ec && it != end && open > 0 && entries < kMaxEntries; it.increment(ec)) {
            ++entries;
            if (it.depth() >= kMaxDepth) it.disable_recursion_pending();
            std::error_code fileError;
            if (!it->is_regular_file(fileError)) continue;
            const auto match = wanted.find(lowerName(it->path()));
            if (match != wanted.end() && match->second.empty()) {
                match->second = it->path();
                --open;
            }
        }
    }
    const auto apply = [&](fs::path& file) {
        const fs::path& replacement = wanted[lowerName(file)];
        if (replacement.empty()) {
            result.stillMissing.push_back(pathToUtf8(file.filename()));
        } else {
            file = replacement;
            ++result.found;
        }
    };
    for (ProjectSource& source : project.sources) {
        if (isFile(source.file)) continue;
        const fs::path was = source.file;
        apply(source.file);
        // The captions know the recording by its file.
        if (project.devlog.wordsFrom == was) project.devlog.wordsFrom = source.file;
    }
    if (musicMissing) apply(project.music);
    if (portraitMissing) apply(project.spotlight.portrait);
    for (fs::path& song : project.moreMusic) {
        if (!isFile(song)) apply(song);
    }
    for (ProjectSound& sound : project.sounds) {
        if (!isFile(sound.file)) apply(sound.file);
    }
    for (Cut& cut : project.cuts) {
        for (Overlay& overlay : cut.overlays) {
            if (!overlay.file.empty() && !isFile(overlay.file)) apply(overlay.file);
        }
        for (AudioClip& clip : cut.audioClips) {
            if (!isFile(clip.file)) apply(clip.file);
        }
    }
    return result;
}

}  // namespace tbr
