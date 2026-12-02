// Colour look-up tables in the common ".cube" text format: the one grade
// applied to a whole video so clips from different sessions match.
#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace tbr {

struct CubeLut {
    int size = 0;               ///< Entries per axis (2 to 129).
    std::string title;
    /// size^3 RGB triples. Red varies fastest, then green, then blue, as the
    /// format specifies. Values are display-encoded, nominally 0 to 1.
    std::vector<float> values;

    [[nodiscard]] bool valid() const {
        return size >= 2 && values.size() == static_cast<std::size_t>(size) * size * size * 3;
    }
    /// The colour stored for lattice point (r, g, b).
    [[nodiscard]] const float* at(int r, int g, int b) const {
        return values.data() + (static_cast<std::size_t>(b) * size * size + static_cast<std::size_t>(g) * size + r) * 3;
    }
    /// Looks a colour up with trilinear interpolation, as the GPU does.
    void apply(const float in[3], float out[3]) const;

    /// A table that changes nothing.
    [[nodiscard]] static CubeLut identity(int size);
};

struct CubeLutResult {
    std::optional<CubeLut> lut;
    std::string error;
    [[nodiscard]] bool ok() const { return lut.has_value(); }
};

[[nodiscard]] CubeLutResult parseCubeLut(std::string_view text);
[[nodiscard]] CubeLutResult loadCubeLut(const std::filesystem::path& file);

/// Writes the table in .cube format.
[[nodiscard]] std::string cubeLutToText(const CubeLut& lut);

}  // namespace tbr
