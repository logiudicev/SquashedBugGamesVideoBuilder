#include "graphics/Thumbnail.hpp"

#include "core/EditSession.hpp"
#include "core/Project.hpp"
#include "media/ImageFile.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdlib>
#include <filesystem>

using namespace tbr;
using namespace tbr::graphics;
namespace fs = std::filesystem;

namespace {

BrandConfig shippedBrand() {
    const BrandLoadResult loaded = loadBrandConfig(fs::path(TBR_SOURCE_DIR) / "config" / "brand_config.json");
    REQUIRE(loaded.ok());
    return *loaded.config;
}

void fill(media::Image& image, int x0, int y0, int x1, int y1, int r, int g, int b) {
    for (int y = std::max(0, y0); y < std::min(image.height, y1); ++y) {
        for (int x = std::max(0, x0); x < std::min(image.width, x1); ++x) {
            std::uint8_t* p = image.at(x, y);
            p[0] = static_cast<std::uint8_t>(r), p[1] = static_cast<std::uint8_t>(g), p[2] = static_cast<std::uint8_t>(b), p[3] = 255;
        }
    }
}

/// A gray street with a health bar along the top and a fighter in blue checks.
media::Image scene(int width, int height, double fighterX, bool hud = true) {
    media::Image image(width, height);
    fill(image, 0, 0, width, height, 90, 88, 84);
    if (hud) fill(image, 0, 0, width / 2, height / 10, 255, 0, 255);
    const int cx = static_cast<int>(fighterX * width), w = width / 14, cell = std::max(2, width / 80);
    for (int y = height * 4 / 10; y < height * 8 / 10; y += cell) {
        for (int x = cx - w; x < cx + w; x += cell) {
            const bool light = ((x / cell) + (y / cell)) % 2 == 0;
            fill(image, x, y, x + cell, y + cell, light ? 60 : 20, light ? 120 : 40, light ? 230 : 90);
        }
    }
    return image;
}

/// Where the blue fighter is in a finished thumbnail, 0 to 1 across; below 0 when nowhere.
double fighterAcross(const media::Image& image, int y0, int y1) {
    double sum = 0, count = 0;
    for (int y = y0; y < y1; y += 2) {
        for (int x = 0; x < image.width; x += 2) {
            const std::uint8_t* p = image.at(x, y);
            if (p[2] > p[0] + 50 && p[2] > p[1] + 25) sum += x, count += 1;
        }
    }
    return count < 20 ? -1.0 : sum / count / image.width;
}

bool hasHud(const media::Image& image) {
    for (int y = 0; y < image.height; ++y) {
        for (int x = 0; x < image.width; ++x) {
            const std::uint8_t* p = image.at(x, y);
            if (p[0] > p[1] + 90 && p[2] > p[1] + 90) return true;
        }
    }
    return false;
}

struct Box {
    int left = 1 << 30, top = 1 << 30, right = -1, bottom = -1;
};
/// Where words were drawn: pixels of the same picture with and without them that differ strongly.
Box wordsBox(const media::Image& with, const media::Image& without) {
    Box box;
    for (int y = 0; y < with.height; ++y) {
        for (int x = 0; x < with.width; ++x) {
            const std::uint8_t* p = with.at(x, y);
            const std::uint8_t* q = without.at(x, y);
            const bool white = p[0] > 245 && p[1] > 245 && p[2] > 245 && q[0] < 200;
            if (white) box.left = std::min(box.left, x), box.right = std::max(box.right, x), box.top = std::min(box.top, y), box.bottom = std::max(box.bottom, y);
        }
    }
    return box;
}

}  // namespace

TEST_CASE("the frame judge likes a sharp, lit fighter better than a dark, burnt out or empty frame", "[thumbnail]") {
    const media::Image good = scene(640, 360, 0.5);
    media::Image dark = good, burnt = good, empty(640, 360);
    for (std::size_t i = 0; i < dark.pixels.size(); ++i) {
        if (i % 4 == 3) continue;
        dark.pixels[i] = static_cast<std::uint8_t>(dark.pixels[i] / 12);
        burnt.pixels[i] = static_cast<std::uint8_t>(std::min(255, burnt.pixels[i] + 220));
    }
    fill(empty, 0, 0, 640, 360, 90, 88, 84);
    const double score = judgeFrame(good, 0.5f, 0.6f);
    CHECK(score > judgeFrame(dark, 0.5f, 0.6f) + 0.15);
    CHECK(score > judgeFrame(burnt, 0.5f, 0.6f) + 0.15);
    CHECK(score > judgeFrame(empty, 0.5f, 0.6f) + 0.25);
    CHECK(judgeFrame({}, 0.5f, 0.5f) == 0.0);
}

