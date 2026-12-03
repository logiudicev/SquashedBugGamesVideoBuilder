#include "analysis/FootageAnalysis.hpp"
#include "media/MovieWriter.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <numbers>

using namespace tbr;
using namespace tbr::analysis;
namespace fs = std::filesystem;

namespace {

constexpr int kW = 320, kH = 180, kFps = 30;

/// Six seconds with four kinds of content:
///   0-2 s  a still picture (a "pause menu"), with a flickering counter top-left
///   2-4 s  a box racing around the right half, with bangs on the sound track
///   4-5 s  black
///   5-6 s  a slow drift on the left
fs::path makeFootage(const fs::path& dir) {
    const fs::path file = dir / "gameplay.mp4";
    media::MovieSettings settings;
    settings.width = kW;
    settings.height = kH;
    settings.frameRate = Rate{kFps, 1};
    settings.speed = media::EncodeSpeed::Draft;
    settings.quality = 14;
    std::string error;
    auto writer = media::MovieWriter::create(file, settings, error);
    REQUIRE(writer);
    media::Image image(kW, kH);
    std::vector<float> audio;
    for (int f = 0; f < 6 * kFps; ++f) {
        const double t = static_cast<double>(f) / kFps;
        for (int y = 0; y < kH; ++y) {
            for (int x = 0; x < kW; ++x) {
                std::uint8_t* p = image.at(x, y);
                // A textured background so that "still" is not the same as "blank".
                const std::uint8_t base = static_cast<std::uint8_t>(60 + ((x / 16 + y / 16) % 2) * 50);
                p[0] = p[1] = p[2] = (t >= 4.0 && t < 5.0) ? 0 : base;
                p[3] = 255;
            }
        }
        const auto box = [&](int cx, int cy, int half, std::uint8_t v) {
            for (int y = std::max(0, cy - half); y < std::min(kH, cy + half); ++y) {
                for (int x = std::max(0, cx - half); x < std::min(kW, cx + half); ++x) {
                    std::uint8_t* p = image.at(x, y);
                    p[0] = v;
                    p[1] = static_cast<std::uint8_t>(v / 2);
                    p[2] = 30;
                }
            }
        };
        if (t < 4.0 || t >= 5.0) box(20, 14, 10, ((f / 5) % 2) ? 255 : 90);  // the HUD counter, changing six times a second
        if (t >= 2.0 && t < 4.0) {
            const double a = (t - 2.0) * 9.0;
            box(240 + static_cast<int>(55 * std::cos(a)), 90 + static_cast<int>(60 * std::sin(a * 1.3)), 22, 250);
        }
        if (t >= 5.0) box(60 + static_cast<int>((t - 5.0) * 30), 120, 18, 200);
        REQUIRE(writer->writeVideo(image));

        audio.clear();
        for (int n = 0; n < 48000 / kFps; ++n) {
            const double at = t + static_cast<double>(n) / 48000.0;
            float v = 0.01f * static_cast<float>(std::sin(2.0 * std::numbers::pi * 200.0 * at));
            if (at >= 2.0 && at < 4.0) {
                const double phase = std::fmod(at, 0.5);  // a bang twice a second
                v += static_cast<float>(0.8 * std::exp(-phase * 30.0) * std::sin(2.0 * std::numbers::pi * 90.0 * phase));
            }
            audio.push_back(v);
            audio.push_back(v);
        }
        REQUIRE(writer->writeAudio(audio));
    }
    REQUIRE(writer->finish());
    return file;
}

struct Dir {
    fs::path path = fs::temp_directory_path() / ("tbr_analysis_test_" + std::to_string(std::rand()));
    Dir() { fs::create_directories(path); }
    ~Dir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

const MaskRect kHudMask{0.0, 0.0, 0.15, 0.2};

}  // namespace

TEST_CASE("footage analysis tells action from menus and black, and finds where the action is", "[footage]") {
    Dir dir;
    const fs::path file = makeFootage(dir.path);
    AnalyzeOptions options;
    options.masks = {kHudMask};
    double lastProgress = -1;
    options.progress = [&](double p) {
        CHECK(p >= lastProgress);
        lastProgress = p;
        return true;
    };
    const AnalyzeResult result = analyzeFootage(file, options);
    INFO(result.error);
    REQUIRE(result.ok());
    const FootageAnalysis& a = *result.analysis;
    CHECK(lastProgress == 1.0);
    REQUIRE(a.windows.size() == 24);  // 6 s in quarter seconds
    CHECK(a.duration() == Time::fromSeconds(6));

    // The still section and the black section are unusable; the action is usable.
    CHECK_FALSE(a.usableOver(Time::fromSecondsRounded(0.5), Time::fromSeconds(1)));
    CHECK_FALSE(a.usableOver(Time::fromSecondsRounded(4.25), Time::fromSecondsRounded(0.5)));
    CHECK(a.usableOver(Time::fromSecondsRounded(2.25), Time::fromSecondsRounded(1.5)));
    CHECK(a.usableOver(Time::fromSecondsRounded(5.25), Time::fromSecondsRounded(0.5)));
    // A range that runs off the end of the file is not usable.
    CHECK_FALSE(a.usableOver(Time::fromSecondsRounded(5.5), Time::fromSeconds(1)));

    // The fast section is far more intense than the slow drift.
    const double fast = a.intensityOver(Time::fromSecondsRounded(2.25), Time::fromSecondsRounded(1.5));
    const double slow = a.intensityOver(Time::fromSecondsRounded(5.25), Time::fromSecondsRounded(0.5));
    INFO("fast " << fast << ", slow " << slow);
    CHECK(fast > 0.5);
    CHECK(fast > slow * 2.0);
    CHECK(a.intensityOver(Time::fromSecondsRounded(0.5), Time::fromSeconds(1)) == 0.0);

    // The action is on the right in the fast section and on the left in the drift.
    double x = 0, y = 0;
    a.centerOver(Time::fromSecondsRounded(2.25), Time::fromSecondsRounded(1.5), x, y);
    CHECK(x > 0.62);
    a.centerOver(Time::fromSecondsRounded(5.25), Time::fromSecondsRounded(0.5), x, y);
    CHECK(x < 0.4);
    CHECK(y > 0.5);

    // The bangs register as sound in the fast section only.
    CHECK(a.windows[10].sound + a.windows[11].sound > 0.5f);
    CHECK(a.windows[2].sound < 0.2f);

    // The best moment is inside the fast section; moments keep their distance.
    const std::vector<Moment> moments = findMoments(a, Time::fromSeconds(1));
    REQUIRE_FALSE(moments.empty());
    CHECK(moments[0].peak >= Time::fromSeconds(2));
    CHECK(moments[0].peak < Time::fromSeconds(4));
    for (std::size_t i = 0; i < moments.size(); ++i) {
        for (std::size_t j = i + 1; j < moments.size(); ++j) {
            CHECK(std::llabs(moments[i].peak.ticks() - moments[j].peak.ticks()) >= kTicksPerSecond);
        }
        if (i > 0) CHECK(moments[i].score <= moments[i - 1].score);
    }
}

TEST_CASE("without a mask, a flickering counter makes a menu look alive", "[footage]") {
    Dir dir;
    const fs::path file = makeFootage(dir.path);
    const AnalyzeResult unmasked = analyzeFootage(file);
    REQUIRE(unmasked.ok());
    // This is the problem the mask solves: the still screen passes as usable.
    CHECK(unmasked.analysis->usableOver(Time::fromSecondsRounded(0.5), Time::fromSeconds(1)));

    AnalyzeOptions everything;
    everything.masks = {{0, 0, 1, 1}};
    CHECK_THAT(analyzeFootage(file, everything).error, Catch::Matchers::ContainsSubstring("whole picture"));
    CHECK_FALSE(analyzeFootage(dir.path / "missing.mp4").ok());

    AnalyzeOptions cancel;
    cancel.progress = [](double) { return false; };
    CHECK(analyzeFootage(file, cancel).error == "canceled");
}

TEST_CASE("analysis is cached per file and per mask, and the cache round-trips exactly", "[footage]") {
    Dir dir;
    const fs::path file = makeFootage(dir.path);
    const fs::path cache = dir.path / ".tbr_cache";
    AnalyzeOptions options;
    options.masks = {kHudMask};
    int calls = 0;
    options.progress = [&](double) {
        ++calls;
        return true;
    };
    const AnalyzeResult first = analyzeFootageCached(file, cache, options);
    REQUIRE(first.ok());
    CHECK(calls > 0);
    calls = 0;
    const AnalyzeResult second = analyzeFootageCached(file, cache, options);
    REQUIRE(second.ok());
    CHECK(calls == 0);  // came from the cache: nothing was decoded
    CHECK(second.analysis->windows == first.analysis->windows);
    CHECK(second.analysis->masks == first.analysis->masks);

    // Different masks are a different analysis.
    AnalyzeOptions unmasked;
    unmasked.progress = options.progress;
    REQUIRE(analyzeFootageCached(file, cache, unmasked).ok());
    CHECK(calls > 0);

    // A damaged cache file is ignored and replaced.
    for (const auto& entry : fs::directory_iterator(cache)) {
        std::ofstream(entry.path(), std::ios::trunc) << "not json";
    }
    calls = 0;
    const AnalyzeResult third = analyzeFootageCached(file, cache, options);
    REQUIRE(third.ok());
    CHECK(calls > 0);
    CHECK(third.analysis->windows == first.analysis->windows);
    CHECK_FALSE(analysisFromJson(R"({"version": 999})").ok());
}

TEST_CASE("running across the level is told apart from a fight", "[footage]") {
    // 0-3 s: the camera scrolls steadily over a detailed level, with footsteps.
    // 3-6 s: the camera holds while a fighter-sized box lunges about, with thumps.
    Dir dir;
    const fs::path file = dir.path / "brawl.mp4";
    media::MovieSettings settings;
    settings.width = kW;
    settings.height = kH;
    settings.frameRate = Rate{kFps, 1};
    settings.speed = media::EncodeSpeed::Draft;
    settings.quality = 14;
    std::string error;
    auto writer = media::MovieWriter::create(file, settings, error);
    REQUIRE(writer);
    // A level four screens wide with no repeating pattern: blocks of varying gray.
    const int levelWidth = kW * 4;
    std::vector<std::uint8_t> level(static_cast<std::size_t>(levelWidth) * kH);
    std::uint32_t seed = 12345;
    for (int by = 0; by < kH; by += 12) {
        for (int bx = 0; bx < levelWidth; bx += 12) {
            seed = seed * 1664525u + 1013904223u;
            const auto value = static_cast<std::uint8_t>(40 + (seed >> 24) % 120);
            for (int y = by; y < std::min(kH, by + 12); ++y) {
                for (int x = bx; x < std::min(levelWidth, bx + 12); ++x) level[static_cast<std::size_t>(y) * levelWidth + x] = value;
            }
        }
    }
    media::Image image(kW, kH);
    std::vector<float> audio;
    for (int f = 0; f < 6 * kFps; ++f) {
        const double t = static_cast<double>(f) / kFps;
        const int scroll = std::min(f, 3 * kFps) * 6;  // 180 pixels a second, then still
        for (int y = 0; y < kH; ++y) {
            for (int x = 0; x < kW; ++x) {
                std::uint8_t* px = image.at(x, y);
                px[0] = px[1] = px[2] = level[static_cast<std::size_t>(y) * levelWidth + x + scroll];
                px[3] = 255;
            }
        }
        if (t >= 3.0) {
            const double a = (t - 3.0) * 8.0;
            const int cx = 160 + static_cast<int>(60 * std::cos(a)), cy = 110 + static_cast<int>(30 * std::sin(a * 1.7));
            for (int y = cy - 24; y < cy + 24; ++y) {
                for (int x = cx - 14; x < cx + 14; ++x) {
                    std::uint8_t* px = image.at(x, y);
                    px[0] = 250, px[1] = 60, px[2] = 40;
                }
            }
        }
        REQUIRE(writer->writeVideo(image));
        audio.clear();
        for (int n = 0; n < 48000 / kFps; ++n) {
            const double at = t + static_cast<double>(n) / 48000.0;
            // Soft footsteps while running; hard thumps twice a second in the fight.
            const double phase = std::fmod(at, at < 3.0 ? 0.3 : 0.5);
            const double level01 = at < 3.0 ? 0.05 : 0.8;
            const auto v = static_cast<float>(level01 * std::exp(-phase * 30.0) * std::sin(2.0 * std::numbers::pi * 90.0 * phase));
            audio.push_back(v);
            audio.push_back(v);
        }
        REQUIRE(writer->writeAudio(audio));
    }
    REQUIRE(writer->finish());

    const AnalyzeResult result = analyzeFootage(file);
    INFO(result.error);
    REQUIRE(result.ok());
    const FootageAnalysis& a = *result.analysis;
    REQUIRE(a.windows.size() == 24);
    // Travel is seen while running (windows 1 to 10) and not during the fight (14 to 22).
    for (std::size_t i = 1; i <= 10; ++i) {
        INFO("window " << i);
        CHECK(a.windows[i].travel > 0.6f);
    }
    for (std::size_t i = 14; i <= 22; ++i) {
        INFO("window " << i);
        CHECK(a.windows[i].travel < 0.2f);
    }
    // The fight scores far above the run, although the run changes far more of the picture.
    const double run = a.intensityOver(Time::fromSecondsRounded(0.5), Time::fromSeconds(2));
    const double fight = a.intensityOver(Time::fromSecondsRounded(3.5), Time::fromSeconds(2));
    INFO("run " << run << ", fight " << fight);
    CHECK(fight > run * 2.5);
    // ...so the best moments are all in the fight.
    const std::vector<Moment> moments = findMoments(a, Time::fromSeconds(1));
    REQUIRE(moments.size() >= 2);
    CHECK(moments[0].peak >= Time::fromSeconds(3));
    CHECK(moments[1].peak >= Time::fromSeconds(3));
}
