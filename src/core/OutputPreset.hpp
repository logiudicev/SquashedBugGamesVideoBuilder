// The deliverable formats the studio can export. One project timeline renders
// to any of them; nothing here depends on the size of the editing monitor.
#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <span>
#include <string_view>

namespace tbr {

enum class AspectClass { Landscape16x9, Vertical9x16, Square1x1, Portrait4x5 };

struct OutputPreset {
    std::string_view id;         ///< Stable identifier used in project files and on the command line.
    std::string_view label;      ///< Name shown in the interface.
    AspectClass aspect;
    int width;                   ///< Pixels. Always even, as 4:2:0 video requires.
    int height;                  ///< Pixels. Always even.
    std::string_view platforms;  ///< Where this format is meant to be published.

    [[nodiscard]] constexpr bool is4k() const { return width >= 2160 && height >= 2160; }
};

/// Every format on offer, masters first: the ones from the formats file if
/// one was loaded (see loadOutputFormats), otherwise the built-in eight.
[[nodiscard]] std::span<const OutputPreset> outputPresets();

/// Replaces the list of formats with the ones in a JSON file, for example
/// config/formats.json:
///   { "formats": [ { "id": "21x9-1080p", "label": "21:9 Banner", "width": 2560,
///                    "height": 1080, "platforms": "Steam library hero" } ] }
/// Widths and heights must be even, from 16 to 8192. Returns an error and
/// leaves the list as it was if the file is wrong; a missing file is not an
/// error (the built-in formats stay). Call once at start-up, before any
/// other thread uses outputPresets().
[[nodiscard]] std::optional<std::string> loadOutputFormats(const std::filesystem::path& file);

/// Back to the built-in formats (for tests).
void resetOutputFormats();

/// The standard shape closest to a width and height; decides which safe
/// margins and which per-shape framing a custom format uses.
[[nodiscard]] AspectClass nearestAspect(int width, int height);

/// Looks a preset up by its id, for example "16x9-2160p".
[[nodiscard]] std::optional<OutputPreset> findOutputPreset(std::string_view id);

/// "16:9", "9:16", "1:1" or "4:5".
[[nodiscard]] std::string_view aspectLabel(AspectClass aspect);

}  // namespace tbr
