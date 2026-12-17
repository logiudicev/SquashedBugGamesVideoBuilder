// Timing of the letter-by-letter text arrival, kept apart from drawing so it
// can be tested without a GPU.
#pragma once

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace tbr {

/// Each letter takes kLetterSeconds to rise into place; the next one starts
/// a little later. Long lines start their letters closer together, so the
/// whole arrival never takes much more than a second.
inline constexpr double kLetterSeconds = 0.30;
inline constexpr double kLetterGapSeconds = 0.045;
inline constexpr double kLettersSpreadLimit = 0.75;

/// Seconds between one letter starting and the next.
[[nodiscard]] inline double letterGap(std::size_t count) {
    if (count < 2) return 0.0;
    return std::min(kLetterGapSeconds, kLettersSpreadLimit / static_cast<double>(count - 1));
}

/// Seconds from the first letter starting to the last one settling.
[[nodiscard]] inline double lettersLength(std::size_t count) {
    if (count == 0) return 0.0;
    return letterGap(count) * static_cast<double>(count - 1) + kLetterSeconds;
}

/// How far letter `index` of `count` has arrived, from 0 (not yet) to 1 (in
/// place), `seconds` after the text appeared.
[[nodiscard]] inline double letterProgress(std::size_t index, std::size_t count, double seconds) {
    if (count == 0) return 1.0;
    const double start = letterGap(count) * static_cast<double>(index);
    return std::clamp((seconds - start) / kLetterSeconds, 0.0, 1.0);
}

/// The text's characters as UTF-8 pieces, one per code point, in order.
/// Line breaks are kept as "\n" pieces so a caller can follow the lines.
[[nodiscard]] inline std::vector<std::string_view> splitLetters(std::string_view text) {
    std::vector<std::string_view> letters;
    for (std::size_t i = 0; i < text.size();) {
        const auto lead = static_cast<unsigned char>(text[i]);
        std::size_t length = lead < 0x80 ? 1 : (lead >> 5) == 0x6 ? 2 : (lead >> 4) == 0xE ? 3 : (lead >> 3) == 0x1E ? 4 : 1;
        // Continuation bytes that belong to the code point, no further.
        std::size_t end = i + 1;
        while (end < text.size() && end < i + length && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) ++end;
        letters.push_back(text.substr(i, end - i));
        i = end;
    }
    return letters;
}

}  // namespace tbr
