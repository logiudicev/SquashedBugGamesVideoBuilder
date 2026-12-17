// The preview's sound: mixed on its own thread, from a renderer that never
// touches the GPU, ahead of the sound card, and never clipped.

#include "audio/AudioOutput.hpp"
#include "media/TestPattern.hpp"
#include "render/PreviewSound.hpp"
#include "render/ProjectRenderer.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <thread>
#include <vector>

using namespace tbr;
namespace fs = std::filesystem;

namespace {

/// A loud song (a 220 Hz tone at nearly full scale) over two clips of test
/// pattern footage with sound of its own: the music, the game sound and the
/// cut between them all reach the mix.
struct SoundFixture {
    fs::path dir;
    Project project;
    BrandConfig brand;

    SoundFixture() : dir(fs::temp_directory_path() / ("tbr_preview_sound_" + std::to_string(std::rand()))) {
        fs::create_directories(dir);
        media::MovieSettings source;
        source.width = 320;
        source.height = 180;
        source.speed = media::EncodeSpeed::Draft;
        source.quality = 12;
        REQUIRE(media::writeTestPattern(dir / "bars.mp4", source, 3).empty());
        brand.displayFont = fs::path(TBR_SOURCE_DIR) / "assets" / "fonts" / "Anton" / "Anton-Regular.ttf";
        brand.bodyFont = fs::path(TBR_SOURCE_DIR) / "assets" / "fonts" / "Montserrat" / "Montserrat-Black.ttf";

        const fs::path song = dir / "song.wav";
        {
            const std::uint32_t rate = 48000, frames = rate * 4, bytes = frames * 4;
            std::ofstream out(song, std::ios::binary);
            const auto u32 = [&](std::uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
            const auto u16 = [&](std::uint16_t v) { out.write(reinterpret_cast<const char*>(&v), 2); };
            out << "RIFF";
            u32(36 + bytes);
            out << "WAVEfmt ";
            u32(16), u16(1), u16(2), u32(rate), u32(rate * 4), u16(4), u16(16);
            out << "data";
            u32(bytes);
            for (std::uint32_t i = 0; i < frames; ++i) {
                const auto sample = static_cast<std::int16_t>(std::lround(32000.0 * std::sin(6.283185307179586 * 220.0 * i / rate)));
                out.write(reinterpret_cast<const char*>(&sample), 2);
                out.write(reinterpret_cast<const char*>(&sample), 2);
            }
        }
        project.music = song;
        project.sources.push_back({"bars", dir / "bars.mp4", false, 1.0, ColorOverride::Auto, RangeOverride::Auto, {}, {}, {}, {}});
        Cut cut;
        cut.id = "main";
        for (int i = 0; i < 2; ++i) {
            Clip clip;
            clip.id = "c" + std::to_string(i);
            clip.source = "bars";
            clip.timelineFrame = i * 60;
            clip.sourceIn = Time::fromSecondsRounded(i * 1.5);
            clip.durationFrames = 60;
            cut.clips.push_back(clip);
        }
        cut.endCard.durationFrames = 30;
        project.cuts.push_back(cut);
    }
    ~SoundFixture() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    RenderOptions options() const {
        RenderOptions o;
        o.preset = *findOutputPreset("16x9-1080p");
        o.preset.width = 320;
        o.preset.height = 180;
        return o;
    }
};

std::vector<float> mixAll(CutRenderer& renderer, std::int64_t from) {
    std::vector<float> all, frame;
    for (std::int64_t i = from; i < renderer.totalFrames(); ++i) {
        REQUIRE(renderer.mixAudio(i, frame).empty());
        all.insert(all.end(), frame.begin(), frame.end());
    }
    return all;
}

}  // namespace

TEST_CASE("a sound-only renderer mixes exactly what the full one does, on any thread", "[render][preview-sound]") {
    SoundFixture f;
    CutRenderer full(f.project, f.brand, f.options());
    REQUIRE(full.prepare().empty());
    const std::vector<float> expected = mixAll(full, 0);

    // Made, used and destroyed on a thread with no GPU of its own.
    std::vector<float> got;
    std::string error;
    std::thread([&] {
        RenderOptions options = f.options();
        options.soundOnly = true;
        CutRenderer sound(f.project, f.brand, options);
        error = sound.prepare();
        if (error.empty()) got = mixAll(sound, 0);
    }).join();
    INFO(error);
    REQUIRE(error.empty());
    REQUIRE(got.size() == expected.size());
    float worst = 0.0f;
    for (std::size_t i = 0; i < got.size(); ++i) worst = std::max(worst, std::abs(got[i] - expected[i]));
    CHECK(worst < 1e-6f);
}

TEST_CASE("the preview's sound arrives on time however slowly the picture is drawn", "[render][preview-sound]") {
    SoundFixture f;
    CutRenderer reference(f.project, f.brand, f.options());
    REQUIRE(reference.prepare().empty());

    audio::AudioOutput output;  // not started: this test plays the part of the sound card
    PreviewSound sound(output, true);
    REQUIRE(sound.load(f.project, f.brand, f.options()).empty());

    const auto playFrom = [&](std::int64_t start) {
        sound.play(start);
        // Give the mixer a moment to fill its lead, as the first interface frame would.
        for (int wait = 0; wait < 200 && output.queued() < PreviewSound::kAheadFrames; ++wait) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        // Now the "sound card" pulls 10 ms at a time in real time, and nothing
        // else helps: no interface frames feed it. It must never run dry.
        std::vector<float> heard, block(480 * 2);
        int dry = 0;
        while (!(sound.finished() && output.queued() == 0)) {
            const std::int64_t before = output.played();
            output.render(block.data(), 480);
            const auto got = static_cast<std::size_t>(output.played() - before);
            if (got < 480 && !sound.finished()) ++dry;
            heard.insert(heard.end(), block.begin(), block.begin() + static_cast<std::ptrdiff_t>(got * 2));
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        CHECK(sound.takeError().empty());
        CHECK(dry == 0);
        return heard;
    };

    for (const std::int64_t start : {std::int64_t{0}, std::int64_t{75}}) {
        INFO("from frame " << start);
        const std::vector<float> heard = playFrom(start);
        std::vector<float> expected = mixAll(reference, start);
        for (float& sample : expected) sample *= 0.7f;
        float envelope = 0.0f;
        PreviewSound::limit(expected.data(), expected.size() / 2, envelope);
        REQUIRE(heard.size() == expected.size());
        float worst = 0.0f, peak = 0.0f;
        for (std::size_t i = 0; i < heard.size(); ++i) {
            worst = std::max(worst, std::abs(heard[i] - expected[i]));
            peak = std::max(peak, std::abs(heard[i]));
        }
        CHECK(worst < 1e-6f);  // every sample, in order: nothing skipped or repeated
        CHECK(peak <= 0.95f);  // loud music plus game sound, and still no clipping
        CHECK(peak > 0.3f);  // heard at all (the later start is inside the closing fade)
    }

    // Stopping drops what was queued; nothing more is mixed until play().
    sound.play(0);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    sound.stop();
    CHECK(output.queued() == 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(output.queued() == 0);
}

TEST_CASE("the preview's limiter leaves quiet sound alone and keeps loud sound under the ceiling", "[render][preview-sound]") {
    std::vector<float> quiet(4800 * 2), loud(4800 * 2);
    for (std::size_t i = 0; i < 4800; ++i) {
        const float s = std::sin(6.2831853f * 220.0f * static_cast<float>(i) / 48000.0f);
        quiet[i * 2] = quiet[i * 2 + 1] = 0.5f * s;
        loud[i * 2] = loud[i * 2 + 1] = 1.8f * s;
    }
    const std::vector<float> original = quiet;
    float envelope = 0.0f;
    PreviewSound::limit(quiet.data(), 4800, envelope);
    CHECK(quiet == original);
    envelope = 0.0f;
    PreviewSound::limit(loud.data(), 4800, envelope);
    float peak = 0.0f;
    for (float v : loud) peak = std::max(peak, std::abs(v));
    CHECK(peak <= 0.95f + 1e-6f);
    CHECK(peak > 0.9f);
}
