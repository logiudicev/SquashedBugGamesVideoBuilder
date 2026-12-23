// The preview's sound: mixed on its own thread, from a renderer that never
// touches the GPU, ahead of the sound card, and never clipped.

#include "audio/AudioOutput.hpp"
#include "media/TestPattern.hpp"
#include "render/PreviewSound.hpp"
#include "render/ProjectRenderer.hpp"

#include <catch2/catch_approx.hpp>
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
        for (float& sample : expected) sample *= PreviewSound::kGain;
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
        CHECK(peak > 0.1f);  // heard at all (the song is brought to the usual level, and the later start is inside the closing fade)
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

namespace {

/// The mix of `project` with only some parts sounding.
std::vector<float> stem(const SoundFixture& f, Project project, bool music, bool game, bool effects) {
    project.muted.music = !music;
    project.muted.gameSound = !game;
    project.muted.effects = !effects;
    RenderOptions options = f.options();
    options.soundOnly = true;
    CutRenderer renderer(project, f.brand, options);
    REQUIRE(renderer.prepare().empty());
    return mixAll(renderer, 0);
}

/// Level in dB of `samples` over the 20 ms from `seconds`.
double levelAt(const std::vector<float>& samples, double seconds) {
    const auto from = static_cast<std::size_t>(seconds * 48000.0) * 2;
    double sum = 0;
    for (std::size_t i = from; i < from + 1920 && i < samples.size(); ++i) sum += static_cast<double>(samples[i]) * samples[i];
    return 10.0 * std::log10(sum / 1920.0 + 1e-12);
}

}  // namespace

TEST_CASE("the music steps aside for a hit only, a little, and is back at once", "[render][mix]") {
    SoundFixture f;
    Cut& cut = f.project.cuts.front();
    // A riser into frame 60 and an impact on it, as at a drop.
    cut.soundEffects = {{"fx1", SfxKind::Riser, 60, -8.0, false, SfxMotion::Auto}, {"fx2", SfxKind::Impact, 60, -3.0, false, SfxMotion::Auto}, {"fx3", SfxKind::Whoosh, 30, -4.0, false, SfxMotion::Auto}};
    // What the effects do to the music: the full mix less everything but the music, against the music alone.
    const std::vector<float> alone = stem(f, f.project, true, false, false), all = stem(f, f.project, true, false, true), effects = stem(f, f.project, false, false, true);
    std::vector<float> ducked(all.size());
    for (std::size_t i = 0; i < all.size(); ++i) ducked[i] = all[i] - effects[i];
    const auto change = [&](double seconds) { return levelAt(ducked, seconds) - levelAt(alone, seconds); };
    CHECK(change(0.5) == Catch::Approx(0.0).margin(0.1));    // under the whoosh: untouched
    CHECK(change(0.9) == Catch::Approx(0.0).margin(0.1));    // under the riser, right up to the hit: untouched
    CHECK(change(1.01) < -2.0);                              // on the hit: aside
    CHECK(change(1.01) > -3.5);                              // but only by about 3 dB
    CHECK(change(1.35) == Catch::Approx(0.0).margin(0.5));   // a third of a second on: back
}

TEST_CASE("every song plays at one level, so the balance does not depend on the song", "[render][mix]") {
    SoundFixture loud;
    const std::vector<float> a = stem(loud, loud.project, true, false, false);
    // The same song 20 dB quieter in its file.
    SoundFixture quiet;
    {
        std::fstream file(quiet.project.music, std::ios::binary | std::ios::in | std::ios::out);
        file.seekg(44);
        std::vector<std::int16_t> samples(48000 * 4 * 2);
        file.read(reinterpret_cast<char*>(samples.data()), static_cast<std::streamsize>(samples.size() * 2));
        for (std::int16_t& s : samples) s = static_cast<std::int16_t>(s / 10);
        file.seekp(44);
        file.write(reinterpret_cast<const char*>(samples.data()), static_cast<std::streamsize>(samples.size() * 2));
    }
    const std::vector<float> b = stem(quiet, quiet.project, true, false, false);
    // The loud one is brought down as far as it may be (12 dB), the quiet one up: within 8 dB of each other, not 20.
    CHECK(std::abs(levelAt(a, 1.0) - levelAt(b, 1.0)) < 8.5);
    CHECK(levelAt(a, 1.0) < -12.0);
}

TEST_CASE("a shot's own sound opens up around its blow and stays low elsewhere", "[render][mix]") {
    SoundFixture f;
    // The test footage beeps for the first tenth of every second: at 0 to 0.1 s
    // in the first shot and at 1.5 to 1.6 s in the second.
    std::vector<Clip>& clips = f.project.cuts.front().clips;
    const std::vector<float> plain = stem(f, f.project, false, true, false);
    clips[0].hitFrame = 2;  // the blow is the beep
    const std::vector<float> first = stem(f, f.project, false, true, false);
    CHECK(levelAt(first, 0.05) - levelAt(plain, 0.05) == Catch::Approx(8.0).margin(0.5));
    // The other shot, with no blow marked, plays as it did.
    CHECK(levelAt(first, 1.52) == Catch::Approx(levelAt(plain, 1.52)).margin(0.01));
    clips[1].hitFrame = 55;  // its blow is elsewhere: the beep is only what lies under
    const std::vector<float> second = stem(f, f.project, false, true, false);
    CHECK(levelAt(second, 1.52) - levelAt(plain, 1.52) == Catch::Approx(-18.0).margin(0.5));
    // A blow trimmed off just before the shot's start is not brought out: the shot stays low from its first moment.
    // (The second shot starts on its beep; a blow two frames before that would still be ringing.)
    clips[1].hitFrame = hitFrameAt(-2);
    const std::vector<float> before = stem(f, f.project, false, true, false);
    CHECK(levelAt(before, 1.52) - levelAt(plain, 1.52) == Catch::Approx(-18.0).margin(0.5));
    // Nor one on the first frame past its end.
    clips[0].hitFrame = clips[0].durationFrames;
    const std::vector<float> after = stem(f, f.project, false, true, false);
    const double lastMoment = static_cast<double>(clips[0].durationFrames) / 60.0 - 0.012;
    CHECK(levelAt(after, 0.05) - levelAt(plain, 0.05) == Catch::Approx(-18.0).margin(0.5));
    CHECK(levelAt(after, lastMoment) <= levelAt(plain, lastMoment) + 0.01);
    clips[0].hitFrame = 2;
    // Switched off, or with no song to fight, everything plays as recorded.
    f.project.gameHitsOnly = false;
    CHECK(stem(f, f.project, false, true, false) == plain);
    f.project.gameHitsOnly = true;
    f.project.music.clear();
    CHECK(levelAt(stem(f, f.project, false, true, false), 1.52) == Catch::Approx(levelAt(plain, 1.52)).margin(0.01));
}

TEST_CASE("a loop without an end card does not fade its music; everything else does", "[render][mix]") {
    SoundFixture f;
    f.project.cuts.front().endCard.enabled = false;
    const std::vector<float> faded = stem(f, f.project, true, false, false);
    const double end = static_cast<double>(faded.size() / 2) / 48000.0 - 0.1;
    CHECK(levelAt(faded, end) < levelAt(faded, 0.5) - 15.0);
    f.project.edit.kind = 2;
    const std::vector<float> round = stem(f, f.project, true, false, false);
    CHECK(levelAt(round, end) == Catch::Approx(levelAt(round, 0.5)).margin(0.5));
}
