// Exports run as separate tbr_studio processes, one at a time. The window
// stays responsive, a crash in an export cannot take the editor down, and
// canceling is immediate.
#pragma once

#include "core/OutputPreset.hpp"
#include "core/Project.hpp"

#include <filesystem>
#include <string>
#include <vector>

struct SDL_Process;

namespace tbr {

struct ExportJob {
    enum class State { Waiting, Running, Done, Failed, Canceled };
    std::string label;                 ///< "9:16 Vertical 4K"
    std::string presetId;
    std::string cutId;                 ///< Which cut of the project to render.
    std::filesystem::path output;
    std::filesystem::path snapshot;    ///< Copy of the project as it was when export was pressed.
    bool draft = false;
    bool thumbnails = false;           ///< A set of thumbnails (`output` is a folder) rather than a movie.
    int thumbnailSet = 0;              ///< 0 the best moments, 1 the next best, ...
    long long thumbnailFrame = -1;     ///< 0 or more: from this frame of the cut.
    long long stillFrame = -1;         ///< 0 or more: one frame of the cut as a PNG rather than a movie.
    State state = State::Waiting;
    double progress = 0.0;
    std::string message;               ///< Last warning or the error.
    std::string warning;               ///< What the export said it left out or changed; shown with a finished one.
};

class ExportQueue {
public:
    ExportQueue() = default;
    ~ExportQueue();
    ExportQueue(const ExportQueue&) = delete;
    ExportQueue& operator=(const ExportQueue&) = delete;

    /// Where the program, its assets and the brand profile are.
    void configure(std::filesystem::path root, std::filesystem::path brandFile, std::string backend);

    /// Queues one job per preset. The project is copied now, so later edits do
    /// not affect exports already queued. Returns an error message or empty.
    [[nodiscard]] std::string add(const Project& project, const std::string& cutId,
                                  const std::vector<OutputPreset>& presets, const std::filesystem::path& folder,
                                  bool draft);

    /// Queues a set of thumbnails from a cut, in a new folder inside `folder`
    /// (see makeThumbnails for `set` and `frame`). Returns an error message or empty.
    [[nodiscard]] std::string addThumbnails(const Project& project, const std::string& cutId, const std::filesystem::path& folder,
                                            int set = 0, long long frame = -1);

    /// Queues one frame of a cut as a full-size PNG ("poster frame") in the
    /// given format. Returns an error message or empty.
    [[nodiscard]] std::string addStill(const Project& project, const std::string& cutId, const OutputPreset& preset,
                                       long long frame, const std::filesystem::path& folder);

    /// Call every frame: starts the next job and reads progress.
    void update();
    void cancelAll();
    void clearFinished();

    [[nodiscard]] const std::vector<ExportJob>& jobs() const { return jobs_; }
    [[nodiscard]] bool busy() const;

private:
    void startNext();
    void finish(ExportJob& job, ExportJob::State state, const std::string& message);

    std::filesystem::path root_, brandFile_;
    [[nodiscard]] std::string filePrefix(const Project& project) const;  // with the project's own brand values
    [[nodiscard]] std::vector<std::filesystem::path> promisedFiles() const;  // of exports waiting or running
    std::string backend_ = "auto";
    std::vector<ExportJob> jobs_;
    SDL_Process* process_ = nullptr;
    std::size_t running_ = 0;
    std::string pending_;  ///< Output of the running process not yet split into lines.
    int snapshotCounter_ = 0;
};

/// "<prefix>_<project>_<cut>_<preset>_<fps>fps_v01.mp4": the first version
/// number not already used in `folder`, nor by one of `promised` (the files
/// of exports that are not written yet). The prefix comes from the brand
/// profile (see exportPrefix).
[[nodiscard]] std::filesystem::path exportFileName(const std::filesystem::path& folder, const Project& project,
                                                   const std::string& cutId, const OutputPreset& preset,
                                                   const std::string& prefix,
                                                   const std::vector<std::filesystem::path>& promised = {});

/// What a line printed by an export says it left out or changed ("warning:
/// ..." without the word), or nothing if the line is no warning. Whatever
/// characters the warning holds: a text or a file name may contain a percent sign.
[[nodiscard]] std::string exportWarning(const std::string& line);

/// "<prefix>_<project>_thumbnail_v01.png": the first version number not already used in `folder`.
[[nodiscard]] std::filesystem::path thumbnailFileName(const std::filesystem::path& folder, const Project& project,
                                                      const std::string& prefix);

/// What the names of a project's thumbnail folders start with, and those there are, oldest first.
[[nodiscard]] std::string thumbnailFolderStem(const Project& project, const std::string& prefix);
[[nodiscard]] std::vector<std::filesystem::path> thumbnailFolders(const std::filesystem::path& folder, const std::string& stem);

/// "<prefix>_<project>_thumbnails_v01": a folder name not already used in
/// `folder`, nor by one of `promised`.
[[nodiscard]] std::filesystem::path thumbnailFolderName(const std::filesystem::path& folder, const Project& project, const std::string& prefix,
                                                        const std::vector<std::filesystem::path>& promised = {});

}  // namespace tbr
