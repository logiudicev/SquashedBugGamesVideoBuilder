#include "core/CubeLut.hpp"

#include "core/PathText.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace tbr {
namespace {

std::string_view trim(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t' || text.front() == '\r')) text.remove_prefix(1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r')) text.remove_suffix(1);
    return text;
}

/// Reads up to three numbers from a line. Returns how many were read, or -1
/// if something on the line is not a number.
int readNumbers(std::string_view line, double out[3]) {
    int count = 0;
    while (true) {
        line = trim(line);
        if (line.empty()) return count;
        if (count == 3) return -1;
        std::size_t end = line.find_first_of(" \t");
        if (end == std::string_view::npos) end = line.size();
        // std::from_chars for floating point is missing on some standard
        // libraries; strtod with a bounded copy is portable.
        const std::string token(line.substr(0, end));
        char* stop = nullptr;
        const double value = std::strtod(token.c_str(), &stop);
        if (stop != token.c_str() + token.size() || !std::isfinite(value)) return -1;
        out[count++] = value;
        line.remove_prefix(end);
    }
}

}  // namespace

CubeLut CubeLut::identity(int size) {
    CubeLut lut;
    lut.size = size;
    lut.values.reserve(static_cast<std::size_t>(size) * size * size * 3);
    for (int b = 0; b < size; ++b) {
        for (int g = 0; g < size; ++g) {
            for (int r = 0; r < size; ++r) {
                lut.values.push_back(static_cast<float>(r) / static_cast<float>(size - 1));
                lut.values.push_back(static_cast<float>(g) / static_cast<float>(size - 1));
                lut.values.push_back(static_cast<float>(b) / static_cast<float>(size - 1));
            }
        }
    }
    return lut;
}

void CubeLut::apply(const float in[3], float out[3]) const {
    float position[3];
    int low[3], high[3];
    float fraction[3];
    for (int i = 0; i < 3; ++i) {
        position[i] = std::clamp(in[i], 0.0f, 1.0f) * static_cast<float>(size - 1);
        low[i] = std::min(static_cast<int>(position[i]), size - 2);
        high[i] = low[i] + 1;
        fraction[i] = position[i] - static_cast<float>(low[i]);
    }
    for (int c = 0; c < 3; ++c) {
        const auto lerp = [](float a, float b, float t) { return a + (b - a) * t; };
        const float c00 = lerp(at(low[0], low[1], low[2])[c], at(high[0], low[1], low[2])[c], fraction[0]);
        const float c10 = lerp(at(low[0], high[1], low[2])[c], at(high[0], high[1], low[2])[c], fraction[0]);
        const float c01 = lerp(at(low[0], low[1], high[2])[c], at(high[0], low[1], high[2])[c], fraction[0]);
        const float c11 = lerp(at(low[0], high[1], high[2])[c], at(high[0], high[1], high[2])[c], fraction[0]);
        out[c] = lerp(lerp(c00, c10, fraction[1]), lerp(c01, c11, fraction[1]), fraction[2]);
    }
}

namespace {

/// `lut` read as a table over the range `low` to `high`, made into one over 0 to 1.
CubeLut overUnitRange(const CubeLut& lut, const double low[3], const double high[3]) {
    CubeLut out = CubeLut::identity(std::max(lut.size, 33));
    out.title = lut.title;
    for (std::size_t i = 0; i + 2 < out.values.size(); i += 3) {
        float in[3];
        for (std::size_t c = 0; c < 3; ++c) in[c] = static_cast<float>((static_cast<double>(out.values[i + c]) - low[c]) / (high[c] - low[c]));
        lut.apply(in, &out.values[i]);
    }
    return out;
}

/// A table with one curve for each channel, made into a 3D one.
CubeLut fromCurves(const std::vector<float>& rows) {
    CubeLut out = CubeLut::identity(33);
    const std::size_t count = rows.size() / 3;
    for (std::size_t i = 0; i < out.values.size(); ++i) {
        const float position = out.values[i] * static_cast<float>(count - 1);
        const std::size_t low = std::min(static_cast<std::size_t>(position), count - 2);
        const float part = position - static_cast<float>(low);
        const std::size_t channel = i % 3;
        out.values[i] = rows[low * 3 + channel] * (1.0f - part) + rows[(low + 1) * 3 + channel] * part;
    }
    return out;
}

}  // namespace