TEST_CASE("the place of the action is found where something moves", "[thumbnail]") {
    float x = 0, y = 0;
    const double moves = findFocus(scene(640, 360, 0.70), scene(640, 360, 0.73), -1.0f, x, y);
    CHECK(moves > 0.0);
    CHECK(std::fabs(x - 0.715f) < 0.05f);
    CHECK(y > 0.45f);
    // Nothing moves: where the edit says the hero is.
    CHECK(findFocus(scene(640, 360, 0.3), scene(640, 360, 0.3), 0.3f, x, y) == 0.0);
    CHECK(x == 0.3f);
}

TEST_CASE("every thumbnail design comes in every shape, with the fighter in it and the health bar not", "[thumbnail]") {
    const BrandConfig brand = shippedBrand();
    for (const double at : {0.12, 0.5, 0.88}) {
        const ThumbnailShot shot{scene(1280, 720, at), static_cast<float>(at), 0.6f};
        const std::vector<ThumbnailShot> shots{shot, shot};
        for (const ThumbnailDesign design : kThumbnailDesigns) {
            for (const auto& [width, height] : {std::pair{640, 360}, std::pair{270, 480}, std::pair{360, 450}, std::pair{360, 360}}) {
                CAPTURE(at, thumbnailDesignId(design), width, height);
                std::string error;
                const media::Image image = composeThumbnail(design, shots, "", brand, width, height, error);
                REQUIRE(error.empty());
                REQUIRE(image.width == width);
                REQUIRE(image.height == height);
                CHECK(fighterAcross(image, 0, height) >= 0.0);
                CHECK_FALSE(hasHud(image));
            }
        }
    }
}

TEST_CASE("words on a thumbnail stay inside the frame and off the fighter", "[thumbnail]") {
    const BrandConfig brand = shippedBrand();
    for (const double at : {0.3, 0.7}) {
        for (const char* words : {"BRUTAL 2.5D COMBAT", "NO", "ONE\nPUNCH", "A REALLY RATHER LONG LINE OF WORDS THAT NOBODY SHOULD EVER PUT THERE BUT SOMEBODY WILL"}) {
            const std::vector<ThumbnailShot> shots{{scene(1280, 720, at), static_cast<float>(at), 0.6f}};
            CAPTURE(at, words);
            std::string error;
            const media::Image with = composeThumbnail(ThumbnailDesign::BigHit, shots, words, brand, 640, 360, error);
            REQUIRE(error.empty());
            media::Image black(640, 360);
            const Box box = wordsBox(with, black);
            REQUIRE(box.right > box.left);
            CHECK(box.left > 640 * 0.03);
            CHECK(box.right < 640 * 0.97);
            CHECK(box.top > 360 * 0.03);
            CHECK(box.bottom < 360 * 0.95);
            const double fighter = fighterAcross(with, 0, 360) * 640;
            CHECK((fighter < box.left || fighter > box.right));
        }
        // Tall: inside the part a profile's 3:4 grid shows, and above the app's own buttons.
        const std::vector<ThumbnailShot> shots{{scene(1280, 720, at), static_cast<float>(at), 0.6f}};
        for (const ThumbnailDesign design : {ThumbnailDesign::BigHit, ThumbnailDesign::WholeFight}) {
            std::string error;
            const media::Image with = composeThumbnail(design, shots, "TITANS BLOOD RAGE", brand, 540, 960, error);
            const Box box = wordsBox(with, media::Image(540, 960));
            CAPTURE(at, thumbnailDesignId(design));
            CHECK(box.top >= 960 / 8);
            CHECK(box.bottom <= 960 * 7 / 8);
            CHECK(box.left > 10);
            CHECK(box.right < 530);
        }
    }
}

