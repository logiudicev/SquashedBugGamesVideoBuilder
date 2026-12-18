#include "core/SafeFile.hpp"

#include "core/PathText.hpp"

#include <chrono>
#include <fstream>
#include <system_error>
#include <thread>

namespace tbr {

namespace fs = std::filesystem;

std::optional<std::string> replaceFileWith(const fs::path& temp, const fs::path& target) {
    std::error_code ec;
    // Up to about half a second: long enough for a scanner to let go, short
    // enough that the interface never seems to hang.
    for (int attempt = 0; attempt < 25; ++attempt) {
        ec.clear();
        fs::rename(temp, target, ec);
        if (!ec) return std::nullopt;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    std::error_code ignored;
    fs::remove(temp, ignored);
    return "cannot replace " + pathToUtf8(target) + ": " + ec.message();
}

std::optional<std::string> replaceFileContents(const fs::path& file, std::string_view content) {
    try {
        fs::path temp = file;
        temp += ".tmp";
        {
            std::ofstream stream(temp, std::ios::binary | std::ios::trunc);
            if (!stream) return "cannot write " + pathToUtf8(temp);
            stream.write(content.data(), static_cast<std::streamsize>(content.size()));
            if (!stream.flush()) {
                stream.close();
                std::error_code ignored;
                fs::remove(temp, ignored);
                return "cannot write " + pathToUtf8(temp) + " (is the disk full?)";
            }
        }
        return replaceFileWith(temp, file);
    } catch (const std::exception& e) {
        return "cannot save " + pathToUtf8(file) + ": " + e.what();
    }
}

}  // namespace tbr
