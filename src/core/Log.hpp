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
