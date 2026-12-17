// Minimal thread-safe logging to stderr and, optionally, a session log file.
#pragma once

#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <utility>

namespace tbr::log {

enum class Level { Debug, Info, Warning, Error };

/// Messages below this level are dropped. Default: Info.
void setMinimumLevel(Level level);

/// Also append every message to `file`. Returns false if it cannot be opened.
bool openFile(const std::filesystem::path& file);

/// Starts this run's own log file in `folder`, named for the run and the
/// moment it started ("render-20261217-013005-123.log"), and deletes all but
/// the newest `keep` log files there. Returns the file, or an empty path if
/// it could not be made (the program carries on without one).
std::filesystem::path openSessionFile(const std::filesystem::path& folder, std::string_view kind, int keep = 30);

/// The file messages are being appended to, or an empty path.
[[nodiscard]] std::filesystem::path currentFile();

/// Appends one line to the log file only, not to the screen: for detail that
/// would clutter the terminal, or text already printed there in another form.
void toFile(Level level, std::string_view message);

/// Writes one line: time, level, message. Safe to call from any thread.
void write(Level level, std::string_view message);

template <typename... Args>
void debug(std::format_string<Args...> format, Args&&... args) {
    write(Level::Debug, std::format(format, std::forward<Args>(args)...));
}
template <typename... Args>
void info(std::format_string<Args...> format, Args&&... args) {
    write(Level::Info, std::format(format, std::forward<Args>(args)...));
}
template <typename... Args>
void warn(std::format_string<Args...> format, Args&&... args) {
    write(Level::Warning, std::format(format, std::forward<Args>(args)...));
}
template <typename... Args>
void error(std::format_string<Args...> format, Args&&... args) {
    write(Level::Error, std::format(format, std::forward<Args>(args)...));
}

}  // namespace tbr::log
