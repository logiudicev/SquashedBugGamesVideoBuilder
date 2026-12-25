#include "render/ThumbnailMaker.hpp"

#include "media/ImageFile.hpp"
#include "media/TestPattern.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <fstream>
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

TEST_CASE("another set of a short video is made of other moments", "[thumbnail]") {
    // Two shots only: once, every set of such a video was the same.
    Studio s(2);
    ThumbnailOptions options;
    options.places = {"square"};
    std::set<std::vector<std::uint8_t>> closeUps;
    std::set<std::vector<std::int64_t>> used;
    for (int set = 0; set < 3; ++set) {
        options.set = set;
        options.folder = s.dir / ("set" + std::to_string(set));
        const ThumbnailSet made = makeThumbnails(s.project, s.brand, options);
        INFO(made.error);
        REQUIRE(made.files.size() == 7);
        std::string error;
        closeUps.insert(media::loadImage(made.files[1].file, error).pixels);
        const ThumbnailAlbum album = loadThumbnailAlbum(options.folder, error);
        REQUIRE(error.empty());
        CHECK(album.set == set);
        std::vector<std::int64_t> frames;
        for (const ThumbnailPicture& picture : album.pictures) {
            if (picture.design != "box-art") frames.push_back(album.moments.at(static_cast<std::size_t>(picture.moment[0])).frame);
        }
        used.insert(frames);
    }
    CHECK(closeUps.size() == 3);
    CHECK(used.size() == 3);
}

TEST_CASE("a set keeps its moments, and what is changed on a picture is saved and drawn again", "[thumbnail]") {
    Studio s(2);
    ThumbnailOptions options;
    options.places = {"square"};
    options.folder = s.dir / "set";
    REQUIRE(makeThumbnails(s.project, s.brand, options).error.empty());
    std::string error;
    ThumbnailAlbum album = loadThumbnailAlbum(options.folder, error);
    REQUIRE(error.empty());
    REQUIRE(album.pictures.size() == 7);
    CHECK(album.moments.size() >= 2);
    for (const ThumbnailMoment& moment : album.moments) CHECK(fs::exists(moment.file));
    ThumbnailPicture* circle = nullptr;
    for (ThumbnailPicture& picture : album.pictures) {
        if (picture.design == "clickbait-circle") circle = &picture;
    }
    REQUIRE(circle);
    const auto pixels = [&] { return media::loadImage(circle->file, error).pixels; };
    const auto automatic = pixels();
    circle->edit.circle = {-0.2f, 0.1f};
    circle->edit.zoom[0] = 1.5f;
    circle->edit.showArrow = false;
    circle->words = "MY OWN\nWORDS";
    circle->ownWords = true;
    circle->moment[0] = 1;
    REQUIRE(redrawThumbnail(album, *circle, s.brand).empty());
    CHECK(pixels() != automatic);
    REQUIRE(saveThumbnailAlbum(album).empty());

    const ThumbnailAlbum again = loadThumbnailAlbum(options.folder, error);
    REQUIRE(again.pictures.size() == 7);
    for (std::size_t i = 0; i < 7; ++i) {
        CHECK(again.pictures[i].file == album.pictures[i].file);
        CHECK(again.pictures[i].edit == album.pictures[i].edit);
        CHECK(again.pictures[i].words == album.pictures[i].words);
        CHECK(again.pictures[i].ownWords == album.pictures[i].ownWords);
        CHECK(again.pictures[i].moment[0] == album.pictures[i].moment[0]);
        CHECK(again.pictures[i].moment[1] == album.pictures[i].moment[1]);
    }

    // A list somebody broke, or one that points out of its folder, does no harm.
    const auto write = [&](const std::string& text) { std::ofstream(options.folder / "thumbnails.json", std::ios::binary) << text; };
    write("{ not json");
    CHECK(loadThumbnailAlbum(options.folder, error).pictures.empty());
    CHECK_FALSE(error.empty());
    write(R"({"moments":[{"file":"../../secret.jpg","x":9}],"pictures":[{"file":"../out.jpg","place":"square","design":"big-hit"},
        {"file":"a.jpg","place":"square","design":"nonsense"},{"file":"b.jpg","place":"square","design":"big-hit","moments":[99,"x"],"edit":{"zoom":1e9,"words_x":"no"}}]})");
    const ThumbnailAlbum odd = loadThumbnailAlbum(options.folder, error);
    CHECK(error.empty());
    REQUIRE(odd.pictures.size() == 1);
    CHECK(odd.pictures[0].moment[0] == 0);
    CHECK(odd.pictures[0].edit.zoom[0] == 4.0f);
    CHECK(odd.moments.at(0).file.empty());
    CHECK_FALSE(redrawThumbnail(odd, odd.pictures[0], s.brand).empty());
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
