#include "render/ThumbnailMaker.hpp"

#include "media/ImageFile.hpp"
#include "media/TestPattern.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <set>

using namespace tbr;
namespace fs = std::filesystem;

namespace {

struct Studio {
    fs::path dir = fs::temp_directory_path() / ("tbr_thumbs_" + std::to_string(std::rand()));
    Project project;
    BrandConfig brand;
    explicit Studio(int clips) {
        fs::create_directories(dir);
        const BrandLoadResult loaded = loadBrandConfig(fs::path(TBR_SOURCE_DIR) / "config" / "brand_config.json");
        REQUIRE(loaded.ok());
        brand = *loaded.config;
        media::MovieSettings source;
        source.width = 640;
        source.height = 360;
        source.speed = media::EncodeSpeed::Draft;
        REQUIRE(media::writeTestPattern(dir / "bars.mp4", source, 2).empty());
        project.sources.push_back({"bars", dir / "bars.mp4", false, 1.0, ColorOverride::Auto, RangeOverride::Auto, {}, {}, {}, {}});
        Cut cut;
        cut.id = "main";
        for (int i = 0; i < clips; ++i) {
            Clip clip;
            clip.id = "c" + std::to_string(i);
            clip.source = "bars";
            clip.timelineFrame = i * 20;
            clip.durationFrames = 20;
            clip.hitFrame = i % 2 == 0 ? 8 : -1;
            cut.clips.push_back(clip);
        }
        // Over the picture in the video, never on a thumbnail.
        Overlay text;
        text.id = "t";
        text.text = "NOT ON A THUMBNAIL";
        text.durationFrames = clips * 20;
        cut.overlays.push_back(text);
        project.cuts.push_back(cut);
    }
    ~Studio() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

}  // namespace

TEST_CASE("a set has every design for every place, at the size it needs there", "[thumbnail]") {
    Studio s(3);
    ThumbnailOptions options;
    options.folder = s.dir / "set";
    double last = 0;
    options.progress = [&](double done) {
        CHECK(done >= last);
        last = done;
        return true;
    };
    const ThumbnailSet made = makeThumbnails(s.project, s.brand, options);
    INFO(made.error);
    REQUIRE(made.error.empty());
    CHECK(last == 1.0);
    REQUIRE(made.files.size() == thumbnailPlaces().size() * 7);
    std::set<std::string> pairs;
    for (const ThumbnailFile& file : made.files) {
        CAPTURE(file.file.filename().string());
        pairs.insert(file.place + file.design);
        CHECK(fs::file_size(file.file) < 50u * 1024u * 1024u);  // YouTube's limit
        if (file.design != "close-up" && file.design != "box-art") continue;
        std::string error;
        const media::Image picture = media::loadImage(file.file, error);
        for (const ThumbnailPlace& place : thumbnailPlaces()) {
            if (file.place != place.id) continue;
            CHECK(picture.width * place.height == picture.height * place.width);
            CHECK(picture.width >= std::min(place.width, 1920));
        }
    }
    CHECK(pairs.size() == made.files.size());
}

TEST_CASE("a video of one shot, a chosen frame and a later set all make thumbnails", "[thumbnail]") {
    Studio s(1);
    ThumbnailOptions options;
    options.folder = s.dir / "one";
    options.places = {"square"};
    CHECK(makeThumbnails(s.project, s.brand, options).files.size() == 7);
    options.set = 7;
    CHECK(makeThumbnails(s.project, s.brand, options).files.size() == 7);
    options.frame = 19;
    CHECK(makeThumbnails(s.project, s.brand, options).files.size() == 7);
}

TEST_CASE("the words typed for the project are on its thumbnails", "[thumbnail]") {
    Studio s(1);
    ThumbnailOptions options;
    options.places = {"square"};
    options.frame = 5;
    options.folder = s.dir / "brand";
    const ThumbnailSet automatic = makeThumbnails(s.project, s.brand, options);
    s.project.thumbnailWords = "ZZZ";
    options.folder = s.dir / "typed";
    const ThumbnailSet typed = makeThumbnails(s.project, s.brand, options);
    s.project.cuts[0].overlays.clear();
    options.folder = s.dir / "bare";
    const ThumbnailSet bare = makeThumbnails(s.project, s.brand, options);
    REQUIRE((automatic.files.size() == 7 && typed.files.size() == 7 && bare.files.size() == 7));
    std::string error;
    const auto load = [&](const ThumbnailSet& set, std::size_t i) { return media::loadImage(set.files[i].file, error).pixels; };
    CHECK(load(automatic, 0) != load(typed, 0));
    CHECK(load(automatic, 1) == load(typed, 1));  // the close-up has no words
    CHECK(load(bare, 0) == load(typed, 0));       // and the video's own text is on none
    CHECK(load(bare, 1) == load(typed, 1));
}

TEST_CASE("thumbnails that cannot be made say why", "[thumbnail]") {
    Studio s(1);
    ThumbnailOptions options;
    options.folder = s.dir / "no";
    options.frame = 20;
    CHECK_FALSE(makeThumbnails(s.project, s.brand, options).error.empty());
    options.frame = -1;
    options.cutId = "other";
    CHECK_FALSE(makeThumbnails(s.project, s.brand, options).error.empty());
    options.cutId.clear();
    options.places = {"myspace"};
    CHECK_FALSE(makeThumbnails(s.project, s.brand, options).error.empty());
    options.places.clear();
    options.progress = [](double) { return false; };
    CHECK(makeThumbnails(s.project, s.brand, options).error == "canceled");
    options.progress = {};
    s.project.sources[0].file = s.dir / "gone.mp4";
    CHECK_FALSE(makeThumbnails(s.project, s.brand, options).error.empty());
    s.project.cuts[0].clips.clear();
    CHECK_FALSE(makeThumbnails(s.project, s.brand, options).error.empty());
}
