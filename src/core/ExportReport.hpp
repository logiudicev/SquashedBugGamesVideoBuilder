// A small JSON file written beside each exported movie: what was rendered,
// with which settings, and what the sound measured. Enough to answer "which
// version is this, and how was it made?" months later.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace tbr {

struct ExportReport {
    std::string programVersion;
    std::string writtenUtc;      ///< "2026-12-02T21:30:00Z"
    std::string file;            ///< The movie's file name (no folder).
    std::string project, cut;
    std::uint64_t seed = 0;
    std::string preset;          ///< e.g. "9x16-1080p"
    int width = 0, height = 0;
    double framesPerSecond = 0;
    std::int64_t frames = 0;
    double seconds = 0;
    std::string container;       ///< "mp4" or "mov"
    std::string videoEncoder;
    bool draft = false;
    std::string gpu;
    bool hasSound = false;
    double loudnessLufs = 0, truePeakDb = 0;
    std::vector<std::string> warnings;
    struct ChapterTime {
        std::string title;
        double seconds = 0;
    };
    std::vector<ChapterTime> chapters;  ///< Every chapter of the cut, even those too close together for YouTube.
    std::string youtubeChapters;  ///< Chapter lines for YouTube; may be empty.
    std::string description;      ///< Links and chapters, ready to paste; may be empty.
};

[[nodiscard]] std::string exportReportToJson(const ExportReport& report);

/// The current time as "YYYY-MM-DDTHH:MM:SSZ".
[[nodiscard]] std::string utcNow();

}  // namespace tbr