CubeLutResult parseCubeLut(std::string_view text) {
    CubeLutResult result;
    CubeLut lut;
    bool curves = false;
    double low[3] = {0.0, 0.0, 0.0}, high[3] = {1.0, 1.0, 1.0};
    std::size_t expected = 0;
    int lineNumber = 0;
    const auto fail = [&](const std::string& what) {
        result.error = "line " + std::to_string(lineNumber) + ": " + what;
        return result;
    };
    if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);  // some editors mark a file as UTF-8
    while (!text.empty()) {
        // Lines end in LF, CR LF, or (old Mac files) CR alone.
        const std::size_t end = std::min(text.find_first_of("\r\n"), text.size());
        std::string_view line = trim(text.substr(0, end));
        const bool pair = end + 1 < text.size() && text[end] == '\r' && text[end + 1] == '\n';
        text.remove_prefix(std::min(end + (pair ? 2 : 1), text.size()));
        ++lineNumber;
        if (line.empty() || line.front() == '#') continue;

        if (line.starts_with("TITLE")) {
            line = trim(line.substr(5));
            if (line.size() >= 2 && line.front() == '"' && line.back() == '"') line = line.substr(1, line.size() - 2);
            lut.title = std::string(line);
        } else if (line.starts_with("LUT_3D_SIZE") || line.starts_with("LUT_1D_SIZE")) {
            const std::string name(line.substr(0, 11));
            double value[3];
            if (readNumbers(line.substr(11), value) != 1 || value[0] != std::floor(value[0])) return fail(name + " needs one whole number");
            if (lut.size != 0) return fail(name == "LUT_3D_SIZE" && !curves ? "LUT_3D_SIZE appears twice" : "one table to a file is supported");
            curves = name == "LUT_1D_SIZE";
            const int most = curves ? 65536 : 129;
            if (value[0] < 2 || value[0] > most) return fail(name + " must be between 2 and " + std::to_string(most));
            lut.size = static_cast<int>(value[0]);
            expected = static_cast<std::size_t>(lut.size) * 3;
            if (!curves) expected *= static_cast<std::size_t>(lut.size) * lut.size;
            lut.values.reserve(expected);
        } else if (line.starts_with("DOMAIN_MIN") || line.starts_with("DOMAIN_MAX")) {
            if (readNumbers(line.substr(10), line.starts_with("DOMAIN_MIN") ? low : high) != 3) {
                return fail("DOMAIN_MIN and DOMAIN_MAX need three numbers");
            }
        } else if (line.starts_with("LUT_3D_INPUT_RANGE") || line.starts_with("LUT_1D_INPUT_RANGE")) {
            double value[3];
            if (readNumbers(line.substr(18), value) != 2) return fail("an input range needs two numbers");
            for (int c = 0; c < 3; ++c) low[c] = value[0], high[c] = value[1];
        } else if ((line.front() >= 'A' && line.front() <= 'Z') || (line.front() >= 'a' && line.front() <= 'z')) {
            // Programs add notes of their own ahead of the colors; they change nothing.
            if (!lut.values.empty()) return fail("expected three numbers");
        } else {
            double value[3];
            if (readNumbers(line, value) != 3) return fail("expected three numbers");
            if (lut.size == 0) return fail("color values appear before LUT_3D_SIZE");
            if (lut.values.size() >= expected) return fail(std::string("more color values than ") + (curves ? "LUT_1D_SIZE" : "LUT_3D_SIZE") + " allows");
            for (const double v : value) lut.values.push_back(static_cast<float>(v));
        }
    }
    if (lut.size == 0) {
        result.error = "LUT_3D_SIZE is missing";
        return result;
    }
    if (lut.values.size() != expected) {
        result.error = "expected " + std::to_string(expected / 3) + " color rows for size " + std::to_string(lut.size) +
                       ", found " + std::to_string(lut.values.size() / 3);
        return result;
    }
    if (curves) {
        std::string title = std::move(lut.title);
        lut = fromCurves(lut.values);
        lut.title = std::move(title);
    }
    bool unit = true;
    for (int c = 0; c < 3; ++c) {
        if (!(high[c] > low[c])) {
            result.error = "the range of the table is empty";
            return result;
        }
        unit = unit && low[c] == 0.0 && high[c] == 1.0;
    }
    result.lut = unit ? std::move(lut) : overUnitRange(lut, low, high);
    return result;
}

CubeLutResult loadCubeLut(const std::filesystem::path& file) {
    std::ifstream stream(file, std::ios::binary);
    if (!stream) {
        CubeLutResult result;
        result.error = "cannot open " + pathToUtf8(file);
        return result;
    }
    std::ostringstream text;
    text << stream.rdbuf();
    CubeLutResult result = parseCubeLut(text.str());
    if (!result.ok()) result.error = pathToUtf8(file) + ": " + result.error;
    return result;
}

std::string cubeLutToText(const CubeLut& lut) {
    std::string text;
    if (!lut.title.empty()) text += "TITLE \"" + lut.title + "\"\n";
    text += "LUT_3D_SIZE " + std::to_string(lut.size) + "\n";
    char line[64];
    for (std::size_t i = 0; i + 2 < lut.values.size(); i += 3) {
        std::snprintf(line, sizeof line, "%.6f %.6f %.6f\n", static_cast<double>(lut.values[i]),
                      static_cast<double>(lut.values[i + 1]), static_cast<double>(lut.values[i + 2]));
        text += line;
    }
    return text;
}

}  // namespace tbr
