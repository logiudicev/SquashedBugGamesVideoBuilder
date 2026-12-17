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

/// A file:// address for a local file or folder, for handing to the system's
/// file manager. Spaces and other characters are escaped.
[[nodiscard]] inline std::string fileUrl(const std::filesystem::path& path) {
    std::string text = pathToUtf8(path);
    for (char& ch : text) {
        if (ch == '\\') ch = '/';
    }
    std::string url = "file://";
    if (text.empty() || text.front() != '/') url += '/';  // "C:/..." on Windows
    static constexpr char kHex[] = "0123456789ABCDEF";
    for (const char ch : text) {
        const auto c = static_cast<unsigned char>(ch);
        const bool plain = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' ||
                           c == '_' || c == '.' || c == '~' || c == '/' || c == ':';
        if (plain) {
            url += ch;
        } else {
            url += '%';
            url += kHex[c >> 4];
            url += kHex[c & 15];
        }
    }
    return url;
}

}  // namespace tbr