TEST_CASE("a thumbnail explains what it cannot do", "[thumbnail]") {
    const BrandConfig brand = shippedBrand();
    std::string error;
    CHECK(composeThumbnail(ThumbnailDesign::BigHit, {}, "X", brand, 640, 360, error).empty());
    CHECK_FALSE(error.empty());
    const std::vector<ThumbnailShot> one{{scene(320, 180, 0.5), 0.5f, 0.6f}};
    CHECK(composeThumbnail(ThumbnailDesign::TwoMoments, one, "X", brand, 640, 360, error).empty());
    CHECK_FALSE(error.empty());
    CHECK(composeThumbnail(ThumbnailDesign::BigHit, one, "X", brand, 20, 20, error).empty());
    CHECK_FALSE(error.empty());
}

TEST_CASE("the clickbait ones point at the fighter, and every set has other words", "[thumbnail]") {
    const BrandConfig brand = shippedBrand();
    for (const double at : {0.1, 0.35, 0.65, 0.9}) {
        for (const ThumbnailDesign design : {ThumbnailDesign::ClickbaitCircle, ThumbnailDesign::ClickbaitZoom}) {
            for (const auto& [width, height] : {std::pair{640, 360}, std::pair{270, 480}, std::pair{360, 450}, std::pair{360, 360}}) {
                CAPTURE(at, thumbnailDesignId(design), width, height);
                const std::vector<ThumbnailShot> shots{{scene(1280, 720, at), static_cast<float>(at), 0.6f}};
                std::string error;
                const media::Image image = composeThumbnail(design, shots, clickbaitWords(0), brand, width, height, error);
                REQUIRE(error.empty());
                int red = 0, yellow = 0, edge = 0;
                for (int y = 0; y < height; ++y) {
                    for (int x = 0; x < width; ++x) {
                        const std::uint8_t* p = image.at(x, y);
                        red += p[0] > 230 && p[1] < 60 && p[2] < 60;
                        const bool word = p[0] > 230 && p[1] > 200 && p[2] < 60;
                        yellow += word;
                        edge += word && (x < 2 || y < 2 || x > width - 3 || y > height - 3);
                    }
                }
                CHECK(red > width * height / 100);
                CHECK(yellow > width * height / 100);
                CHECK(edge == 0);  // no letter is cut off
                CHECK(fighterAcross(image, 0, height) >= 0.0);
            }
        }
    }
    CHECK(clickbaitWords(0) != clickbaitWords(1));
    CHECK_FALSE(clickbaitWords(1000001).empty());
    CHECK_FALSE(clickbaitWords(-3).empty());
}

TEST_CASE("each part of a thumbnail goes where it is dragged, and nothing else moves", "[thumbnail][edit]") {
    const BrandConfig brand = shippedBrand();
    for (const auto& [width, height] : {std::pair{640, 360}, std::pair{270, 480}, std::pair{360, 360}}) {
        for (const ThumbnailDesign design : kThumbnailDesigns) {
            CAPTURE(thumbnailDesignId(design), width, height);
            const std::vector<ThumbnailShot> shots{{scene(1280, 720, 0.6), 0.6f, 0.6f}, {scene(1280, 720, 0.3), 0.3f, 0.6f}};
            const auto draw = [&, w = width, h = height](const ThumbnailEdit& edit, ThumbnailHandles& handles) {
                std::string error;
                const media::Image image = composeThumbnail(design, shots, "OH NO", brand, w, h, error, edit, &handles);
                REQUIRE(error.empty());
                return image;
            };
            using Part = ThumbnailHandles::Part;
            const auto same = [](const Part& a, const Part& b) {
                return a.shown == b.shown && std::fabs(a.x - b.x) < 1e-4f && std::fabs(a.y - b.y) < 1e-4f && std::fabs(a.halfWidth - b.halfWidth) < 1e-4f;
            };
            const auto moved = [](const Part& a, const Part& b) { return std::fabs(a.x + 0.05f - b.x) < 1e-4f && std::fabs(a.y - 0.04f - b.y) < 1e-4f; };
            ThumbnailHandles before, after;
            const media::Image plain = draw({}, before);
            CHECK(before.words.shown == (design != ThumbnailDesign::CloseUp));
            CHECK(before.circle.shown == (design == ThumbnailDesign::ClickbaitCircle || design == ThumbnailDesign::ClickbaitZoom));
            CHECK(before.spot.shown == (design == ThumbnailDesign::ClickbaitZoom));
            CHECK(before.arrow.shown == (design == ThumbnailDesign::ClickbaitCircle));

            struct Handle {
                ThumbnailEdit::Shift ThumbnailEdit::* shift;
                Part ThumbnailHandles::* part;
            };
            const Handle handles[] = {{&ThumbnailEdit::words, &ThumbnailHandles::words}, {&ThumbnailEdit::circle, &ThumbnailHandles::circle},
                                      {&ThumbnailEdit::spot, &ThumbnailHandles::spot}, {&ThumbnailEdit::arrow, &ThumbnailHandles::arrow}};
            for (const Handle& handle : handles) {
                if (!(before.*handle.part).shown) continue;
                ThumbnailEdit edit;
                edit.*handle.shift = {0.05f, -0.04f};
                CHECK(draw(edit, after).pixels != plain.pixels);
                for (const Handle& other : handles) {
                    if (&other == &handle) CHECK(moved(before.*other.part, after.*other.part));
                    else CHECK(same(before.*other.part, after.*other.part));
                }
            }
            // The picture under them, and its light, move none of them either.
            for (int kind = 0; kind < 4; ++kind) {
                ThumbnailEdit edit;
                if (kind == 0) edit.zoom[0] = 1.8f;
                if (kind == 1) edit.zoom[0] = 1.8f, edit.picture[0] = {0.1f, 0.0f};
                if (kind == 2) edit.brightness = -0.5f;
                if (kind == 3) edit.color = 0.2f;
                CAPTURE(kind);
                CHECK(draw(edit, after).pixels != plain.pixels);
                CHECK((same(before.words, after.words) && same(before.circle, after.circle) && same(before.spot, after.spot) && same(before.arrow, after.arrow)));
            }
        }
    }
}

