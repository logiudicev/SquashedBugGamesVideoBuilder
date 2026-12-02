// The deliverable formats the studio can export. One project timeline renders
// to any of them; nothing here depends on the size of the editing monitor.
#pragma once

#include <optional>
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

/// Every built-in preset, masters first.
[[nodiscard]] std::span<const OutputPreset> outputPresets();

/// Looks a preset up by its id, for example "16x9-2160p".
[[nodiscard]] std::optional<OutputPreset> findOutputPreset(std::string_view id);

/// "16:9", "9:16", "1:1" or "4:5".
[[nodiscard]] std::string_view aspectLabel(AspectClass aspect);

}  // namespace tbr
