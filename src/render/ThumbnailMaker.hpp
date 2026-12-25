// Makes a set of thumbnails and covers for one cut of a project: finds the
// frames that make good ones among the blows of its shots, and draws each
// design in the shape of each place it goes to.
#pragma once

#include "core/BrandConfig.hpp"
#include "core/Project.hpp"
#include "graphics/Thumbnail.hpp"

#include <filesystem>
#include <functional>
#include <optional>
#include <span>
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
    int set = 0;                          ///< 0 the best frames, 1 the next best, and so on: never the same pictures as the set before.
    std::int64_t frame = -1;              ///< 0 or more: this frame of the cut rather than ones found.
    std::vector<std::string> places;      ///< Ids; empty: all.
    /// Called with progress 0 to 1. Return false to cancel.
    std::function<bool(double)> progress;
};

/// A frame a set can use, kept beside it at full size with nothing over it.
struct ThumbnailMoment {
    std::filesystem::path file;
    std::int64_t frame = 0;            ///< Of the cut it came from.
    float x = 0.5f, y = 0.55f;         ///< Where its subject is.
};

/// One finished picture, and all it takes to draw it again.
struct ThumbnailPicture {
    std::filesystem::path file;
    std::string place, design;         ///< Ids; "box-art" is not drawn from moments and cannot be edited.
    int moment[2] = {0, 0};            ///< Which of the set's moments ("two-moments" uses both).
    std::string words;
    bool ownWords = false;             ///< Typed for this picture: the set's words leave it alone.
    graphics::ThumbnailEdit edit;
};

/// A set on disk: the pictures, the moments and what was changed by hand.
struct ThumbnailAlbum {
    std::filesystem::path folder;
    int set = 0;
    std::vector<ThumbnailMoment> moments;
    std::vector<ThumbnailPicture> pictures;
};
[[nodiscard]] ThumbnailAlbum loadThumbnailAlbum(const std::filesystem::path& folder, std::string& error);
[[nodiscard]] std::string saveThumbnailAlbum(const ThumbnailAlbum& album);

/// Draws one picture of a set from its moments (`shots`: one, or two for "two-moments").
[[nodiscard]] media::Image drawThumbnail(const ThumbnailPicture& picture, std::span<const graphics::ThumbnailShot> shots, const BrandConfig& brand,
                                         int width, int height, std::string& error, graphics::ThumbnailHandles* handles = nullptr);
/// The same at full size, from the files, written over the picture's own file.
[[nodiscard]] std::string redrawThumbnail(const ThumbnailAlbum& album, const ThumbnailPicture& picture, const BrandConfig& brand);
[[nodiscard]] std::optional<graphics::ThumbnailDesign> findThumbnailDesign(const std::string& id);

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
