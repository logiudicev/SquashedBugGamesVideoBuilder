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
#include <string>
#include <vector>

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

TEST_CASE("other masks are scored from the kept pictures, exactly as a fresh analysis, without decoding", "[footage]") {
    Dir dir;
    const fs::path file = makeFootage(dir.path);
    const fs::path original = dir.path / "original.mp4";
    fs::copy_file(file, original);
    const fs::path cache = dir.path / ".tbr_cache";
    AnalyzeOptions hud;
    hud.masks = {kHudMask};
    REQUIRE(analyzeFootageCached(file, cache, hud).ok());
    int pictures = 0;
    for (const auto& entry : fs::directory_iterator(cache)) pictures += entry.path().extension() == ".pictures";
    CHECK(pictures == 1);

    // Spoil the footage but keep its size and time: anything that decodes it now fails.
    const auto time = fs::last_write_time(file);
    {
        std::fstream stream(file, std::ios::in | std::ios::out | std::ios::binary);
        const std::string junk(static_cast<std::size_t>(fs::file_size(file)), '\x5a');
        stream.write(junk.data(), static_cast<std::streamsize>(junk.size()));
    }
    fs::last_write_time(file, time);
    REQUIRE_FALSE(analyzeFootage(file, hud).ok());

    AnalyzeOptions other;
    other.masks = {kHudMask, {0.5, 0.4, 0.3, 0.3}};
    const AnalyzeResult rescored = analyzeFootageCached(file, cache, other);
    REQUIRE(rescored.ok());
    const AnalyzeResult fresh = analyzeFootage(original, other);
    REQUIRE(fresh.ok());
    CHECK(rescored.analysis->windows == fresh.analysis->windows);
    CHECK(rescored.analysis->masks == other.masks);
    // Masks that leave nothing are still refused.
    AnalyzeOptions everything;
    everything.masks = {{0, 0, 1, 1}};
    CHECK_THAT(analyzeFootageCached(file, cache, everything).error, Catch::Matchers::ContainsSubstring("whole picture"));
}

TEST_CASE("the kept pictures stay within their budget, the ones used longest ago going first", "[footage]") {
    Dir dir;
    const fs::path first = makeFootage(dir.path);
    const fs::path second = dir.path / "second.mp4";
    fs::copy_file(first, second);
    const fs::path cache = dir.path / ".tbr_cache";
    const auto keptPictures = [&] {
        std::vector<fs::path> found;
        for (const auto& entry : fs::directory_iterator(cache)) {
            if (entry.path().extension() == ".pictures") found.push_back(entry.path());
        }
        return found;
    };

    AnalyzeOptions none;
    none.picturesBudget = 0;
    REQUIRE(analyzeFootageCached(first, cache, none).ok());
    CHECK(keptPictures().empty());

    AnalyzeOptions room;
    room.masks = {kHudMask};
    REQUIRE(analyzeFootageCached(first, cache, room).ok());
    REQUIRE(keptPictures().size() == 1);
    const std::uintmax_t one = fs::file_size(keptPictures().front());
    CHECK(one > 1000);
    room.picturesBudget = one + one / 2;  // room for one capture's pictures, not two
    REQUIRE(analyzeFootageCached(second, cache, room).ok());
    const std::vector<fs::path> left = keptPictures();
    REQUIRE(left.size() == 1);
    // The second capture's pictures are the ones kept: other masks on it need no decoding.
    AnalyzeOptions other;
    other.masks = {{0.6, 0.6, 0.2, 0.2}};
    other.picturesBudget = room.picturesBudget;
    const auto before = fs::last_write_time(left.front());
    REQUIRE(analyzeFootageCached(second, cache, other).ok());
    CHECK(keptPictures() == left);
    const bool markedRecent = fs::last_write_time(left.front()) >= before;  // file times cannot be printed everywhere
    CHECK(markedRecent);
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
    // The fighter is followed: they swing between 0.31 and 0.69 of the width
    // around the middle, and the path stays with them rather than jumping about.
    for (std::size_t i = 14; i <= 22; ++i) {
        INFO("window " << i << " hero " << a.windows[i].heroX);
        CHECK(a.windows[i].heroX > 0.25f);
        CHECK(a.windows[i].heroX < 0.75f);
        CHECK(std::fabs(a.windows[i].heroX - a.windows[i - 1].heroX) < 0.2f);
    }
    REQUIRE(a.heroAt(Time::fromSeconds(4)));
    // ...so the best moments are all in the fight.
    const std::vector<Moment> moments = findMoments(a, Time::fromSeconds(1));
    REQUIRE(moments.size() >= 2);
    CHECK(moments[0].peak >= Time::fromSeconds(3));
    CHECK(moments[1].peak >= Time::fromSeconds(3));
}

