// Generates a reference movie: colour bars, a grey ramp, a moving marker and
// a beep with a flash once a second. Useful for checking colour, sync and
// smoothness through any player or upload pipeline.
#pragma once

#include "media/MovieWriter.hpp"

#include <filesystem>
#include <string>

namespace tbr::media {

/// One picture of the pattern. Exposed for tests.
void drawTestPattern(Image& image, std::int64_t frameIndex, Rate rate);

/// Writes `seconds` of the pattern. Returns an empty string on success.
[[nodiscard]] std::string writeTestPattern(const std::filesystem::path& file, const MovieSettings& settings,
                                           int seconds);

}  // namespace tbr::media