TEST_CASE("dragging the picture to the right takes the fighter to the right", "[thumbnail][edit]") {
    const BrandConfig brand = shippedBrand();
    const std::vector<ThumbnailShot> shots{{scene(1280, 720, 0.5), 0.5f, 0.6f}};
    const auto across = [&](float zoom, float x) {
        ThumbnailEdit edit;
        edit.zoom[0] = zoom, edit.picture[0].x = x;
        std::string error;
        return fighterAcross(composeThumbnail(ThumbnailDesign::CloseUp, shots, "", brand, 640, 360, error, edit), 0, 360);
    };
    CHECK(std::fabs(across(1.0f, 0.0f) - 0.5) < 0.03);
    CHECK(std::fabs(across(1.0f, 0.2f) - 0.7) < 0.03);
    CHECK(std::fabs(across(1.0f, -0.2f) - 0.3) < 0.03);
    // The health bar stays out however far it is dragged.
    for (const float y : {-4.0f, 0.3f, 4.0f}) {
        ThumbnailEdit edit;
        edit.picture[0] = {4.0f, y};
        std::string error;
        CHECK_FALSE(hasHud(composeThumbnail(ThumbnailDesign::CloseUp, shots, "", brand, 640, 360, error, edit)));
    }
}

TEST_CASE("the circle and its arrow can be taken away, and the magnifier shows what is under the small circle", "[thumbnail][edit]") {
    const BrandConfig brand = shippedBrand();
    const std::vector<ThumbnailShot> shots{{scene(1280, 720, 0.7, false), 0.7f, 0.6f}};
    std::string error;
    const auto red = [](const media::Image& image) {
        int n = 0;
        for (int y = 0; y < image.height; ++y) {
            for (int x = 0; x < image.width; ++x) n += image.at(x, y)[0] > 230 && image.at(x, y)[1] < 60 && image.at(x, y)[2] < 60;
        }
        return n;
    };
    ThumbnailEdit edit;
    const int both = red(composeThumbnail(ThumbnailDesign::ClickbaitCircle, shots, "OH NO", brand, 640, 360, error, edit));
    edit.showArrow = false;
    const int circle = red(composeThumbnail(ThumbnailDesign::ClickbaitCircle, shots, "OH NO", brand, 640, 360, error, edit));
    edit.showCircle = false;
    const int none = red(composeThumbnail(ThumbnailDesign::ClickbaitCircle, shots, "OH NO", brand, 640, 360, error, edit));
    CHECK(both > circle + 300);
    CHECK(circle > none + 300);
    CHECK(none < 30);

    // Blue checks inside the large circle while the small one is on the fighter; gray street when it is not.
    const auto blue = [&](const ThumbnailEdit& with) {
        ThumbnailHandles handles;
        const media::Image image = composeThumbnail(ThumbnailDesign::ClickbaitZoom, shots, "", brand, 640, 360, error, with, &handles);
        int n = 0, all = 0;
        for (int y = 0; y < 360; ++y) {
            for (int x = 0; x < 640; ++x) {
                if (std::hypot(static_cast<float>(x) - handles.circle.x * 640, static_cast<float>(y) - handles.circle.y * 360) > handles.circle.halfHeight * 360 * 0.8f) continue;
                const std::uint8_t* p = image.at(x, y);
                all += 1, n += p[2] > p[0] + 40;
            }
        }
        return static_cast<double>(n) / all;
    };
    ThumbnailEdit zoom;
    CHECK(blue(zoom) > 0.3);
    zoom.spot = {-0.25f, 0.0f};
    CHECK(blue(zoom) < 0.05);
}