TEST_CASE("a crop is aimed at the busier group, not at the gap between two", "[footage]") {
    FootageAnalysis a;
    a.windows.resize(8);
    for (FootageWindow& w : a.windows) {
        w.motion = 0.8f;
        // A fighter at about 0.34 the whole time, and something smaller far right.
        w.columns[5] = 0.7f;
        w.columns[14] = 0.3f;
        w.centerX = 0.7f * 0.34f + 0.3f * 0.91f;
    }
    const Time whole = a.duration();
    // The average lands between the two, where a narrow crop would show neither.
    double x = 0, y = 0;
    a.centerOver(Time{}, whole, x, y);
    CHECK(x > 0.45);
    CHECK(x < 0.6);
    // The crop frames the fighter.
    const double narrow = a.cropCenterOver(Time{}, whole, 0.316);
    CHECK(narrow > 0.25);
    CHECK(narrow < 0.43);
    // A crop wide enough for both takes both.
    const double wide = a.cropCenterOver(Time{}, whole, 0.75);
    CHECK(wide > 0.5);
    // One loud window on the far side does not pull the crop off the fighter.
    a.windows[3].columns = {};
    a.windows[3].columns[15] = 1.0f;
    a.windows[3].motion = 1.0f;
    const double after = a.cropCenterOver(Time{}, whole, 0.316);
    CHECK(after < 0.43);
    // Nothing moving, or a crop of the full width: the middle.
    CHECK(FootageAnalysis{}.cropCenterOver(Time{}, whole, 0.316) == 0.5);
    CHECK(a.cropCenterOver(Time{}, whole, 1.0) == 0.5);
}

TEST_CASE("crops stay with the hero where the game keeps one place for them", "[footage]") {
    FootageAnalysis a;
    a.windows.resize(40);
    for (std::size_t i = 0; i < a.windows.size(); ++i) {
        FootageWindow& w = a.windows[i];
        w.motion = 0.6f;
        // The hero, always near the middle; enemies come and go everywhere else.
        w.columns[7] = 0.2f;
        w.columns[8] = 0.2f;
        w.columns[(i * 5) % 16] += 0.6f;
    }
    const std::optional<double> hero = a.heroPosition();
    REQUIRE(hero);
    CHECK(*hero > 0.45);
    CHECK(*hero < 0.58);
    // A shot whose loudest movement is far to one side still keeps the hero in the crop.
    for (std::size_t i = 4; i < 8; ++i) {
        a.windows[i].columns = {};
        a.windows[i].columns[7] = 0.1f;
        a.windows[i].columns[8] = 0.1f;
        a.windows[i].columns[14] = 0.8f;
    }
    const double cropWidth = 0.316;
    const Time start = a.windowLength * 4, length = a.windowLength * 4;
    CHECK(a.cropCenterOver(start, length, cropWidth) > 0.75);  // the action alone would leave the hero out
    const double aim = a.heroCropCenterOver(start, length, cropWidth);
    CHECK(aim > *hero);                         // it leans toward the action...
    CHECK(aim <= *hero + 0.2 * cropWidth + 1e-9);  // ...but the hero stays in the middle of the crop

    // A capture with movement spread evenly has no such place, and crops follow the action.
    FootageAnalysis even;
    even.windows.resize(16);
    for (std::size_t i = 0; i < even.windows.size(); ++i) even.windows[i].columns[i] = 1.0f;
    CHECK_FALSE(even.heroPosition());
    CHECK(even.heroCropCenterOver(Time{}, even.windowLength, cropWidth) == even.cropCenterOver(Time{}, even.windowLength, cropWidth));
}

