// End-to-end: a project in, finished pictures and a finished movie out.

#include "media/MediaInfo.hpp"
#include "media/TestPattern.hpp"
#include "render/ProjectRenderer.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cstdlib>
#include <filesystem>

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

        project.sources.push_back({"bars", dir / "bars.mp4", false, 1.0, ColorOverride::Auto, RangeOverride::Auto, {}, {}});
        Cut cut;
        cut.id = "main";
        Clip clip;
        clip.id = "c1";
        clip.source = "bars";
        clip.durationFrames = 60;
        clip.framing["9:16"] = Framing{FramingMode::BlurFit, 0.5, 0.5, 1.0};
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
