// What happened when the program crashed, kept for afterward.
//
// A crash on someone else's computer is otherwise invisible: the window just
// disappears. With this installed, a crash appends the signal or exception
// and the call stack to the run's log file (and, on Windows, writes a small
// crash dump beside it), and the next start says that the last run ended
// unexpectedly and where its log is.
#pragma once

#include <filesystem>
#include <optional>

namespace tbr {

/// Starts recording crashes into `logFile` (the run's own log). Call once,
/// early. Dumps go in the same folder.
void installCrashLog(const std::filesystem::path& logFile);

/// For the interactive program: notes that a run has started, in `folder`.
/// Returns the log file of the previous run if that one did not end cleanly
/// (it crashed or was killed), else nothing.
[[nodiscard]] std::optional<std::filesystem::path> markRunStarted(const std::filesystem::path& folder, const std::filesystem::path& logFile);

/// The run is ending normally: the next start will not report it.
void markRunEnded();

}  // namespace tbr
