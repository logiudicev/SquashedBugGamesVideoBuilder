#include "core/Log.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <mutex>
#include <system_error>
#include <vector>

namespace tbr::log {
namespace {

std::mutex g_mutex;
std::ofstream g_file;
std::filesystem::path g_path;
std::atomic<Level> g_minimum{Level::Info};

const char* label(Level level) {
    switch (level) {
        case Level::Debug: return "debug";
        case Level::Info: return "info ";
        case Level::Warning: return "WARN ";
        case Level::Error: return "ERROR";
    }
    return "?";
}

}  // namespace

void setMinimumLevel(Level level) { g_minimum.store(level); }

bool openFile(const std::filesystem::path& file) {
    const std::lock_guard lock(g_mutex);
    g_file.close();
    g_file.clear();
    g_file.open(file, std::ios::binary | std::ios::app);
    g_path = g_file.is_open() ? file : std::filesystem::path{};
    return g_file.is_open();
}

std::filesystem::path currentFile() {
    const std::lock_guard lock(g_mutex);
    return g_path;
}

std::filesystem::path openSessionFile(const std::filesystem::path& folder, std::string_view kind, int keep) {
    namespace fs = std::filesystem;
    // Close the file in use first: Windows will not delete an open file, and
    // it may be one of the old ones cleared away below.
    {
        const std::lock_guard lock(g_mutex);
        g_file.close();
        g_path.clear();
    }
    std::error_code ec;
    fs::create_directories(folder, ec);
    if (!fs::is_directory(folder, ec)) return {};

    // Old logs first, so a folder that is full of them still gets this one.
    std::vector<std::pair<fs::file_time_type, fs::path>> logs;
    // increment(ec), not ++: a file removed during the walk must not throw.
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        const fs::directory_entry& entry = *it;
        std::error_code entryError;
        if (entry.path().extension() != ".log" || !entry.is_regular_file(entryError)) continue;
        logs.emplace_back(entry.last_write_time(entryError), entry.path());
    }
    std::sort(logs.begin(), logs.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (std::size_t i = static_cast<std::size_t>(std::max(keep - 1, 0)); i < logs.size(); ++i) fs::remove(logs[i].second, ec);

    const auto now = std::chrono::system_clock::now();
    const std::time_t seconds = std::chrono::system_clock::to_time_t(now);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &seconds);
#else
    localtime_r(&seconds, &local);
#endif
    const auto millis = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000;
    char stamp[32];
    std::strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &local);
    // Exports run one after another, possibly within the same millisecond
    // range; a number on the end keeps every run's file apart.
    for (int attempt = 0; attempt < 100; ++attempt) {
        std::string name = std::format("{}-{}-{:03}", kind, stamp, millis);
        if (attempt > 0) name += std::format("-{}", attempt);
        const fs::path file = folder / (name + ".log");
        if (fs::exists(file, ec)) continue;
        return openFile(file) ? file : fs::path{};
    }
    return {};
}

namespace {

std::string formatLine(Level level, std::string_view message) {
    static const auto start = std::chrono::steady_clock::now();
    const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    return std::format("[{:9.3f}] {} {}\n", elapsed, label(level), message);
}

}  // namespace

void toFile(Level level, std::string_view message) {
    if (level < g_minimum.load()) return;
    const std::string line = formatLine(level, message);
    const std::lock_guard lock(g_mutex);
    if (g_file.is_open()) {
        g_file << line;
        g_file.flush();
    }
}

void write(Level level, std::string_view message) {
    if (level < g_minimum.load()) return;
    const std::string line = formatLine(level, message);

    const std::lock_guard lock(g_mutex);
    std::fputs(line.c_str(), stderr);
    if (g_file.is_open()) {
        g_file << line;
        g_file.flush();
    }
}

}  // namespace tbr::log