TEST_CASE("skipped stretches are reported as joined time ranges", "[footage][marks]") {
    FootageAnalysis a;
    for (const bool usable : {true, false, false, true, false, true, true, false}) {
        FootageWindow w;
        w.usable = usable;
        a.windows.push_back(w);
    }
    const Time q = a.windowLength;
    const auto ranges = a.unusableRanges();
    REQUIRE(ranges.size() == 3);
    CHECK(ranges[0] == std::pair{q, q * 3});
    CHECK(ranges[1] == std::pair{q * 4, q * 5});
    CHECK(ranges[2] == std::pair{q * 7, q * 8});  // up to the end of the capture
    CHECK(FootageAnalysis{}.unusableRanges().empty());
}

TEST_CASE("fires burning beside a fight do not draw the crop away from the hero", "[footage][hero]") {
    // Ten seconds of a level that scrolls now and then, with a fire every so
    // often that flickers without a pause and moves with the level. The hero
    // stays near the middle of the screen, strikes, and stands between blows.
    Dir dir;
    const fs::path file = dir.path / "fires.mp4";
    media::MovieSettings settings;
    settings.width = kW;
    settings.height = kH;
    settings.frameRate = Rate{kFps, 1};
    settings.speed = media::EncodeSpeed::Draft;
    settings.quality = 14;
    std::string error;
    auto writer = media::MovieWriter::create(file, settings, error);
    REQUIRE(writer);
    std::uint32_t seed = 7;
    const auto random = [&] { return (seed = seed * 1664525u + 1013904223u) >> 24; };
    const int levelWidth = kW * 4;
    std::vector<std::uint8_t> level(static_cast<std::size_t>(levelWidth) * kH);
    for (int by = 0; by < kH; by += 12) {
        for (int bx = 0; bx < levelWidth; bx += 12) {
            const auto value = static_cast<std::uint8_t>(30 + random() % 80);
            for (int y = by; y < std::min(kH, by + 12); ++y) {
                for (int x = bx; x < std::min(levelWidth, bx + 12); ++x) level[static_cast<std::size_t>(y) * levelWidth + x] = value;
            }
        }
    }
    media::Image image(kW, kH);
    std::vector<int> flames(2000, 0);
    const std::vector<float> silence(static_cast<std::size_t>(48000 / kFps) * 2, 0.0f);
    int scroll = 0;
    for (int f = 0; f < 10 * kFps; ++f) {
        const int second = f / kFps;
        if (second % 3 == 1) scroll += 3;  // walks on for one second in three
        for (int y = 0; y < kH; ++y) {
            for (int x = 0; x < kW; ++x) {
                std::uint8_t* px = image.at(x, y);
                px[0] = px[1] = px[2] = level[static_cast<std::size_t>(y) * levelWidth + x + scroll];
                px[3] = 255;
            }
        }
        // Fires 60 wide and 60 high, one every 210 pixels of the level.
        if (f % 2 == 0) {
            for (int& flame : flames) flame = static_cast<int>(random() % 160);
        }
        for (int y = 70; y < 130; ++y) {
            for (int x = 0; x < kW; ++x) {
                const int inLevel = (x + scroll) % 210;
                if (inLevel >= 60) continue;
                const int flame = flames[static_cast<std::size_t>(((x + scroll) / 210) * 36 + ((y - 70) / 10) * 6 + inLevel / 10)];
                std::uint8_t* px = image.at(x, y);
                for (int c = 0; c < 3; ++c) px[c] = static_cast<std::uint8_t>(std::min(255, px[c] + flame));
            }
        }
        // The hero: a figure 26 wide that lunges a little to either side, half of the time.
        const int lunge = (f / 12) % 2 ? static_cast<int>(12 * std::sin(f * 0.8)) : 0;
        for (int y = 95; y < 160; ++y) {
            for (int x = 150 + lunge; x < 176 + lunge; ++x) {
                std::uint8_t* px = image.at(x, y);
                px[0] = px[1] = px[2] = (y / 8) % 2 ? 230 : 15;
            }
        }
        REQUIRE(writer->writeVideo(image));
        REQUIRE(writer->writeAudio(silence));
    }
    REQUIRE(writer->finish());

    const AnalyzeResult result = analyzeFootage(file);
    INFO(result.error);
    REQUIRE(result.ok());
    int lost = 0;
    float furthest = 0.0f;
    for (const FootageWindow& w : result.analysis->windows) {
        const float off = std::fabs(w.heroX - 0.51f);
        furthest = std::max(furthest, off);
        lost += off > 0.1f;
    }
    INFO(lost << " of " << result.analysis->windows.size() << " windows off the hero, at worst by " << furthest);
    CHECK(lost == 0);
    // The fire counts for little of what moves: most of it is around the hero.
    double x = 0, y = 0;
    result.analysis->centerOver(Time{}, Time::fromSeconds(10), x, y);
    CHECK(x == Catch::Approx(0.51).margin(0.08));
}

