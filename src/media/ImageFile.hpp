// Reading still pictures (logos, badges) and writing PNG files.
#pragma once

#include "media/Image.hpp"

#include <filesystem>
#include <string>

namespace tbr::media {

/// Loads a PNG, JPEG, WebP, BMP or TGA picture as 8-bit RGBA with straight
/// alpha. A moving picture (see isMovieFile) gives its last frame. Returns an empty image and sets `error` on failure.
[[nodiscard]] Image loadImage(const std::filesystem::path& file, std::string& error);

/// Writes `image` as a PNG, to a temporary name first. Returns an empty string
/// on success, otherwise the reason.
[[nodiscard]] std::string savePng(const Image& image, const std::filesystem::path& file);

/// The same as a JPEG of high quality, for places that limit a picture's size
/// in bytes. Transparency is lost.
[[nodiscard]] std::string saveJpeg(const Image& image, const std::filesystem::path& file);

}  // namespace tbr::media
