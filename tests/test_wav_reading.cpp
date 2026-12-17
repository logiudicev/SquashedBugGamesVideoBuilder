// WAV files in every common layout must read back as clean, continuous sound:
// no clicks, no gaps, no repeats, at any sample rate or sample size, whether
// read straight through or in the small pieces the preview asks for.

#include "media/AudioReader.hpp"
#include "media/MediaInfo.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <random>
#include <string>
#include <vector>

extern "C" {
#include <libavutil/log.h>
}

using namespace tbr;
using namespace tbr::media;
namespace fs = std::filesystem;

namespace {

enum class Sample { Int16, Int24, Int32, Float32 };

void put16(std::ofstream& out, std::uint16_t v) { out.put(static_cast<char>(v & 0xFF)).put(static_cast<char>(v >> 8)); }
void put32(std::ofstream& out, std::uint32_t v) {
    put16(out, static_cast<std::uint16_t>(v & 0xFFFF));
    put16(out, static_cast<std::uint16_t>(v >> 16));
}

/// A sine of `hz` at amplitude 0.5 for `seconds`, the same on every channel.
void writeWav(const fs::path& file, int rate, int channels, Sample kind, bool extensible, double seconds, double hz) {
    const int bytes = kind == Sample::Int16 ? 2 : kind == Sample::Int24 ? 3 : 4;
    const auto frames = static_cast<std::uint32_t>(seconds * rate);
    const std::uint32_t dataSize = frames * static_cast<std::uint32_t>(channels * bytes);
    const std::uint32_t fmtSize = extensible ? 40 : 16;
    std::ofstream out(file, std::ios::binary);
    out.write("RIFF", 4);
    put32(out, 4 + 8 + fmtSize + 8 + dataSize);
    out.write("WAVEfmt ", 8);
    put32(out, fmtSize);
    const std::uint16_t format = kind == Sample::Float32 ? 3 : 1;
    put16(out, extensible ? 0xFFFE : format);
    put16(out, static_cast<std::uint16_t>(channels));
    put32(out, static_cast<std::uint32_t>(rate));
    put32(out, static_cast<std::uint32_t>(rate * channels * bytes));
    put16(out, static_cast<std::uint16_t>(channels * bytes));
    put16(out, static_cast<std::uint16_t>(bytes * 8));
    if (extensible) {
        put16(out, 22);
        put16(out, static_cast<std::uint16_t>(bytes * 8));
        put32(out, channels == 1 ? 0x4 : 0x3);
        // The format's GUID: {0000000x-0000-0010-8000-00aa00389b71}.
        put16(out, format);
        put16(out, 0);
        put16(out, 0);
        put16(out, 0x10);
        const unsigned char tail[8] = {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71};
        out.write(reinterpret_cast<const char*>(tail), 8);
    }
    out.write("data", 4);
    put32(out, dataSize);
    for (std::uint32_t i = 0; i < frames; ++i) {
        const double v = 0.5 * std::sin(2.0 * std::numbers::pi * hz * i / rate);
        for (int c = 0; c < channels; ++c) {
            switch (kind) {
                case Sample::Int16: put16(out, static_cast<std::uint16_t>(static_cast<std::int16_t>(std::lround(v * 32767)))); break;
                case Sample::Int24: {
                    const auto s = static_cast<std::int32_t>(std::lround(v * 8388607));
                    out.put(static_cast<char>(s & 0xFF)).put(static_cast<char>((s >> 8) & 0xFF)).put(static_cast<char>((s >> 16) & 0xFF));
                    break;
                }
                case Sample::Int32: put32(out, static_cast<std::uint32_t>(static_cast<std::int32_t>(std::llround(v * 2147483647.0)))); break;
                case Sample::Float32: {
                    const auto f = static_cast<float>(v);
                    std::uint32_t raw;
                    std::memcpy(&raw, &f, 4);
                    put32(out, raw);
                    break;
                }
            }
        }
    }
}

/// The largest jump in the second difference: a sine at 440 Hz stays far
/// below 0.01 at amplitude 0.5, while any click, gap or repeat is many times
/// that. The first few samples are left out: the resampler's filter starts
/// from silence there.
float worstJump(const std::vector<float>& stereo) {
    float worst = 0.0f;
    for (std::size_t i = 64; i < stereo.size(); i += 2) {
        const float d2 = stereo[i] - 2.0f * stereo[i - 2] + stereo[i - 4];
        worst = std::max(worst, std::abs(d2));
    }
    return worst;
}

}  // namespace

TEST_CASE("WAV files of every common layout read back without clicks", "[media][wav]") {
    av_log_set_level(AV_LOG_FATAL);
    const fs::path dir = fs::temp_directory_path() / ("tbr_wav_test_" + std::to_string(std::random_device{}()));
    fs::create_directories(dir);
    struct Layout {
        int rate, channels;
        Sample kind;
        bool extensible;
    };
    const Layout layouts[] = {
        {48000, 2, Sample::Int16, false},   {44100, 2, Sample::Int16, false},  {44100, 2, Sample::Int24, false},
        {48000, 2, Sample::Int24, false},   {96000, 2, Sample::Int24, false},  {44100, 2, Sample::Float32, false},
        {48000, 2, Sample::Float32, false}, {44100, 1, Sample::Int16, false},  {22050, 2, Sample::Int16, false},
        {44100, 2, Sample::Int32, false},   {44100, 2, Sample::Int24, true},   {48000, 2, Sample::Float32, true},
        {88200, 2, Sample::Int24, true},    {32000, 2, Sample::Int16, false},
    };
    constexpr double kSeconds = 6.0;
    for (const Layout& layout : layouts) {
        const std::string name = std::to_string(layout.rate) + "_" + std::to_string(layout.channels) + "ch_" +
                                 std::to_string(static_cast<int>(layout.kind)) + (layout.extensible ? "_ext" : "");
        INFO("layout " << name);
        const fs::path file = dir / (name + ".wav");
        writeWav(file, layout.rate, layout.channels, layout.kind, layout.extensible, kSeconds, 440.0);
        const ProbeResult probed = probe(file);
        INFO(probed.error);
        REQUIRE(probed.ok());

        // Straight through in the preview's pieces (one 60 fps frame each), and
        // again after seeking into the middle, as playing from the playhead does.
        for (const std::int64_t start : {std::int64_t{0}, std::int64_t{48000 * 2 + 123}}) {
            INFO("from sample " << start);
            std::string error;
            auto reader = AudioReader::open(*probed.info, error);
            INFO(error);
            REQUIRE(reader);
            if (start > 0) REQUIRE(reader->seek(start));
            std::vector<float> all, piece(800 * 2);
            for (;;) {
                const std::size_t got = reader->read(piece.data(), 800);
                all.insert(all.end(), piece.begin(), piece.begin() + static_cast<std::ptrdiff_t>(got * 2));
                if (got < 800) break;
            }
            CHECK(reader->error().empty());
            const auto expected = static_cast<std::int64_t>(kSeconds * 48000) - start;
            CHECK(std::abs(static_cast<std::int64_t>(all.size() / 2) - expected) <= 64);
            // Leave out the very end, where the sound stops.
            if (all.size() > 2000) all.resize(all.size() - 2000);
            CHECK(worstJump(all) < 0.01f);
            // Loud enough, and not doubled or halved by a channel mix-up.
            float peak = 0.0f;
            for (float v : all) peak = std::max(peak, std::abs(v));
            CHECK(peak > 0.4f);
            CHECK(peak < 0.6f);
        }
    }
    std::error_code ignored;
    fs::remove_all(dir, ignored);
}
