#include "core/ExportReport.hpp"

#include <nlohmann/json.hpp>

#include <cmath>
#include <cstdio>
#include <ctime>

namespace tbr {
namespace {
/// Rounds to `perUnit` steps per whole number (10 for one decimal place).
double rounded(double value, double perUnit) { return std::round(value * perUnit) / perUnit; }
}  // namespace

std::string exportReportToJson(const ExportReport& report) {
    nlohmann::ordered_json root;
    root["program"] = "tbr_studio " + report.programVersion;
    root["written_utc"] = report.writtenUtc;
    root["file"] = report.file;
    root["project"] = report.project;
    root["cut"] = report.cut;
    root["seed"] = report.seed;
    root["format"] = {{"preset", report.preset},
                      {"width", report.width},
                      {"height", report.height},
                      {"frames_per_second", rounded(report.framesPerSecond, 1000.0)},
                      {"container", report.container},
                      {"video_encoder", report.videoEncoder},
                      {"draft", report.draft}};
    root["frames"] = report.frames;
    root["seconds"] = rounded(report.seconds, 1000.0);
    root["gpu"] = report.gpu;
    if (report.hasSound) {
        root["sound"] = {{"loudness_lufs", rounded(report.loudnessLufs, 10.0)}, {"true_peak_dbtp", rounded(report.truePeakDb, 10.0)}};
    } else {
        root["sound"] = nullptr;
    }
    root["warnings"] = report.warnings;
    if (!report.chapters.empty()) {
        nlohmann::ordered_json chapters = nlohmann::ordered_json::array();
        for (const ExportReport::ChapterTime& chapter : report.chapters) {
            const auto whole = static_cast<long long>(std::floor(chapter.seconds));
            char clock[32];
            std::snprintf(clock, sizeof clock, "%lld:%02lld", whole / 60, whole % 60);
            chapters.push_back({{"title", chapter.title}, {"seconds", rounded(chapter.seconds, 1000.0)}, {"time", clock}});
        }
        root["chapters"] = std::move(chapters);
    }
    if (!report.youtubeChapters.empty()) root["youtube_chapters"] = report.youtubeChapters;
    if (!report.description.empty()) root["description"] = report.description;
    return root.dump(2) + "\n";
}

std::string utcNow() {
    const std::time_t now = std::time(nullptr);
    std::tm parts{};
#ifdef _WIN32
    gmtime_s(&parts, &now);
#else
    gmtime_r(&now, &parts);
#endif
    char text[32];
    std::strftime(text, sizeof text, "%Y-%m-%dT%H:%M:%SZ", &parts);
    return text;
}

}  // namespace tbr
