// Finds a game's HUD: the parts of the screen that stay put while the game
// moves. Health bars, score read-outs and debug text draw the same edges in
// the same place in almost every frame; the world behind them does not.
//
// From that it suggests how to keep the HUD out of a video: strips to trim
// from the top or bottom where the HUD is spread across the screen, and
// small blur patches for isolated elements.
#pragma once

#include "core/Project.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace tbr::analysis {

/// Counts, for every pixel of a small gray picture, in how many frames a
/// sharp edge was there.
class EdgePersistence {
public:
    EdgePersistence(int width, int height);

    /// Adds one frame of `width` x `height` gray values, rows top to bottom.
    void add(const std::uint8_t* gray);

    [[nodiscard]] int width() const { return width_; }
    [[nodiscard]] int height() const { return height_; }
    [[nodiscard]] int frames() const { return frames_; }
    /// The fraction of frames (0 to 1) with an edge at each pixel.
    [[nodiscard]] std::vector<float> fractions() const;
    /// The fraction of the picture (0 to 1) whose brightness changed over the
    /// frames. Low means a locked-off or frozen scene, where "what stays put"
    /// says nothing about a HUD.
    [[nodiscard]] double movingFraction() const;

private:
    int width_, height_, frames_ = 0;
    std::vector<std::uint32_t> counts_;
    std::vector<double> sum_, squares_;
};

struct HudSuggestion {
    EdgeTrim trim;                  ///< Top and bottom only; sides are left to patches.
    std::vector<CoverRect> covers;  ///< At most kMaxCovers, largest first.
    [[nodiscard]] bool any() const { return trim.any() || !covers.empty(); }
    /// "trim the top 16 %, blur 2 areas", for telling the user what was found.
    [[nodiscard]] std::string describe() const;
};

/// Turns a persistence map (see EdgePersistence::fractions; several captures
/// may be averaged) into a suggestion.
[[nodiscard]] HudSuggestion suggestHudFix(const std::vector<float>& fractions, int width, int height);

struct HudDetectResult {
    HudSuggestion suggestion;
    std::string error;  ///< Set when a capture could not be read.
};

/// Samples frames across each capture and suggests one fix for all of them.
/// `progress` (0 to 1) may be empty; returning false from it cancels.
[[nodiscard]] HudDetectResult detectHud(const std::vector<std::filesystem::path>& captures,
                                        const std::function<bool(double)>& progress = {});

}  // namespace tbr::analysis
