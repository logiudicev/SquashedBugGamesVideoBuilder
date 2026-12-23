// Watches a capture once, at low resolution, and records for every quarter
// second how much is happening and where, so the automatic editor can choose
// the exciting moments, skip menus and black frames, and aim vertical crops.
#pragma once

#include "core/Time.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace tbr::analysis {

/// A rectangle in fractions of the picture (0 to 1), top-left origin. Used to
/// keep health bars, timers and counters from being mistaken for action.
struct MaskRect {
    double x = 0, y = 0, width = 0, height = 0;
    bool operator==(const MaskRect&) const = default;
};

struct FootageWindow {
    float motion = 0;      ///< Change between frames once camera travel is taken out, 0 to 1 within this file.
    float travel = 0;      ///< How steadily the camera is scrolling (running, walking on), 0 to 1.
    float flash = 0;       ///< Strongest sudden brightening (hit sparks, explosions), 0 to 1.
    float sound = 0;       ///< Strongest sudden rise in loudness, 0 to 1.
    float intensity = 0;   ///< Combined: the editor's measure of excitement. Hits count, travel does not.
    float centerX = 0.5f;  ///< Where the movement is, 0 (left) to 1 (right).
    float centerY = 0.5f;  ///< 0 (top) to 1 (bottom).
    float brightness = 0;  ///< Average picture brightness, 0 to 1.
    bool usable = true;    ///< False for still screens (pause, menus) and black frames.
    /// How the movement is spread from left to right, in sixteen equal
    /// strips; the shares add up to 1 (or are all 0 when nothing moves).
    std::array<float, 16> columns{};
    /// Where the hero is in this window, 0 (left) to 1 (right), followed
    /// through the capture; below 0 if the capture has nobody to follow.
    float heroX = -1.0f;
    bool operator==(const FootageWindow&) const = default;
};

struct FootageAnalysis {
    static constexpr int kVersion = 7;  ///< Raise when the analysis changes, so caches are redone.
    Time windowLength = Time{kTicksPerSecond / 4};
    std::vector<FootageWindow> windows;
    std::vector<MaskRect> masks;  ///< The masks the analysis was made with.
    /// What 1.0 of motion, flash and sound is in this capture, as measured,
    /// so that captures can be compared; 0 when not measured.
    double motionLevel = 0, flashLevel = 0, soundLevel = 0;

    /// The share of a window's movement that is beside the hero, within reach of a blow.
    [[nodiscard]] double besideHero(std::size_t index) const;
    [[nodiscard]] Time duration() const { return windowLength * static_cast<std::int64_t>(windows.size()); }
    [[nodiscard]] std::size_t windowAt(Time t) const;
    /// Mean intensity over [start, start + length), counting unusable windows as zero.
    [[nodiscard]] double intensityOver(Time start, Time length) const;
    /// True if every window touching [start, start + length) is usable.
    [[nodiscard]] bool usableOver(Time start, Time length) const;
    /// The stretches skipped as unusable (still, dark), as [start, end) in
    /// time order, with neighboring windows joined.
    [[nodiscard]] std::vector<std::pair<Time, Time>> unusableRanges() const;
    /// Intensity-weighted position of the action over the range.
    void centerOver(Time start, Time length, double& x, double& y) const;
    /// Where to center a crop that keeps `cropWidth` (0 to 1) of the picture's
    /// width so that it holds as much of the action as it can over the range.
    /// Unlike the average position, this never lands in the empty space
    /// between two fighters: it frames the busier group, and what is on
    /// screen throughout (the hero the camera follows) outweighs what flies by.
    [[nodiscard]] double cropCenterOver(Time start, Time length, double cropWidth) const;
    /// Where the hero usually stands, 0 (left) to 1 (right), if the capture
    /// has such a place: most games keep the player at one spot on screen and
    /// move the world, so over a whole capture that spot moves the most.
    /// Nothing if no part of the picture stands out.
    [[nodiscard]] std::optional<double> heroPosition() const;
    /// cropCenterOver, but never so far from the hero's usual place (if there
    /// is one) that the hero leaves the middle of the crop.
    [[nodiscard]] double heroCropCenterOver(Time start, Time length, double cropWidth) const;
    /// Where the followed hero is at a moment of the capture, glided between
    /// the windows; nothing if the capture has nobody to follow.
    [[nodiscard]] std::optional<double> heroAt(Time t) const;
    /// The height in the picture where the movement usually is, 0 (top) to
    /// 1 (bottom): where the characters stand. 0.5 if nothing moves.
    [[nodiscard]] double actionHeight() const;
};

/// Scores the excitement (`intensity`) of captures that are used together on
/// one scale, so that the liveliest moment of a dull capture does not count
/// for as much as a brawl in another. Each capture is scored by itself when
/// it is analyzed. Captures without measured levels are left as they are.
void scoreTogether(const std::vector<FootageAnalysis*>& captures);

/// A good place to cut to: a peak of excitement.
struct Moment {
    Time peak{};        ///< Center of the most intense window.
    double score = 0;   ///< Intensity around the peak, 0 to 1.
};

/// The peaks of intensity, strongest first, at least `minimumGap` apart.
[[nodiscard]] std::vector<Moment> findMoments(const FootageAnalysis& analysis, Time minimumGap);

struct AnalyzeOptions {
    std::vector<MaskRect> masks;
    /// Called with progress 0 to 1. Return false to cancel.
    std::function<bool(double)> progress;
    /// analyzeFootageCached keeps each capture's small pictures beside the
    /// analyses (about 8 MB a minute of busy footage at most), so that other
    /// masks re-score without decoding. Beyond this many bytes, the pictures
    /// used longest ago are let go; 0 keeps none.
    std::uintmax_t picturesBudget = std::uintmax_t{4} << 30;
};

struct AnalyzeResult {
    std::optional<FootageAnalysis> analysis;
    std::string error;
    [[nodiscard]] bool ok() const { return analysis.has_value(); }
};

/// Decodes the whole file once. Takes roughly a tenth of its playing time.
[[nodiscard]] AnalyzeResult analyzeFootage(const std::filesystem::path& file, const AnalyzeOptions& options = {});

/// analyzeFootage, also writing the small pictures it judged to `picturesFile`
/// (if not empty) so that other masks can be scored later without decoding.
[[nodiscard]] AnalyzeResult analyzeFootageKeeping(const std::filesystem::path& file, const AnalyzeOptions& options,
                                                  const std::filesystem::path& picturesFile);

/// Loads a cached analysis of `file` from `cacheDir`, or analyzes it and
/// stores the result there. The cache entry is tied to the file's size and
/// modification time and to the masks. When only the masks have changed, the
/// kept pictures are scored again without decoding the file.
[[nodiscard]] AnalyzeResult analyzeFootageCached(const std::filesystem::path& file, const std::filesystem::path& cacheDir,
                                                 const AnalyzeOptions& options = {});

[[nodiscard]] std::string analysisToJson(const FootageAnalysis& analysis);
[[nodiscard]] AnalyzeResult analysisFromJson(std::string_view json);

}  // namespace tbr::analysis