TEST_CASE("no edit, however wild, breaks a thumbnail", "[thumbnail][edit]") {
    const BrandConfig brand = shippedBrand();
    const std::vector<ThumbnailShot> shots{{scene(640, 360, 0.6), 0.6f, 0.6f}, {scene(640, 360, 0.3), 0.3f, 0.6f}};
    for (const ThumbnailDesign design : kThumbnailDesigns) {
        for (const float far : {-1.0f, 1.0f, 40.0f}) {
            for (const float size : {0.0f, 0.3f, 2.5f, 90.0f}) {
                ThumbnailEdit edit;
                edit.picture[0] = edit.picture[1] = edit.words = edit.circle = edit.spot = edit.arrow = {far, -far};
                edit.zoom[0] = edit.zoom[1] = edit.wordsSize = edit.circleSize = edit.spotSize = size;
                edit.brightness = far, edit.color = size;
                CAPTURE(thumbnailDesignId(design), far, size);
                std::string error;
                CHECK(composeThumbnail(design, shots, "OH NO", brand, 320, 180, error, edit).width == 320);
                CHECK(error.empty());
            }
        }
    }
}

TEST_CASE("only callouts short enough to read go on a thumbnail", "[thumbnail]") {
    CHECK(thumbnailWords("BRUTAL 2.5D COMBAT") == "BRUTAL 2.5D COMBAT");
    CHECK(thumbnailWords("LOCAL CO-OP FOR UP TO FOUR PLAYERS").empty());
    CHECK(thumbnailWords("").empty());
}

TEST_CASE("a JPEG keeps the picture's size and colors", "[thumbnail]") {
    const fs::path file = fs::temp_directory_path() / ("tbr_jpeg_" + std::to_string(std::rand()) + ".jpg");
    media::Image image(333, 201);
    fill(image, 0, 0, 333, 201, 200, 16, 46);
    fill(image, 150, 0, 333, 201, 122, 230, 40);
    REQUIRE(media::saveJpeg(image, file).empty());
    std::string error;
    const media::Image back = media::loadImage(file, error);
    REQUIRE(back.width == 333);
    REQUIRE(back.height == 201);
    for (const auto& [x, r, g, b] : {std::tuple{40, 200, 16, 46}, std::tuple{300, 122, 230, 40}}) {
        CHECK(std::abs(back.at(x, 100)[0] - r) < 10);
        CHECK(std::abs(back.at(x, 100)[1] - g) < 10);
        CHECK(std::abs(back.at(x, 100)[2] - b) < 10);
    }
    CHECK_FALSE(media::saveJpeg({}, file).empty());
    std::error_code ec;
    fs::remove(file, ec);
}

TEST_CASE("the words for the thumbnails are saved with the project and can be undone", "[thumbnail][project]") {
    EditSession session;
    REQUIRE(session.setThumbnailWords("ONE\nPUNCH", false));
    CHECK(session.project().thumbnailWords == "ONE\nPUNCH");
    const fs::path file = fs::temp_directory_path() / ("tbr_words_" + std::to_string(std::rand()) + ".tbrproj");
    REQUIRE_FALSE(saveProject(session.project(), file));
    const ProjectLoadResult loaded = loadProject(file);
    REQUIRE(loaded.project);
    CHECK(loaded.project->thumbnailWords == "ONE\nPUNCH");
    session.undo();
    CHECK(session.project().thumbnailWords.empty());
    REQUIRE(session.setClickbaitWords("NO WAY", false));
    REQUIRE_FALSE(saveProject(session.project(), file));
    CHECK(loadProject(file).project->clickbaitWords == "NO WAY");
    std::error_code ec;
    fs::remove(file, ec);
}
