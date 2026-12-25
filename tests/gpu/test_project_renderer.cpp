// End-to-end: a project in, finished pictures and a finished movie out.

#include "media/AudioReader.hpp"
#include "media/ImageFile.hpp"
#include "media/MediaInfo.hpp"
#include "media/TestPattern.hpp"
#include "render/ProjectRenderer.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <vector>

using namespace tbr;
namespace fs = std::filesystem;

namespace {

struct Fixture {
    fs::path dir;
    Project project;
    BrandConfig brand;

    Fixture() : dir(fs::temp_directory_path() / ("tbr_render_test_" + std::to_string(std::rand()))) {
        fs::create_directories(dir);
        brand.studioName = "Squashed Bug Games";
        brand.gameTitle = "Titans: Blood Rage";
        media::MovieSettings source;
        source.width = 320;
        source.height = 180;
        source.speed = media::EncodeSpeed::Draft;
        source.quality = 12;
        REQUIRE(media::writeTestPattern(dir / "bars.mp4", source, 2).empty());

        brand.displayFont = fs::path(TBR_SOURCE_DIR) / "assets" / "fonts" / "Anton" / "Anton-Regular.ttf";
        brand.bodyFont = fs::path(TBR_SOURCE_DIR) / "assets" / "fonts" / "Montserrat" / "Montserrat-Black.ttf";

        project.sources.push_back({"bars", dir / "bars.mp4", false, 1.0, ColorOverride::Auto, RangeOverride::Auto, {}, {}, {}, {}});
        Cut cut;
        cut.id = "main";
        Clip clip;
        clip.id = "c1";
        clip.source = "bars";
        clip.durationFrames = 60;
        clip.framing["9:16"] = Framing{FramingMode::BlurFit, 0.5, 0.5, 1.0, {}, {}};
        cut.clips.push_back(clip);
        Overlay text;
        text.id = "t1";
        text.text = "RAGE";
        text.style = "title";
        text.anchor = Anchor::Center;
        text.timelineFrame = 20;
        text.durationFrames = 30;
        cut.overlays.push_back(text);
        cut.endCard.durationFrames = 60;
        project.cuts.push_back(cut);
    }
    ~Fixture() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }

    RenderOptions options(const char* preset) const {
        RenderOptions o;
        o.preset = *findOutputPreset(preset);
        o.speed = media::EncodeSpeed::Draft;
        return o;
    }
};

bool near(const std::uint8_t* p, int r, int g, int b, int tolerance = 12) {
    return std::abs(p[0] - r) <= tolerance && std::abs(p[1] - g) <= tolerance && std::abs(p[2] - b) <= tolerance;
}

}  // namespace

TEST_CASE("a clip fills a frame of its own shape", "[render]") {
    Fixture f;
    media::Image out;
    RenderReport report;
    const std::string error = renderStill(f.project, f.brand, f.options("16x9-1080p"), 5, out, report);
    INFO(error);
    REQUIRE(error.empty());
    REQUIRE(out.width == 1920);
    // The first and last color bars, sampled well inside them.
    CHECK(near(out.at(100, 300), 191, 191, 191));
    CHECK(near(out.at(1800, 300), 0, 0, 191));
    CHECK(near(out.at(960, 300), 0, 191, 0));
}

TEST_CASE("blurred fit in a vertical frame: sharp picture in the middle, soft color above and below", "[render]") {
    Fixture f;
    media::Image out;
    RenderReport report;
    REQUIRE(renderStill(f.project, f.brand, f.options("9x16-1080p"), 5, out, report).empty());
    REQUIRE(out.height == 1920);
    // The picture is 1080 x 607.5, centered: its bars are sharp...
    CHECK(near(out.at(60, 800), 191, 191, 191));
    CHECK(near(out.at(1020, 800), 0, 0, 191));
    // ...and the area above it is neither black nor a sharp copy.
    const std::uint8_t* above = out.at(540, 200);
    CHECK(above[0] + above[1] + above[2] > 30);
    for (int x = 200; x < 880; ++x) REQUIRE(std::abs(out.at(x, 200)[1] - out.at(x - 1, 200)[1]) <= 4);
}

TEST_CASE("overlays appear only during their time, and the end card follows the clips", "[render]") {
    Fixture f;
    media::Image without, with, card;
    RenderReport report;
    const RenderOptions options = f.options("16x9-1080p");
    REQUIRE(renderStill(f.project, f.brand, options, 10, without, report).empty());
    REQUIRE(renderStill(f.project, f.brand, options, 35, with, report).empty());
    REQUIRE(renderStill(f.project, f.brand, options, 110, card, report).empty());
    const auto whitePixels = [](const media::Image& image, int x0, int y0, int x1, int y1) {
        int count = 0;
        for (int y = y0; y < y1; ++y) {
            for (int x = x0; x < x1; ++x) count += image.at(x, y)[0] > 245 && image.at(x, y)[1] > 245 && image.at(x, y)[2] > 245;
        }
        return count;
    };
    // The title "RAGE" puts a lot of white in the middle of the frame.
    CHECK(whitePixels(without, 700, 440, 1220, 640) == 0);
    CHECK(whitePixels(with, 700, 440, 1220, 640) > 5000);
    // End card: a dark backdrop made from the footage, the game title in the
    // brand's text color, and the call to action as a slab of the secondary color.
    const std::uint8_t* corner = card.at(40, 40);
    CHECK(corner[0] + corner[1] + corner[2] < 300);  // well below mid-gray, whatever the footage
    CHECK(whitePixels(card, 300, 250, 1620, 560) > 5000);
    int amber = 0;
    for (int y = 500; y < 860; ++y) {
        for (int x = 300; x < 1620; ++x) amber += near(card.at(x, y), 242, 169, 0, 10);
    }
    CHECK(amber > 20000);
    CHECK_THAT(renderStill(f.project, f.brand, options, 500, card, report), Catch::Matchers::ContainsSubstring("outside the cut"));
}

