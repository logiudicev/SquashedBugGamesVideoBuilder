// The whole automatic-edit pipeline for a project: analyze every capture
// (using the cache), find the music's beats, and build the cut: a trailer,
// or for a spotlight project the character spotlight. Runs without
// touching the GPU, so it can be called from a worker thread or the command line.
#pragma once

#include "analysis/FootageAnalysis.hpp"
#include "core/Project.hpp"
#include "editor/AutoEditor.hpp"
#include "editor/SpotlightEditor.hpp"

#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace tbr::editor {

struct AutoEditJobOptions {
    Project project;                      ///< A copy: the caller may keep editing.
    std::size_t cutIndex = 0;             ///< Which cut locked items are kept from.
    bool keepLocked = true;
    std::filesystem::path cacheDir;       ///< Where footage analyses are stored.
    PacingProfile profile = PacingProfile::Trailer;
    std::uint64_t seed = 1;
    double bodySeconds = 0.0;
    double forcedBpm = 0.0;               ///< Above zero: use this tempo instead of detecting it.
    int downbeatShift = 0;                ///< 0 to 3: start the bars this many beats later.
    std::vector<std::string> callouts;
    bool studioCard = false;              ///< Open trailers with the studio card.
    double noticeSeconds = 0.0;           ///< Above zero: open trailers with the content notice for about this long.
    std::vector<analysis::MaskRect> masks;
    /// Progress 0 to 1 and what is being done. Return false to cancel.
    std::function<bool(double, const std::string&)> progress;
};

struct AutoEditJobResult {
    std::string error;
    Cut cut;
    Time musicIn{};
    std::vector<MusicPiece> musicPlan;  ///< How the songs are joined; empty for one song as it is.
    std::vector<std::string> notes;
    std::vector<Chapter> chapters;  ///< A spotlight's intro and moves; empty for trailers.
    std::int64_t dropFrame = -1;  ///< As AutoEditResult::dropFrame; -1 for spotlights and dev logs.
    double bpm = 0.0;          ///< 0 when the project has no music.
    double beatConfidence = 0.0;
    /// For each capture analyzed (by source id): the stretches the edit skips
    /// as still or dark, unless they are marked "allow" or "must use".
    std::map<std::string, std::vector<std::pair<Time, Time>>> skipped;
};

[[nodiscard]] AutoEditJobResult runAutoEdit(const AutoEditJobOptions& options);

/// Ready-made ignore masks for common HUD layouts.
enum class MaskPreset { None, TopAndBottomBars, Corners };
[[nodiscard]] std::vector<analysis::MaskRect> maskPreset(MaskPreset preset);

}  // namespace tbr::editor
