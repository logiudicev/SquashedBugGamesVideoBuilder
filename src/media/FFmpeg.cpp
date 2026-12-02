#include "media/FFmpeg.hpp"

#include "core/Log.hpp"
#include "core/PathText.hpp"

#include <cstdarg>
#include <cstdio>

namespace tbr::media {

static_assert(kTicksPerSecond <= INT32_MAX, "the tick rate must fit FFmpeg's AVRational");

std::string errorText(int code) {
    char buffer[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(code, buffer, sizeof buffer);
    return buffer;
}

std::string urlFor(const std::filesystem::path& file) {
    // Native separators: FFmpeg's Windows file protocol converts UTF-8 itself.
    const std::u8string text = file.u8string();
    return std::string(text.begin(), text.end());
}

namespace {

void logCallback(void* context, int level, const char* format, va_list arguments) {
    if (level > AV_LOG_WARNING) return;
    char line[1024];
    int printPrefix = 1;
    av_log_format_line(context, level, format, arguments, line, sizeof line, &printPrefix);
    std::string text(line);
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
    if (text.empty()) return;
    // An MP3 without a length header: the length is then an estimate, which is
    // harmless here because sound is read and counted sample by sample.
    if (text.find("Estimating duration from bitrate") != std::string::npos) {
        log::debug("ffmpeg: {}", text);
        return;
    }
    if (level <= AV_LOG_ERROR) {
        log::error("ffmpeg: {}", text);
    } else {
        log::warn("ffmpeg: {}", text);
    }
}

}  // namespace

void routeLogging() { av_log_set_callback(logCallback); }

}  // namespace tbr::media