TEST_CASE("a cut renders to a movie of exactly the right length", "[render]") {
    Fixture f;
    RenderReport report;
    RenderOptions options = f.options("1x1-1080p");
    options.preset.width = 360;  // a small custom size keeps the test quick
    options.preset.height = 360;
    const fs::path file = f.dir / "out.mp4";
    const std::string error = renderCut(f.project, f.brand, file, options, report);
    INFO(error);
    REQUIRE(error.empty());
    CHECK(report.framesWritten == 120);
    CHECK(report.audioFramesWritten == 120 * 800);
    const media::ProbeResult probed = media::probe(file);
    REQUIRE(probed.ok());
    CHECK(probed.info->video->width == 360);
    CHECK(probed.info->video->duration == rates::fps60.timeOf(120));
    CHECK(probed.info->audio);

    // Problems are reported, and nothing is left behind.
    Project broken = f.project;
    broken.sources[0].file = f.dir / "missing.mp4";
    const fs::path bad = f.dir / "bad.mp4";
    CHECK_THAT(renderCut(broken, f.brand, bad, options, report), Catch::Matchers::ContainsSubstring("cannot open"));
    CHECK_FALSE(fs::exists(bad));
    options.cutId = "nope";
    CHECK_THAT(renderCut(f.project, f.brand, bad, options, report), Catch::Matchers::ContainsSubstring("no cut named"));
}

