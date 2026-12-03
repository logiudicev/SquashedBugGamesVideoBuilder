// Paths travel through JSON, logs and the interface as UTF-8 on every platform.
#pragma once

#include <filesystem>
#include <string>

namespace tbr {

[[nodiscard]] inline std::string pathToUtf8(const std::filesystem::path& path) {
    const std::u8string text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

[[nodiscard]] inline std::filesystem::path pathFromUtf8(const std::string& text) {
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

}  // namespace tbr
