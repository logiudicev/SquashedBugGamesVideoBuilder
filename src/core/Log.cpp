#include "core/Log.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <mutex>

namespace tbr::log {
namespace {

std::mutex g_mutex;
std::ofstream g_file;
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
    return g_file.is_open();
}

void write(Level level, std::string_view message) {
    if (level < g_minimum.load()) return;
    static const auto start = std::chrono::steady_clock::now();
    const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    const std::string line = std::format("[{:9.3f}] {} {}\n", elapsed, label(level), message);

    const std::lock_guard lock(g_mutex);
    std::fputs(line.c_str(), stderr);
    if (g_file.is_open()) {
        g_file << line;
        g_file.flush();
    }
}

}  // namespace tbr::log