TEST_CASE("a sound placed on the timeline is heard only where it was placed", "[render][sound]") {
    Fixture f;
    // One second of a 440 Hz tone as a 16-bit mono WAV.
    const fs::path tone = f.dir / "tone.wav";
    {
        const std::uint32_t rate = 48000, bytes = rate * 2;
        std::ofstream out(tone, std::ios::binary);
        const auto u32 = [&](std::uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
        const auto u16 = [&](std::uint16_t v) { out.write(reinterpret_cast<const char*>(&v), 2); };
        out << "RIFF";
        u32(36 + bytes);
        out << "WAVEfmt ";
        u32(16), u16(1), u16(1), u32(rate), u32(rate * 2), u16(2), u16(16);
        out << "data";
        u32(bytes);
        for (std::uint32_t i = 0; i < rate; ++i) {
            const auto sample = static_cast<std::int16_t>(std::lround(12000.0 * std::sin(6.283185307179586 * 440.0 * i / rate)));
            out.write(reinterpret_cast<const char*>(&sample), 2);
        }
    }
    AudioClip sound;
    sound.id = "s1";
    sound.file = tone;
    sound.timelineFrame = 30;   // 0.5 s in
    sound.durationFrames = 30;  // half of the file
    f.project.cuts.front().audioClips.push_back(sound);

    RenderReport report;
    RenderOptions options = f.options("1x1-1080p");
    options.preset.width = 360;
    options.preset.height = 360;
    const fs::path file = f.dir / "sound.mp4";
    const std::string error = renderCut(f.project, f.brand, file, options, report);
    INFO(error);
    REQUIRE(error.empty());

    const media::ProbeResult probed = media::probe(file);
    REQUIRE(probed.ok());
    std::string openError;
    const auto reader = media::AudioReader::open(*probed.info, openError);
    REQUIRE(reader);
    std::vector<float> samples(2 * 96000);
    REQUIRE(reader->read(samples.data(), 96000) == 96000);
    const auto level = [&](int from, int to) {
        double sum = 0.0;
        for (int i = from; i < to; ++i) sum += static_cast<double>(samples[2 * i]) * samples[2 * i];
        return std::sqrt(sum / (to - from));
    };
    const double before = level(4800, 19200), during = level(28800, 43200), after = level(57600, 91200);
    INFO("before " << before << ", during " << during << ", after " << after);
    CHECK(during > 0.02);
    CHECK(before < during * 0.02);
    CHECK(after < during * 0.02);

    // A missing file is reported rather than silently left out.
    f.project.cuts.front().audioClips.front().file = f.dir / "gone.wav";
    RenderReport second;
    const std::string missing = renderCut(f.project, f.brand, f.dir / "gone.mp4", options, second);
    bool told = !missing.empty();
    for (const std::string& warning : second.warnings) told = told || warning.find("gone.wav") != std::string::npos;
    CHECK(told);
}

TEST_CASE("a running renderer takes in an edit and shows what a new one would", "[render]") {
    Fixture f;
    const RenderOptions options = f.options("16x9-1080p");
    CutRenderer running(f.project, f.brand, options);
    REQUIRE(running.prepare().empty());
    media::Image before, updated, fresh;
    REQUIRE(running.drawFrame(35, before).empty());

    // Text, timing, the end card and the brand's words: nothing new to open.
    Project edited = f.project;
    edited.cuts[0].overlays[0].text = "BLOOD";
    edited.cuts[0].clips[0].durationFrames = 50;
    edited.cuts[0].endCard.durationFrames = 40;
    BrandConfig brand = f.brand;
    brand.gameTitle = "Titans";
    brand.endCardBackground = f.dir / "missing.png";  // reported, not fatal
    REQUIRE(running.update(edited, brand));
    CHECK(running.totalFrames() == 90);
    for (const std::int64_t frame : {35, 80}) {
        CAPTURE(frame);
        REQUIRE(running.drawFrame(frame, updated).empty());
        RenderReport report;
        REQUIRE(renderStill(edited, brand, options, frame, fresh, report).empty());
        REQUIRE(updated.pixels.size() == fresh.pixels.size());
        CHECK((updated.pixels == fresh.pixels));
    }
    REQUIRE(running.drawFrame(35, updated).empty());
    CHECK((updated.pixels != before.pixels));
    std::vector<float> sound;
    CHECK(running.mixAudio(10, sound).empty());

    // Another capture has to be opened: that is a new renderer's job, and
    // the running one is left exactly as it was.
    Project other = edited;
    other.sources.push_back({"more", f.dir / "bars.mp4", false, 1.0, ColorOverride::Auto, RangeOverride::Auto, {}, {}, {}, {}});
    other.cuts[0].clips[0].source = "more";
    CHECK_FALSE(running.update(other, brand));
    other = edited;
    other.sources[0].colorMatrix = ColorOverride::BT601;
    CHECK_FALSE(running.update(other, brand));
    REQUIRE(running.drawFrame(35, fresh).empty());
    CHECK((fresh.pixels == updated.pixels));
}

TEST_CASE("the studio's own pictures go behind the end card and the studio card", "[render]") {
    Fixture f;
    // A flat magenta picture: nothing else on either card is that color.
    media::Image magenta(64, 36);
    for (std::size_t i = 0; i < magenta.pixels.size(); i += 4) {
        magenta.pixels[i] = 255, magenta.pixels[i + 1] = 0, magenta.pixels[i + 2] = 255, magenta.pixels[i + 3] = 255;
    }
    REQUIRE(media::savePng(magenta, f.dir / "back.png").empty());
    const RenderOptions options = f.options("16x9-1080p");
    const auto magentaCorners = [](const media::Image& image) {
        int count = 0;
        for (const auto& [x, y] : {std::pair{30, 30}, {1890, 30}, {30, 1050}, {1890, 1050}}) count += near(image.at(x, y), 255, 0, 255, 40);
        return count;
    };
    media::Image plain, backed;
    RenderReport report;
    REQUIRE(renderStill(f.project, f.brand, options, 110, plain, report).empty());
    CHECK(magentaCorners(plain) == 0);
    f.brand.endCardBackground = f.dir / "back.png";
    REQUIRE(renderStill(f.project, f.brand, options, 110, backed, report).empty());
    CHECK(magentaCorners(backed) == 4);  // fills the frame, edge to edge
    CHECK(report.warnings.empty());
}

TEST_CASE("a text placed differently in one shape moves there and only there", "[render][placement]") {
    Fixture f;
    const auto whiteRows = [](const media::Image& image, int y0, int y1) {
        int count = 0;
        for (int y = y0; y < y1; ++y) {
            for (int x = 0; x < image.width; ++x) count += image.at(x, y)[0] > 245 && image.at(x, y)[1] > 245 && image.at(x, y)[2] > 245;
        }
        return count;
    };
    media::Image tall, moved, wide;
    RenderReport report;
    REQUIRE(renderStill(f.project, f.brand, f.options("9x16-1080p"), 35, tall, report).empty());
    // Centered as usual: white over the color bars in the middle (the test
    // pattern's own white is below them), none in the top quarter.
    CHECK(whiteRows(tall, 700, 980) > 3000);
    CHECK(whiteRows(tall, 0, 480) == 0);

    f.project.cuts[0].overlays[0].perShape["9:16"] = {Anchor::Top, 0.6};
    REQUIRE(renderStill(f.project, f.brand, f.options("9x16-1080p"), 35, moved, report).empty());
    // In 9:16 it is now at the top and smaller; the middle is clear of it.
    CHECK(whiteRows(moved, 0, 480) > 1000);
    CHECK(whiteRows(moved, 700, 980) == 0);
    CHECK(whiteRows(moved, 0, 480) < whiteRows(tall, 700, 980));
    // 16:9 keeps the usual place.
    REQUIRE(renderStill(f.project, f.brand, f.options("16x9-1080p"), 35, wide, report).empty());
    int middle = 0;
    for (int y = 440; y < 640; ++y) {
        for (int x = 700; x < 1220; ++x) middle += wide.at(x, y)[0] > 245 && wide.at(x, y)[1] > 245 && wide.at(x, y)[2] > 245;
    }
    CHECK(middle > 5000);
}

TEST_CASE("a moving logo with transparency plays over the footage", "[render][alpha]") {
    Fixture f;
    // A red square moving right on nothing, 64 x 48, ten frames a second for one second.
    Overlay logo;
    logo.id = "moving";
    logo.kind = OverlayKind::Picture;
    logo.file = fs::path(TBR_SOURCE_DIR) / "tests" / "data" / "logo_alpha.webm";
    logo.anchor = Anchor::Center;
    logo.timelineFrame = 0;
    logo.durationFrames = 60;
    f.project.cuts.front().overlays = {logo};
    const RenderOptions options = f.options("16x9-1080p");
    // The red square's left edge and how many of its pixels there are, along the picture's middle row.
    const auto red = [](const media::Image& image) {
        int left = -1, count = 0;
        for (int x = 0; x < image.width; ++x) {
            if (near(image.at(x, 540), 255, 0, 0, 40)) {
                if (left < 0) left = x;
                ++count;
            }
        }
        return std::pair{left, count};
    };
    media::Image early, late;
    RenderReport report;
    REQUIRE(renderStill(f.project, f.brand, options, 20, early, report).empty());  // 0.33 s: movie frame 3
    REQUIRE(renderStill(f.project, f.brand, options, 50, late, report).empty());   // 0.83 s: movie frame 8
    CHECK(report.warnings.empty());
    const auto [earlyLeft, earlyCount] = red(early);
    const auto [lateLeft, lateCount] = red(late);
    REQUIRE(earlyLeft > 0);
    REQUIRE(lateLeft > 0);
    // At size 1 the picture is 432 pixels high, so each of its pixels is 9 here:
    // the square is 144 wide and moves 4 x 9 = 36 pixels a frame, 5 frames apart.
    CHECK(std::abs(earlyCount - 144) <= 12);  // the scaled edges are soft
    CHECK(std::abs(lateCount - 144) <= 12);
    CHECK(std::abs((lateLeft - earlyLeft) - 180) <= 6);
    // Beside the square the footage shows through: the picture's see-through part is not black.
    const std::uint8_t* through = early.at(lateLeft + 72, 540);
    CHECK(through[0] + through[1] + through[2] > 60);
    CHECK_FALSE(near(through, 255, 0, 0, 40));
}

TEST_CASE("a missing capture is a striped, silent placeholder in the preview, and stops an export", "[render][missing]") {
    Fixture f;
    // A second shot from a capture that has been moved away.
    f.project.sources.push_back({"gone", f.dir / "moved away.mp4", false, 1.0, ColorOverride::Auto, RangeOverride::Auto, {}, {}, {}, {}});
    Clip gone;
    gone.id = "c2";
    gone.source = "gone";
    gone.timelineFrame = 60;
    gone.durationFrames = 30;
    f.project.cuts[0].clips.push_back(gone);

    RenderOptions exportOptions = f.options("16x9-1080p");
    media::Image out;
    RenderReport report;
    CHECK_THAT(renderStill(f.project, f.brand, exportOptions, 5, out, report), Catch::Matchers::ContainsSubstring("moved away.mp4"));

    RenderOptions preview = exportOptions;
    preview.missingFootageAsPlaceholder = true;
    CutRenderer renderer(f.project, f.brand, preview);
    const std::string error = renderer.prepare();
    INFO(error);
    REQUIRE(error.empty());
    // The capture that is there still shows.
    REQUIRE(renderer.drawFrame(5, out).empty());
    CHECK(near(out.at(100, 300), 191, 191, 191));
    // The missing one: dark red stripes, never the bars.
    REQUIRE(renderer.drawFrame(70, out).empty());
    int light = 0, dark = 0;
    for (int x = 0; x < out.width; x += 7) {
        const std::uint8_t* p = out.at(x, out.height / 2);
        CHECK(p[0] < 120);
        CHECK(p[1] < 60);
        (p[0] > 50 ? light : dark)++;
    }
    CHECK(light > 10);
    CHECK(dark > 10);
    std::vector<float> sound;
    CHECK(renderer.mixAudio(70, sound).empty());
}

namespace {

/// Two shots of the color bars, cut at frame 60, the second arriving with `type` over 20 frames.
Project twoShots(const Project& base, TransitionType type) {
    Project project = base;
    Cut& cut = project.cuts.front();
    cut.overlays.clear();
    Clip second = cut.clips.front();
    second.id = "c2";
    second.sourceIn = Time::fromSeconds(1);
    second.timelineFrame = 60;
    second.transition = type == TransitionType::Cut ? Transition{} : Transition{type, 20};
    cut.clips.push_back(second);
    return project;
}

/// Mean difference per channel between two pictures of the same size, 0 to 255.
double difference(const media::Image& a, const media::Image& b) {
    REQUIRE(a.width == b.width);
    REQUIRE(a.height == b.height);
    double sum = 0.0;
    for (int y = 0; y < a.height; y += 3) {
        for (int x = 0; x < a.width; x += 3) {
            for (int c = 0; c < 3; ++c) sum += std::abs(a.at(x, y)[c] - b.at(x, y)[c]);
        }
    }
    return sum / (3.0 * ((a.width + 2) / 3) * ((a.height + 2) / 3));
}

}  // namespace

TEST_CASE("every transition changes the picture around its cut, and only there", "[render][transitions]") {
    Fixture f;
    f.brand.primary = {0, 200, 40, 255};  // a green no color bar has: an accent is easy to tell
    RenderOptions options = f.options("16x9-1080p");
    options.preset.width = 480;
    options.preset.height = 270;
    RenderReport report;
    const auto still = [&](TransitionType type, std::int64_t frame) {
        media::Image out;
        const std::string error = renderStill(twoShots(f.project, type), f.brand, options, frame, out, report);
        INFO(error);
        REQUIRE(error.empty());
        return out;
    };
    const auto green = [](const std::uint8_t* p) { return p[1] > 150 && p[0] < 60 && p[2] < 90; };
    const auto black = [](const std::uint8_t* p) { return p[0] < 20 && p[1] < 20 && p[2] < 20; };
    const auto white = [](const std::uint8_t* p) { return p[0] > 230 && p[1] > 230 && p[2] > 230; };

    const media::Image plain58 = still(TransitionType::Cut, 58), plain61 = still(TransitionType::Cut, 61);
    const media::Image plain40 = still(TransitionType::Cut, 40), plain80 = still(TransitionType::Cut, 80);
    for (int i = 1; i < kTransitionTypeCount; ++i) {
        const auto type = static_cast<TransitionType>(i);
        INFO(transitionLabel(type));
        // Near the cut, on one side or the other, it shows.
        const double change = std::max(difference(still(type, 58), plain58), difference(still(type, 61), plain61));
        CHECK(change > 6.0);
        // Well before and after it, nothing has changed.
        CHECK(difference(still(type, 40), plain40) < 0.5);
        CHECK(difference(still(type, 80), plain80) < 0.5);
    }

    // At the cut a shutter is closed: black from top to bottom.
    {
        const media::Image closed = still(TransitionType::Shutter, 60);
        CHECK(black(closed.at(240, 5)));
        CHECK(black(closed.at(240, 135)));
        CHECK(black(closed.at(240, 264)));
        // Half way in, bars cover the top and bottom, with the picture between them.
        const media::Image half = still(TransitionType::Shutter, 54);
        CHECK(black(half.at(240, 3)));
        CHECK(black(half.at(240, 266)));
        CHECK_FALSE(black(half.at(240, 135)));
    }
    // A color flash is the brand's accent; a dip to white is white.
    CHECK(green(still(TransitionType::ColorFlash, 60).at(240, 135)));
    CHECK(white(still(TransitionType::DipToWhite, 60).at(240, 135)));
    CHECK_FALSE(white(plain61.at(240, 135)));
    // Blinds close from the top band down, in the accent color, and cover everything at the cut.
    {
        const media::Image closing = still(TransitionType::Blinds, 53);
        CHECK(green(closing.at(240, 2)));        // the top of the first band
        CHECK_FALSE(green(closing.at(240, 268))); // the last band has hardly started
        const media::Image closed = still(TransitionType::Blinds, 60);
        for (int y = 2; y < 270; y += 22) CHECK(green(closed.at(240, y)));
    }
    // A strobe flickers: white on one frame, not on the next.
    {
        const bool a = white(still(TransitionType::Strobe, 58).at(240, 135));
        const bool b = white(still(TransitionType::Strobe, 59).at(240, 135));
        CHECK(a != b);
    }
    // Dropping in, the new shot is still above where it comes to rest.
    CHECK(difference(still(TransitionType::DropIn, 62), still(TransitionType::Cut, 62)) > 6.0);
}

TEST_CASE("an impact frame flashes and punches in on the hit, and leaves the rest of the shot as it was", "[render][impact]") {
    Fixture f;
    f.project.cuts.front().overlays.clear();
    RenderOptions options = f.options("16x9-1080p");
    options.preset.width = 480;
    options.preset.height = 270;
    RenderReport report;
    const auto still = [&](const Project& project, std::int64_t frame) {
        media::Image out;
        const std::string error = renderStill(project, f.brand, options, frame, out, report);
        INFO(error);
        REQUIRE(error.empty());
        return out;
    };
    Project hit = f.project;
    hit.cuts.front().clips.front().impact = ImpactFrame{true, 10, 6, 1.0};  // frozen 10..15, catching up 16..21
    REQUIRE(validateProject(hit).empty());
    const auto brightness = [](const media::Image& image) {
        double sum = 0;
        for (int y = 5; y < 270; y += 20) {
            for (int x = 5; x < 480; x += 20) sum += image.at(x, y)[0] + image.at(x, y)[1] + image.at(x, y)[2];
        }
        return sum;
    };
    // Before the hit nothing has changed.
    CHECK(difference(still(hit, 8), still(f.project, 8)) < 0.5);
    // On the hit: a flash, far brighter than the shot itself.
    CHECK(brightness(still(hit, 10)) > brightness(still(f.project, 10)) * 1.3);
    // The afterglow is light, not a gray veil: what is black stays black.
    {
        const media::Image glow = still(hit, 11);
        int darkest = 255;
        for (int y = 0; y < 270; ++y) {
            for (int x = 0; x < 480; ++x) darkest = std::min(darkest, std::max({int{glow.at(x, y)[0]}, int{glow.at(x, y)[1]}, int{glow.at(x, y)[2]}}));
        }
        const media::Image plain = still(f.project, 11);
        int plainDarkest = 255;
        for (int y = 0; y < 270; ++y) {
            for (int x = 0; x < 480; ++x) plainDarkest = std::min(plainDarkest, std::max({int{plain.at(x, y)[0]}, int{plain.at(x, y)[1]}, int{plain.at(x, y)[2]}}));
        }
        INFO("darkest " << darkest << ", without the hit " << plainDarkest);
        CHECK(darkest <= plainDarkest + 40);
    }
    // While it holds: the picture is punched in and shaken, so it differs from the plain shot.
    CHECK(difference(still(hit, 13), still(f.project, 13)) > 2.0);
    // Once it has caught up, the shot is exactly where it would have been.
    CHECK(difference(still(hit, 22), still(f.project, 22)) < 0.5);
    CHECK(difference(still(hit, 40), still(f.project, 40)) < 0.5);
}

TEST_CASE("words that are there when the video starts are whole on its first frame", "[render][hook]") {
    Fixture f;
    RenderOptions options = f.options("16x9-1080p");
    options.preset.width = 480;
    options.preset.height = 270;
    RenderReport report;
    const auto still = [&](const Project& project, std::int64_t frame) {
        media::Image out;
        const std::string error = renderStill(project, f.brand, options, frame, out, report);
        INFO(error);
        REQUIRE(error.empty());
        return out;
    };
    // The same callout from frame 0, and from frame 20 as any callout.
    Project hooked = f.project;
    Overlay& words = hooked.cuts.front().overlays.front();
    words.style = "callout";
    words.timelineFrame = 0;
    words.durationFrames = 50;
    Project bare = f.project;
    bare.cuts.front().overlays.clear();
    // On the first frame the words already change the picture as much as when they have settled.
    const double first = difference(still(hooked, 0), still(bare, 0));
    const double settled = difference(still(hooked, 30), still(bare, 30));
    CHECK(settled > 0.5);
    CHECK(first > settled * 0.9);
    // Small print too, which fades in when it starts later.
    Project small = hooked;
    small.cuts.front().overlays.front().style = "small";
    const double smallSettled = difference(still(small, 30), still(bare, 30));
    CHECK(smallSettled > 0.05);
    CHECK(difference(still(small, 0), still(bare, 0)) > smallSettled * 0.9);
    // And a picture (a watermark): whole from the first frame, fading in when it starts later.
    media::Image white(32, 32);
    std::fill(white.pixels.begin(), white.pixels.end(), std::uint8_t{255});
    REQUIRE(media::savePng(white, f.dir / "mark.png").empty());
    Project marked = bare;
    Overlay mark;
    mark.id = "mark";
    mark.kind = OverlayKind::Picture;
    mark.file = f.dir / "mark.png";
    mark.anchor = Anchor::Center;
    mark.durationFrames = 50;
    marked.cuts.front().overlays.push_back(mark);
    const double markSettled = difference(still(marked, 30), still(bare, 30));
    CHECK(markSettled > 0.5);
    CHECK(difference(still(marked, 0), still(bare, 0)) > markSettled * 0.9);
    marked.cuts.front().overlays.front().timelineFrame = 20;
    marked.cuts.front().overlays.front().durationFrames = 30;
    CHECK(difference(still(marked, 20), still(bare, 20)) < markSettled * 0.5);
    // A callout that starts later still arrives: it is barely there on its own first frame.
    Project later = hooked;
    later.cuts.front().overlays.front().timelineFrame = 20;
    later.cuts.front().overlays.front().durationFrames = 30;
    CHECK(difference(still(later, 20), still(bare, 20)) < settled * 0.5);
    // And one given an arrival by hand keeps it, even from the first frame.
    Project chosen = hooked;
    chosen.cuts.front().overlays.front().animation = TextAnimation::Rise;
    CHECK(difference(still(chosen, 0), still(bare, 0)) < settled * 0.5);
}

TEST_CASE("an edge trimmed off a capture stays hidden through a whip pan", "[render][transitions][trim]") {
    Fixture f;
    // The left 30 % is trimmed: the gray and the yellow bar are gone, the picture starts in the cyan one.
    f.project.sources.front().trim.left = 0.30;
    RenderOptions options = f.options("16x9-1080p");
    options.preset.width = 480;
    options.preset.height = 270;
    RenderReport report;
    // Yellow cannot be mixed from the bars that are left.
    const auto yellow = [](const media::Image& image) {
        int count = 0;
        for (int y = 0; y < image.height / 2; y += 2) {
            for (int x = 0; x < image.width; x += 2) {
                const std::uint8_t* p = image.at(x, y);
                count += p[0] > 120 && p[1] > 120 && p[2] < 80;
            }
        }
        return count;
    };
    // (Not the glitch: it pulls the color channels apart, which makes yellow of green beside magenta.)
    for (const TransitionType type : {TransitionType::Cut, TransitionType::WhipLeft, TransitionType::WhipRight, TransitionType::ZoomPunch, TransitionType::ZoomThrough}) {
        INFO(transitionLabel(type));
        for (std::int64_t frame = 48; frame < 72; frame += 2) {
            media::Image out;
            const std::string error = renderStill(twoShots(f.project, type), f.brand, options, frame, out, report);
            INFO(error << " at frame " << frame);
            REQUIRE(error.empty());
            CHECK(yellow(out) == 0);
        }
    }
}

TEST_CASE("no new transition or camera move ever shows an edge that was trimmed off", "[render][transitions][trim][camera]") {
    Fixture f;
    f.project.sources.front().trim.left = 0.30;  // the gray and the yellow bar
    RenderReport report;
    const auto yellow = [](const media::Image& image) {
        int count = 0;
        for (int y = 0; y < image.height / 2; y += 2) {
            for (int x = 0; x < image.width; x += 2) {
                const std::uint8_t* p = image.at(x, y);
                count += p[0] > 120 && p[1] > 120 && p[2] < 80;
            }
        }
        return count;
    };
    for (const char* preset : {"16x9-1080p", "9x16-1080p"}) {
        RenderOptions options = f.options(preset);
        options.preset.width /= 4;
        options.preset.height /= 4;
        const auto check = [&](const Project& project, std::int64_t frame) {
            media::Image out;
            const std::string error = renderStill(project, f.brand, options, frame, out, report);
            INFO(error << " at frame " << frame << " of " << preset);
            REQUIRE(error.empty());
            CHECK(yellow(out) == 0);
        };
        // (Not those that pull the colors apart or bring yellow light of their own.)
        for (const TransitionType type : {TransitionType::Spin, TransitionType::WarpSpeed, TransitionType::Pixelate, TransitionType::Swirl,
                                          TransitionType::SeamlessSlide, TransitionType::Shatter, TransitionType::TvOff}) {
            INFO(transitionLabel(type));
            for (const std::int64_t frame : {52, 57, 59, 60, 62, 67}) check(twoShots(f.project, type), frame);
        }
        for (int m = 1; m < kCameraMoveCount; ++m) {
            INFO(cameraMoveLabel(static_cast<CameraMove>(m)));
            Project project = f.project;
            project.cuts.front().overlays.clear();
            Clip& clip = project.cuts.front().clips.front();
            clip.camera = {static_cast<CameraMove>(m), 2.0};
            clip.framing["1:1"].centerX = 0.0;  // the hero right at the trimmed edge
            for (const std::int64_t frame : {0, 20, 40, 59}) check(project, frame);
        }
    }
}

TEST_CASE("every camera move and shot effect is seen, in widescreen too, and only on its own shot", "[render][camera]") {
    Fixture f;
    RenderOptions options = f.options("16x9-1080p");
    options.preset.width = 480;
    options.preset.height = 270;
    RenderReport report;
    const auto still = [&](Camera camera, ShotLook look, std::int64_t frame) {
        Project project = twoShots(f.project, TransitionType::Cut);
        Clip& clip = project.cuts.front().clips.front();
        clip.camera = camera;
        clip.look = look;
        clip.hitFrame = 20;
        media::Image out;
        const std::string error = renderStill(project, f.brand, options, frame, out, report);
        INFO(error);
        REQUIRE(error.empty());
        return out;
    };
    const auto most = [&](Camera camera, ShotLook look) {
        double change = 0.0;
        for (const std::int64_t frame : {2, 24, 30, 55}) change = std::max(change, difference(still(camera, look, frame), still({}, {}, frame)));
        CHECK(difference(still(camera, look, 75), still({}, {}, 75)) < 0.5);
        return change;
    };
    for (int m = 1; m < kCameraMoveCount; ++m) {
        INFO(cameraMoveLabel(static_cast<CameraMove>(m)));
        CHECK(most({static_cast<CameraMove>(m), 1.0}, {}) > 1.5);
    }
    for (int e = 1; e < kShotEffectCount; ++e) {
        INFO(shotEffectLabel(static_cast<ShotEffect>(e)));
        CHECK(most({}, {static_cast<ShotEffect>(e), 1.0}) > 0.8);
    }
}

TEST_CASE("the studio card in a tall frame has its blurred picture behind it, not black", "[render][card]") {
    Fixture f;
    // A full picture for a logo, in the capture's shape: in 9:16 it is a band across the middle.
    media::Image magenta(64, 36);
    for (std::size_t i = 0; i < magenta.pixels.size(); i += 4) {
        magenta.pixels[i] = 255, magenta.pixels[i + 1] = 0, magenta.pixels[i + 2] = 255, magenta.pixels[i + 3] = 255;
    }
    REQUIRE(media::savePng(magenta, f.dir / "logo.png").empty());
    f.brand.studioLogo = f.dir / "logo.png";
    Cut& cut = f.project.cuts.front();
    cut.overlays.clear();
    Overlay card;
    card.id = "studio";
    card.kind = OverlayKind::StudioCard;
    card.timelineFrame = 0;
    card.durationFrames = 40;
    cut.overlays.push_back(card);
    RenderOptions options = f.options("9x16-1080p");
    media::Image out;
    RenderReport report;
    // The shot under the card is a blurred fit too: the frame's one blur must be the card's.
    REQUIRE(renderStill(f.project, f.brand, options, 10, out, report).empty());
    for (const int y : {120, 300, 1620, 1800}) {
        const std::uint8_t* p = out.at(540, y);
        INFO("row " << y << ": " << int(p[0]) << " " << int(p[1]) << " " << int(p[2]));
        CHECK(p[0] > 40);   // magenta, darkened
        CHECK(p[2] > 40);
        CHECK(p[1] < 30);
    }
    // After the card the shot is drawn as ever.
    media::Image after, bare;
    REQUIRE(renderStill(f.project, f.brand, options, 50, after, report).empty());
    cut.overlays.clear();
    REQUIRE(renderStill(f.project, f.brand, options, 50, bare, report).empty());
    CHECK(difference(after, bare) < 0.5);
}

TEST_CASE("a long song credit and long link labels are set smaller, not run off the frame or into each other", "[render][fit]") {
    Fixture f;
    f.project.music = fs::path(TBR_SOURCE_DIR) / "tests" / "data" / "stereo_then_mono_44k.mp3";
    f.project.cuts.front().overlays.clear();
    f.project.cuts.front().clips.front().durationFrames = 120;
    Project bare = f.project;
    bare.musicCredit.show = false;
    f.project.musicCredit.title = "We're Comin' For Ya (Blood Rage Extended Mix)";
    f.project.musicCredit.artist = "Squashed Bug Games feat. The Titans Orchestra";
    f.project.musicCredit.album = "Titans: Blood Rage - Original Game Soundtrack";
    RenderReport report;
    for (const char* preset : {"9x16-1080p", "1x1-1080p", "4x5-1080p", "16x9-1080p"}) {
        INFO(preset);
        const RenderOptions options = f.options(preset);
        media::Image with, without;
        REQUIRE(renderStill(f.project, f.brand, options, 80, with, report).empty());
        REQUIRE(renderStill(bare, f.brand, options, 80, without, report).empty());
        CHECK(difference(with, without) > 0.05);  // the credit is there
        // Nothing of it, plate included, in the last fiftieth of the width.
        int touched = 0;
        for (int y = 0; y < with.height; ++y) {
            for (int x = with.width - with.width / 50; x < with.width; ++x) {
                for (int c = 0; c < 3; ++c) touched += std::abs(with.at(x, y)[c] - without.at(x, y)[c]) > 3;
            }
        }
        CHECK(touched == 0);
    }
    // Two QR links with long labels, in the square frame where the codes are closest together.
    Project linked = bare;
    linked.links = {{"Wishlist on Steam today", "https://store.steampowered.com/app/1234567", true},
                    {"Join the Discord server", "https://discord.gg/squashedbuggames", true}};
    Project shortly = linked;
    shortly.links[0].label = "A";
    shortly.links[1].label = "B";
    const RenderOptions square = f.options("1x1-1080p");
    const std::int64_t last = linked.cuts.front().totalFrames() - 1;
    media::Image longLabels, shortLabels;
    REQUIRE(renderStill(linked, f.brand, square, last, longLabels, report).empty());
    REQUIRE(renderStill(shortly, f.brand, square, last, shortLabels, report).empty());
    // The columns the labels change: two groups with clear space between them.
    std::vector<bool> changed(static_cast<std::size_t>(longLabels.width), false);
    for (int y = 0; y < longLabels.height; ++y) {
        for (int x = 0; x < longLabels.width; ++x) {
            if (std::abs(longLabels.at(x, y)[0] - shortLabels.at(x, y)[0]) > 24) changed[static_cast<std::size_t>(x)] = true;
        }
    }
    const auto first = std::find(changed.begin(), changed.end(), true), end = std::find(changed.rbegin(), changed.rend(), true).base();
    REQUIRE(first != changed.end());
    int widestGap = 0, run = 0;
    for (auto it = first; it != end; ++it) {
        run = *it ? 0 : run + 1;
        widestGap = std::max(widestGap, run);
    }
    INFO("labels span " << (end - first) << " columns, widest gap " << widestGap);
    CHECK(widestGap >= 18);  // wider than any space between letters or words
}

TEST_CASE("a later song is credited as it takes over, clear of a callout on screen with it", "[render][credit]") {
    Fixture f;
    f.project.music = fs::path(TBR_SOURCE_DIR) / "tests" / "data" / "stereo_then_mono_44k.mp3";
    f.project.moreMusic = {f.project.music};
    f.project.moreCredits = {{true, "Second Song", "Its Artist", ""}};
    f.project.musicCredit = {true, "First Song", "The Artist", "The Album"};
    Cut& cut = f.project.cuts.front();
    cut.overlays.clear();
    cut.clips.front().durationFrames = 600;
    f.project.musicPlan = {{0, Time{}, Time{}, Time::fromSeconds(6)}, {1, Time{}, Time::fromSeconds(6), Time::fromSeconds(6)}};
    cut.timing.musicPlan = f.project.musicPlan;
    Project silent = f.project;
    silent.musicCredit.show = false;
    RenderReport report;
    for (const char* preset : {"9x16-1080p", "16x9-1080p"}) {
        INFO(preset);
        const RenderOptions options = f.options(preset);
        // The rows of the frame with lettering in `a` that `b` has not, as first and
        // last. (Lettering is brighter than the picture; the plate behind it darkens.)
        const auto rows = [&](const Project& a, const Project& b, std::int64_t frame) {
            media::Image one, two;
            REQUIRE(renderStill(a, f.brand, options, frame, one, report).empty());
            REQUIRE(renderStill(b, f.brand, options, frame, two, report).empty());
            std::pair<int, int> found{-1, -1};
            for (int y = 0; y < one.height; ++y) {
                int touched = 0;
                for (int x = 0; x < one.width; ++x) touched += one.at(x, y)[1] - two.at(x, y)[1] > 90;
                if (touched > 4) found = {found.first < 0 ? y : found.first, y};
            }
            return found;
        };
        const std::int64_t change = f.project.frameRate.indexAt(Time::fromSeconds(6));
        CHECK(rows(f.project, silent, change - 5).first < 0);       // the first one's is over
        const auto alone = rows(f.project, silent, change + 90);
        REQUIRE(alone.first >= 0);
        // With a callout on screen the credit is above it, and still whole.
        Overlay callout;
        callout.id = "callout1";
        callout.text = "SWEET METAL";
        callout.style = "callout";
        callout.anchor = Anchor::Bottom;
        callout.timelineFrame = change + 20;
        callout.durationFrames = 120;
        Project both = f.project, words = silent;
        both.cuts.front().overlays.push_back(callout);
        words.cuts.front().overlays.push_back(callout);
        const auto wordRows = rows(words, silent, change + 90), lifted = rows(both, words, change + 90);
        REQUIRE(wordRows.first >= 0);
        REQUIRE(lifted.first >= 0);
        CHECK(lifted.second < wordRows.first);
        // No line of it is lost. (Over the gray parts of the picture lettering stands
        // out a little less, hence the few rows; a line is about 30.)
        CHECK(std::abs((lifted.second - lifted.first) - (alone.second - alone.first)) <= 14);
    }
}

TEST_CASE("the renderer tells where each text is, for clicking it", "[gpu][render][textcards]") {
    Fixture f;
    Project project = f.project;
    Overlay words;
    words.id = "callout1";
    words.text = "CLICK ME";
    words.anchor = Anchor::Bottom;
    words.timelineFrame = 0;
    words.durationFrames = 40;
    project.cuts.front().overlays = {words};
    CutRenderer renderer(project, f.brand, f.options("16x9-1080p"));
    REQUIRE(renderer.prepare().empty());
    media::Image out;
    REQUIRE(renderer.drawFrame(20, out).empty());
    REQUIRE(renderer.shownTexts().size() == 1);
    const CutRenderer::ShownText shown = renderer.shownTexts().front();
    CHECK(shown.id == "callout1");
    CHECK(shown.left > 0.1f);
    CHECK(shown.right < 0.9f);
    CHECK(shown.right > shown.left + 0.1f);
    CHECK(shown.top > 0.6f);
    CHECK(shown.bottom <= 1.0f);
    CHECK(shown.bottom > shown.top);
    REQUIRE(renderer.drawFrame(50, out).empty());  // after it
    CHECK(renderer.shownTexts().empty());
}
