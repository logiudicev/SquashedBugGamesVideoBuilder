#include "core/OutputPreset.hpp"

#include <array>

namespace tbr {
namespace {

using enum AspectClass;

constexpr std::array<OutputPreset, 8> kPresets{{
    {"16x9-2160p", "16:9 Landscape 4K", Landscape16x9, 3840, 2160, "Steam store, YouTube, X"},
    {"9x16-2160p", "9:16 Vertical 4K", Vertical9x16, 2160, 3840, "TikTok, YouTube Shorts, Instagram Reels"},
    {"1x1-2160p", "1:1 Square 4K", Square1x1, 2160, 2160, "Instagram feed, Facebook, X"},
    {"4x5-2160p", "4:5 Portrait 4K", Portrait4x5, 2160, 2700, "Instagram and Facebook mobile feeds"},
    {"16x9-1080p", "16:9 Landscape 1080p", Landscape16x9, 1920, 1080, "Steam store, YouTube, X"},
    {"9x16-1080p", "9:16 Vertical 1080p", Vertical9x16, 1080, 1920, "TikTok, YouTube Shorts, Instagram Reels"},
    {"1x1-1080p", "1:1 Square 1080p", Square1x1, 1080, 1080, "Instagram feed, Facebook, X"},
    {"4x5-1080p", "4:5 Portrait 1080p", Portrait4x5, 1080, 1350, "Instagram and Facebook mobile feeds"},
}};

}  // namespace

std::span<const OutputPreset> outputPresets() { return kPresets; }

std::optional<OutputPreset> findOutputPreset(std::string_view id) {
    for (const OutputPreset& preset : kPresets) {
        if (preset.id == id) return preset;
    }
    return std::nullopt;
}

std::string_view aspectLabel(AspectClass aspect) {
    switch (aspect) {
        case Landscape16x9: return "16:9";
        case Vertical9x16: return "9:16";
        case Square1x1: return "1:1";
        case Portrait4x5: return "4:5";
    }
    return "?";
}

}  // namespace tbr
