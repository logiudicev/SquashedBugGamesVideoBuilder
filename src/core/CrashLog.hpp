// What happened when the program crashed, kept for afterward.
//
// A crash on someone else's computer is otherwise invisible: the window just
// disappears. With this installed, a crash appends the signal or exception
// and the call stack to the run's log file (and, on Windows, writes a small
// crash dump beside it), and the next start says that the last run ended
// unexpectedly and where its log is.
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

namespace tbr {

/// Starts recording crashes into `logFile` (the run's own log). Call once,
/// early. Dumps go in the same folder.
void installCrashLog(const std::filesystem::path& logFile);

/// One running window's mark: a small file that the window holds (with a file
/// lock) for as long as it lives. The system lets go of it when the process
/// ends, however it ends, so a mark that is there but not held is of a run
/// that crashed or was killed. markRunStarted() and markRunEnded() use one.
class RunMark {
public:
    RunMark() = default;
    ~RunMark();
    RunMark(const RunMark&) = delete;
    RunMark& operator=(const RunMark&) = delete;
    /// Writes `text` into `file` and holds it. False if the file cannot be made.
    bool hold(const std::filesystem::path& file, const std::string& text);
    /// Lets go without removing the file: what a crash does.
    void abandon();
    /// Removes the file and lets go: the run ended cleanly.
    void end();
    /// Whether a live run holds `file`.
    [[nodiscard]] static bool heldByARun(const std::filesystem::path& file);

private:
    std::filesystem::path file_;
    std::intptr_t held_ = -1;  // the open file (a handle on Windows, a descriptor elsewhere); -1 when none
};

/// For the interactive program: notes that a run has started, in `folder`.
/// Returns the log file of the latest run that did not end cleanly (it
/// crashed or was killed), else nothing. Other windows that are still open
/// are not taken for one, and a crash of one is reported whatever the others did since.
[[nodiscard]] std::optional<std::filesystem::path> markRunStarted(const std::filesystem::path& folder, const std::filesystem::path& logFile);

/// The run is ending normally: the next start will not report it.
void markRunEnded();

}  // namespace tbr
