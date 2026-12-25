// Makes a set of thumbnails and covers for one cut of a project: finds the
// frames that make good ones among the blows of its shots, and draws each
// design in the shape of each place it goes to.
#pragma once

#include "core/BrandConfig.hpp"
#include "core/Project.hpp"
#include "graphics/Thumbnail.hpp"

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace tbr {

/// Where a cover goes and how large it has to be there.
struct ThumbnailPlace {
    const char* id;     ///< Starts the file's name.
    const char* label;
    int width, height;
};
[[nodiscard]] const std::vector<ThumbnailPlace>& thumbnailPlaces();

struct ThumbnailOptions {
    std::string cutId;                    ///< Empty: the project's first cut.
    std::filesystem::path folder;         ///< Made if it is not there.
    std::string words;                    ///< For the designs with words; empty: the project's own, else from the brand's callouts. '\n' starts a line.
    int set = 0;                          ///< 0 the best frames, 1 the next best, and so on.
    std::int64_t frame = -1;              ///< 0 or more: this frame of the cut rather than ones found.
    std::vector<std::string> places;      ///< Ids; empty: all.
    /// Called with progress 0 to 1. Return false to cancel.
    std::function<bool(double)> progress;
};

struct ThumbnailFile {
    std::filesystem::path file;
    std::string place, design;
};

struct ThumbnailSet {
    std::string error;                 ///< Empty on success.
    std::vector<ThumbnailFile> files;  ///< Written, in order: place by place, A to G.
    std::vector<std::string> warnings;
};

/// Requires an initialized GpuDevice on the calling thread.
[[nodiscard]] ThumbnailSet makeThumbnails(const Project& project, const BrandConfig& brand, const ThumbnailOptions& options);

/// The words the designs use when none are typed: up to two different short
/// callouts, then the game's title.
[[nodiscard]] std::vector<std::string> automaticThumbnailWords(const BrandConfig& brand);

}  // namespace tbr
