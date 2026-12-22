// What the timeline draws for sounds: the waveform peaks, the beats, and which
// song plays at each moment of the joined music.

#include "editor/MusicPlan.hpp"
#include "editor/SoundPicture.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <vector>

using namespace tbr;
using namespace tbr::editor;
namespace fs = std::filesystem;

namespace {

/// Writes 48 kHz stereo 16-bit PCM.
void writeWav(const fs::path& file, const std::vector<float>& mono) {
    std::ofstream out(file, std::ios::binary);
    const auto put32 = [&](std::uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
    const auto put16 = [&](std::uint16_t v) { out.write(reinterpret_cast<const char*>(&v), 2); };
    const auto bytes = static_cast<std::uint32_t>(mono.size() * 4);
    out.write("RIFF", 4);
    put32(36 + bytes);
    out.write("WAVEfmt ", 8);
    put32(16);
    put16(1);
    put16(2);
    put32(48000);
    put32(48000 * 4);
    put16(4);
    put16(16);
    out.write("data", 4);
    put32(bytes);
    for (const float sample : mono) {
        const auto value = static_cast<std::int16_t>(std::lround(sample * 32767.0f));
        put16(static_cast<std::uint16_t>(value));
        put16(static_cast<std::uint16_t>(value));
    }
}

}  // namespace

TEST_CASE("the waveform holds the loudest sample of each hundredth of a second", "[sound-picture]") {
    std::vector<float> mono(48000, 0.0f);
    mono[100] = -0.8f;       // in the first bin
    mono[480 * 3 + 7] = 0.4f;  // in the fourth
    const std::vector<float> peaks = peakEnvelope(mono);
    REQUIRE(peaks.size() == 100);
    CHECK(peaks[0] == Catch::Approx(0.8f));
    CHECK(peaks[1] == 0.0f);
    CHECK(peaks[3] == Catch::Approx(0.4f));

    SoundPicture picture;
    picture.peaks = peaks;
    CHECK(picture.peakBetween(0.0, 0.05) == Catch::Approx(0.8f));
    CHECK(picture.peakBetween(0.02, 0.05) == Catch::Approx(0.4f));
    CHECK(picture.peakBetween(0.5, 0.6) == 0.0f);
    CHECK(picture.peakBetween(2.0, 3.0) == 0.0f);  // past the end
}

TEST_CASE("a sound file is read into a waveform and, for music, its beats", "[sound-picture]") {
    const fs::path dir = fs::temp_directory_path() / ("tbr_picture_test_" + std::to_string(std::rand()));
    fs::create_directories(dir);
    // One second of silence, then clicks at 120 BPM for twelve seconds.
    std::vector<float> mono(48000 * 13, 0.0f);
    for (int beat = 0; beat < 24; ++beat) {
        const auto at = static_cast<std::size_t>(48000 + beat * 24000);
        for (std::size_t i = 0; i < 2400; ++i) {
            mono[at + i] = 0.6f * std::exp(-static_cast<float>(i) / 400.0f) * static_cast<float>(std::sin(2.0 * std::numbers::pi * 880.0 * static_cast<double>(i) / 48000.0));
        }
    }
    writeWav(dir / "clicks.wav", mono);

    const SoundPicture plain = readSoundPicture(dir / "clicks.wav", {});
    INFO(plain.error);
    REQUIRE(plain.error.empty());
    CHECK(plain.seconds == Catch::Approx(13.0).margin(0.01));
    CHECK(plain.peakBetween(0.0, 0.95) < 0.01f);      // the silence
    CHECK(plain.peakBetween(1.0, 1.05) > 0.4f);       // the first click
    CHECK(plain.beats.beats.empty());                 // not asked for

    SoundPictureOptions withBeats;
    withBeats.beats = true;
    const SoundPicture music = readSoundPicture(dir / "clicks.wav", withBeats);
    REQUIRE(music.error.empty());
    CHECK(music.beats.bpm == Catch::Approx(120.0).margin(2.0));
    CHECK(music.beats.beats.size() >= 20);

    std::atomic<bool> stop{true};
    SoundPictureOptions cancelled;
    cancelled.cancel = &stop;
    CHECK(readSoundPicture(dir / "clicks.wav", cancelled).peaks.empty());

    CHECK_FALSE(readSoundPicture(dir / "missing.wav", {}).error.empty());
    fs::remove_all(dir);
}

TEST_CASE("the song playing at each moment of the joined music", "[sound-picture][music-plan]") {
    // No plan: the first song as it is.
    CHECK(songAt({}, Time::fromSeconds(42)).track == 0);
    CHECK(songAt({}, Time::fromSeconds(42)).at == Time::fromSeconds(42));

    // Song 0 from 10 s for 30 s, then song 1 from 2 s; the last piece plays on.
    const std::vector<MusicPiece> plan = {{0, Time::fromSeconds(10), Time{}, Time::fromSeconds(30)},
                                          {1, Time::fromSeconds(2), Time::fromSeconds(30), Time::fromSeconds(20)}};
    CHECK(songAt(plan, Time::fromSeconds(5)).track == 0);
    CHECK(songAt(plan, Time::fromSeconds(5)).at == Time::fromSeconds(15));
    CHECK(songAt(plan, Time::fromSeconds(30)).track == 1);
    CHECK(songAt(plan, Time::fromSeconds(30)).at == Time::fromSeconds(2));
    CHECK(songAt(plan, Time::fromSeconds(70)).track == 1);
    CHECK(songAt(plan, Time::fromSeconds(70)).at == Time::fromSeconds(42));
}

#include "editor/AutoEditJob.hpp"

TEST_CASE("the sharpest rise in a sound is the hit, to the hundredth of a second", "[impact]") {
    using tbr::editor::sharpestRise;
    // 0.4 s of quiet rumble with a loud crack starting at 0.23 s.
    std::vector<float> sound(19200);
    for (std::size_t i = 0; i < sound.size(); ++i) {
        const double t = static_cast<double>(i) / 48000.0;
        sound[i] = static_cast<float>(0.03 * std::sin(t * 2.0 * std::numbers::pi * 90.0));
        if (t >= 0.23) sound[i] += static_cast<float>(0.8 * std::exp(-(t - 0.23) * 30.0) * std::sin(t * 2.0 * std::numbers::pi * 1700.0));
    }
    const std::optional<std::size_t> rise = sharpestRise(sound);
    REQUIRE(rise.has_value());
    CHECK(static_cast<double>(*rise) / 48000.0 == Catch::Approx(0.23).margin(0.011));

    // Nothing stands out in a steady tone or in silence, so no hit is claimed.
    std::vector<float> tone(19200);
    for (std::size_t i = 0; i < tone.size(); ++i) tone[i] = static_cast<float>(0.5 * std::sin(static_cast<double>(i) * 0.05));
    CHECK_FALSE(sharpestRise(tone).has_value());
    CHECK_FALSE(sharpestRise(std::vector<float>(19200, 0.0f)).has_value());
    CHECK_FALSE(sharpestRise(std::vector<float>(100, 0.5f)).has_value());  // too short to judge
}