namespace {
/// `seconds` of a capture in which the hero at the middle moves, and somebody beside them if `company`.
FootageAnalysis scene(double seconds, bool company, double level) {
    FootageAnalysis a;
    a.motionLevel = level;
    a.flashLevel = 0.02;
    a.soundLevel = level;
    a.windows.resize(static_cast<std::size_t>(seconds * 4));
    for (FootageWindow& w : a.windows) {
        w.motion = 0.8f;
        w.sound = 0.6f;
        w.heroX = 0.5f;
        w.columns[7] = w.columns[8] = company ? 0.2f : 0.5f;
        if (company) w.columns[5] = w.columns[10] = 0.3f;
    }
    return a;
}
}  // namespace

TEST_CASE("captures used together are scored on one scale, and a fight takes two", "[footage][score]") {
    // As lively as each other by themselves; one capture moves and thumps three times as much.
    FootageAnalysis brawl = scene(5, true, 0.06), dull = scene(5, true, 0.02), alone = scene(5, false, 0.06);
    scoreTogether({&brawl});
    scoreTogether({&dull});
    CHECK(brawl.windows[8].intensity == dull.windows[8].intensity);
    scoreTogether({&brawl, &dull, &alone});
    CHECK(brawl.windows[8].intensity > dull.windows[8].intensity * 1.5f);
    // The hero alone, moving as much, is no fight.
    CHECK(brawl.windows[8].intensity > alone.windows[8].intensity * 1.3f);
    // Running on, together or not, counts for less.
    FootageAnalysis run = brawl;
    for (FootageWindow& w : run.windows) w.travel = 1.0f, w.sound = 0.1f;
    scoreTogether({&brawl, &run});
    CHECK(brawl.windows[8].intensity > run.windows[8].intensity * 2.0f);
    // Scores without measured levels are left alone, and the levels survive the cache.
    FootageAnalysis given;
    given.windows.resize(4);
    given.windows[1].intensity = 0.7f;
    scoreTogether({&given, &brawl});
    CHECK(given.windows[1].intensity == 0.7f);
    const AnalyzeResult again = analysisFromJson(analysisToJson(brawl));
    REQUIRE(again.ok());
    CHECK(again.analysis->motionLevel == brawl.motionLevel);
    CHECK(again.analysis->soundLevel == brawl.soundLevel);
}
