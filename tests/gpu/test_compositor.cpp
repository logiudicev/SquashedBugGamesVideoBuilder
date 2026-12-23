// Compositor tests: render real frames on the GPU and check the pixels.

#include "graphics/TextRaster.hpp"
#include "render/Compositor.hpp"
#include "media/FFmpeg.hpp"
#include "render/GpuDevice.hpp"

#include <SDL3/SDL.h>
#include <catch2/catch_session.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>

using namespace tbr;
using media::Image;

namespace {

Compositor* g_compositor = nullptr;

/// A picture with no symmetry, so any flip or swap shows: a horizontal ramp
/// in red, a vertical ramp in green, and a blue block in the top-left corner.
Image asymmetric(int width, int height) {
    Image image(width, height);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            std::uint8_t* p = image.at(x, y);
            p[0] = static_cast<std::uint8_t>(x * 255 / (width - 1));
            p[1] = static_cast<std::uint8_t>(y * 255 / (height - 1));
            p[2] = (x < width / 4 && y < height / 4) ? 255 : 0;
            p[3] = 255;
        }
    }
    return image;
}

int maxDifference(const Image& a, const Image& b) {
    REQUIRE(a.width == b.width);
    REQUIRE(a.height == b.height);
    int worst = 0;
    for (std::size_t i = 0; i < a.pixels.size(); ++i) {
        worst = std::max(worst, std::abs(static_cast<int>(a.pixels[i]) - static_cast<int>(b.pixels[i])));
    }
    return worst;
}

Image render(int width, int height, const std::function<void(Compositor&)>& draw, bool dither = false) {
    g_compositor->begin(width, height);
    draw(*g_compositor);
    Image out;
    const std::string error = g_compositor->end(out, dither, 7);
    INFO(error);
    REQUIRE(error.empty());
    REQUIRE(out.width == width);
    REQUIRE(out.height == height);
    return out;
}

GpuImage upload(const Image& image) {
    GpuImage gpu = g_compositor->createImage(image.width, image.height);
    g_compositor->updateImage(gpu, image);
    return gpu;
}

}  // namespace

TEST_CASE("a picture drawn at its own size comes back unchanged", "[compositor]") {
    const Image source = asymmetric(256, 144);
    GpuImage gpu = upload(source);
    const RectF whole{0, 0, 256, 144};
    for (const ImageFilter filter : {ImageFilter::PixelSharp, ImageFilter::Smooth}) {
        const Image out = render(256, 144, [&](Compositor& c) { c.drawImage(gpu, whole, whole, filter); });
        // Through 16-bit float linear light and back: at most one step of rounding.
        CHECK(maxDifference(out, source) <= 1);
        // Orientation: the blue block is top-left, red grows rightwards, green downwards.
        CHECK(out.at(10, 10)[2] > 250);
        CHECK(out.at(250, 10)[2] < 5);
        CHECK(out.at(10, 130)[2] < 5);
    }
    g_compositor->destroy(gpu);
}

TEST_CASE("an empty frame is opaque black", "[compositor]") {
    const Image out = render(64, 64, [](Compositor&) {});
    for (std::size_t i = 0; i < out.pixels.size(); i += 4) {
        REQUIRE(out.pixels[i] == 0);
        REQUIRE(out.pixels[i + 1] == 0);
        REQUIRE(out.pixels[i + 2] == 0);
        REQUIRE(out.pixels[i + 3] == 255);
    }
}

TEST_CASE("pixel-sharp scaling keeps every source pixel a flat square", "[compositor]") {
    // A checkerboard of single pixels in saturated colors, enlarged 4x.
    Image source(16, 16);
    for (int y = 0; y < 16; ++y) {
        for (int x = 0; x < 16; ++x) {
            std::uint8_t* p = source.at(x, y);
            const bool on = (x + y) % 2 == 0;
            p[0] = on ? 255 : 0;
            p[1] = on ? 40 : 200;
            p[2] = static_cast<std::uint8_t>(x * 16);
            p[3] = 255;
        }
    }
    GpuImage gpu = upload(source);
    const Image out = render(64, 64, [&](Compositor& c) {
        c.drawImage(gpu, {0, 0, 16, 16}, {0, 0, 64, 64}, ImageFilter::PixelSharp);
    });
    int worst = 0;
    for (int y = 0; y < 64; ++y) {
        for (int x = 0; x < 64; ++x) {
            for (int ch = 0; ch < 3; ++ch) {
                worst = std::max(worst, std::abs(out.at(x, y)[ch] - source.at(x / 4, y / 4)[ch]));
            }
        }
    }
    CHECK(worst <= 1);

    // At an uneven factor (2.5x) squares differ in width by one output pixel
    // at most, and their interiors are still the pure source colors.
    const Image uneven = render(40, 40, [&](Compositor& c) {
        c.drawImage(gpu, {0, 0, 16, 16}, {0, 0, 40, 40}, ImageFilter::PixelSharp);
    });
    const std::uint8_t* center = uneven.at(6, 6);  // well inside source pixel (2, 2)
    CHECK(std::abs(center[0] - source.at(2, 2)[0]) <= 1);
    CHECK(std::abs(center[1] - source.at(2, 2)[1]) <= 1);
    g_compositor->destroy(gpu);
}

TEST_CASE("smooth scaling of a flat color stays flat and overshoot is clamped", "[compositor]") {
    Image flat(32, 32);
    for (std::size_t i = 0; i < flat.pixels.size(); i += 4) {
        flat.pixels[i] = 200;
        flat.pixels[i + 1] = 16;
        flat.pixels[i + 2] = 46;
        flat.pixels[i + 3] = 255;
    }
    GpuImage gpu = upload(flat);
    const Image out = render(100, 80, [&](Compositor& c) {
        c.drawImage(gpu, {0, 0, 32, 32}, {0, 0, 100, 80}, ImageFilter::Smooth);
    });
    for (int y = 0; y < 80; ++y) {
        for (int x = 0; x < 100; ++x) {
            REQUIRE(std::abs(out.at(x, y)[0] - 200) <= 1);
            REQUIRE(std::abs(out.at(x, y)[1] - 16) <= 1);
            REQUIRE(std::abs(out.at(x, y)[2] - 46) <= 1);
        }
    }
    g_compositor->destroy(gpu);
}

TEST_CASE("fit: a landscape picture in a vertical frame leaves black bars", "[compositor]") {
    const Image source = asymmetric(160, 90);
    GpuImage gpu = upload(source);
    const Image out = render(90, 160, [&](Compositor& c) {
        c.drawImage(gpu, {0, 0, 160, 90}, {0, 55, 90, 50}, ImageFilter::Smooth);
    });
    CHECK(out.at(45, 20)[0] + out.at(45, 20)[1] + out.at(45, 20)[2] == 0);
    CHECK(out.at(45, 140)[0] + out.at(45, 140)[1] + out.at(45, 140)[2] == 0);
    CHECK(out.at(85, 80)[0] > 220);  // red ramp reaches its maximum at the right edge
    CHECK(out.at(4, 58)[2] > 200);   // the blue block is still top-left of the picture
    g_compositor->destroy(gpu);
}

TEST_CASE("blurred background: fills the frame, is soft, darker, and the right way up", "[compositor]") {
    // Top half white, bottom half black.
    Image source(160, 90);
    for (int y = 0; y < 90; ++y) {
        for (int x = 0; x < 160; ++x) {
            std::uint8_t* p = source.at(x, y);
            p[0] = p[1] = p[2] = y < 45 ? 255 : 0;
            p[3] = 255;
        }
    }
    GpuImage gpu = upload(source);
    const Image out = render(180, 320, [&](Compositor& c) {
        c.drawBlurredBackground(gpu, {55, 0, 50, 90}, 0.5f);
        c.drawImage(gpu, {0, 0, 160, 90}, {0, 110, 180, 100}, ImageFilter::Smooth);
    });
    // Background: bright (but darkened) at the top, dark at the bottom.
    const int top = out.at(90, 20)[1], bottom = out.at(90, 300)[1];
    CHECK(top > 150);
    CHECK(top < 200);  // 0.5 brightness in linear light is about 188 in display values
    CHECK(bottom < 20);
    // Soft: no step larger than a few values between vertical neighbors in the bar area.
    for (int y = 1; y < 100; ++y) REQUIRE(std::abs(out.at(20, y)[1] - out.at(20, y - 1)[1]) <= 6);
    // The sharp picture sits on top: full white in its upper half.
    CHECK(out.at(90, 120)[1] > 250);
    CHECK(out.at(90, 200)[1] < 5);
    g_compositor->destroy(gpu);
}

TEST_CASE("text is drawn at the requested place in the requested colors", "[compositor]") {
    graphics::TextRasterizer rasterizer;
    graphics::TextStyle style;
    style.font = std::filesystem::path(TBR_SOURCE_DIR) / "assets" / "fonts" / "Anton" / "Anton-Regular.ttf";
    style.size = 120;
    style.outline = 6;
    std::string error;
    const graphics::TextBitmap bitmap = rasterizer.rasterize("RAGE", style, error);
    REQUIRE_FALSE(bitmap.empty());
    GpuImage text = g_compositor->createText(bitmap);
    const float x = 40, y = 30;
    REQUIRE(bitmap.width + 40 <= 480);
    REQUIRE(bitmap.height + 30 <= 320);
    const Image out = render(480, 320, [&](Compositor& c) {
        c.drawFill({0, 0, 480, 320}, {0.0f, 0.0f, 1.0f, 1.0f});
        c.drawText(text, x, y, {1, 1, 1, 1}, {1, 0, 0, 1}, {0, 0, 0, 0});
    });
    int fillChecked = 0, outlineChecked = 0, backgroundChecked = 0;
    for (int by = 0; by < bitmap.height; ++by) {
        for (int bx = 0; bx < bitmap.width; ++bx) {
            const std::size_t i = static_cast<std::size_t>(by) * bitmap.width + bx;
            const std::uint8_t* p = out.at(static_cast<int>(x) + bx, static_cast<int>(y) + by);
            if (bitmap.fill[i] == 255) {
                REQUIRE((p[0] > 250 && p[1] > 250 && p[2] > 250));
                ++fillChecked;
            } else if (bitmap.outline[i] == 255 && bitmap.fill[i] == 0) {
                REQUIRE((p[0] > 250 && p[1] < 5 && p[2] < 5));
                ++outlineChecked;
            } else if (bitmap.outline[i] == 0) {
                INFO("bitmap pixel " << bx << "," << by << " of " << bitmap.width << "x" << bitmap.height << " is "
                                     << int(p[0]) << "," << int(p[1]) << "," << int(p[2]));
                REQUIRE((p[0] < 5 && p[1] < 5 && p[2] > 250));
                ++backgroundChecked;
            }
        }
    }
    CHECK(fillChecked > 1000);
    CHECK(outlineChecked > 500);
    CHECK(backgroundChecked > 1000);
    g_compositor->destroy(text);
}

TEST_CASE("half-transparent layers blend in linear light", "[compositor]") {
    // 50 % white over black is 0.5 in linear light, which displays as 188, not 128.
    const Image out = render(32, 32, [](Compositor& c) { c.drawFill({0, 0, 32, 32}, {1, 1, 1, 0.5f}); });
    CHECK(std::abs(out.at(16, 16)[0] - 188) <= 1);
}

TEST_CASE("dither moves values by at most one step and removes banding", "[compositor]") {
    // A very shallow gradient: 8 display values across 512 pixels.
    Image source(512, 8);
    for (int y = 0; y < 8; ++y) {
        for (int x = 0; x < 512; ++x) {
            std::uint8_t* p = source.at(x, y);
            p[0] = p[1] = p[2] = static_cast<std::uint8_t>(100 + x / 64);
            p[3] = 255;
        }
    }
    GpuImage gpu = upload(source);
    const auto draw = [&](Compositor& c) { c.drawImage(gpu, {0, 0, 512, 8}, {0, 0, 512, 8}, ImageFilter::PixelSharp); };
    const Image plain = render(512, 8, draw, false);
    const Image dithered = render(512, 8, draw, true);
    CHECK(maxDifference(plain, dithered) <= 2);
    int changed = 0;
    long long sumPlain = 0, sumDithered = 0;
    for (std::size_t i = 0; i < plain.pixels.size(); i += 4) {
        changed += plain.pixels[i] != dithered.pixels[i];
        sumPlain += plain.pixels[i];
        sumDithered += dithered.pixels[i];
    }
    CHECK(changed > 200);  // noise is present
    // ...and it does not shift the average brightness.
    CHECK(std::llabs(sumPlain - sumDithered) < 512 * 8 / 20);
    g_compositor->destroy(gpu);
}

TEST_CASE("the color grade matches the table, and its strength blends", "[compositor]") {
    const Image source = asymmetric(256, 144);
    GpuImage gpu = upload(source);
    const RectF whole{0, 0, 256, 144};
    const auto draw = [&](Compositor& c) { c.drawImage(gpu, whole, whole, ImageFilter::PixelSharp); };

    // The identity table changes nothing.
    g_compositor->setGrade(CubeLut::identity(33));
    CHECK(maxDifference(render(256, 144, draw), source) <= 1);

    // A table that inverts every channel, checked against the CPU look-up.
    CubeLut invert = CubeLut::identity(17);
    for (float& value : invert.values) value = 1.0f - value;
    g_compositor->setGrade(invert);
    const Image inverted = render(256, 144, draw);
    int worst = 0;
    for (int y = 0; y < 144; y += 7) {
        for (int x = 0; x < 256; x += 5) {
            const std::uint8_t* in = source.at(x, y);
            const float color[3] = {in[0] / 255.0f, in[1] / 255.0f, in[2] / 255.0f};
            float expected[3];
            invert.apply(color, expected);
            for (int ch = 0; ch < 3; ++ch) {
                worst = std::max(worst, std::abs(inverted.at(x, y)[ch] - static_cast<int>(std::lround(expected[ch] * 255.0f))));
            }
        }
    }
    CHECK(worst <= 1);

    // Half strength lands halfway between the original and the graded color.
    g_compositor->setGrade(invert, 0.5f);
    const Image half = render(256, 144, draw);
    CHECK(std::abs(half.at(200, 20)[0] - 128) <= 2);

    g_compositor->clearGrade();
    CHECK(maxDifference(render(256, 144, draw), source) <= 1);
    g_compositor->destroy(gpu);
}

TEST_CASE("a 4K frame renders offscreen whatever the window size", "[compositor]") {
    const Image source = asymmetric(320, 180);
    GpuImage gpu = upload(source);
    const Image out = render(3840, 2160, [&](Compositor& c) {
        c.drawImage(gpu, {0, 0, 320, 180}, {0, 0, 3840, 2160}, ImageFilter::Smooth);
    });
    CHECK(out.at(100, 100)[2] > 250);
    CHECK(out.at(3800, 100)[0] > 250);
    CHECK(out.at(100, 2100)[1] > 240);
    CHECK(out.at(3800, 2100)[2] < 5);
    g_compositor->destroy(gpu);
    // And the compositor can go back to a small size afterwards.
    const Image small = render(64, 64, [](Compositor&) {});
    CHECK(small.width == 64);
}

int main(int argc, char** argv) {
    av_log_set_level(AV_LOG_ERROR);
    const char* backendEnv = std::getenv("TBR_TEST_BACKEND");
    const std::string backend = backendEnv && *backendEnv ? backendEnv : "auto";
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::fprintf(stderr, "No display: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Window* window = SDL_CreateWindow("tbr_gpu_tests", 320, 180, SDL_WINDOW_HIDDEN);
    int result = 1;
    if (!window) {
        std::fprintf(stderr, "Cannot create a window: %s\n", SDL_GetError());
    } else {
        GpuDevice device;
        if (const std::string error = device.init(window, backend, false); !error.empty()) {
            std::fprintf(stderr, "%s\n", error.c_str());
        } else {
            std::printf("GPU backend: %s\n", device.rendererName());
            Compositor compositor;
            if (const std::string problem = compositor.init(); !problem.empty()) {
                std::fprintf(stderr, "%s\n", problem.c_str());
            } else {
                g_compositor = &compositor;
                result = Catch::Session().run(argc, argv);
                compositor.shutdown();
            }
            device.shutdown();
        }
        SDL_DestroyWindow(window);
    }
    SDL_Quit();
    return result;
}

TEST_CASE("a strip trimmed off a picture is never read: a slide and a blur repeat the edge of what is left", "[compositor][trim]") {
    // A green strip along the top (a game's HUD), blue below it.
    Image source(256, 144);
    for (int y = 0; y < 144; ++y) {
        for (int x = 0; x < 256; ++x) {
            std::uint8_t* p = source.at(x, y);
            p[0] = 0, p[1] = y < 30 ? 255 : 0, p[2] = y < 30 ? 0 : 255, p[3] = 255;
        }
    }
    GpuImage gpu = upload(source);
    const RectF shown{0, 30, 256, 114}, target{0, 0, 256, 114};
    const auto greenest = [](const Image& image) {
        int most = 0;
        for (std::size_t i = 0; i < image.pixels.size(); i += 4) most = std::max<int>(most, image.pixels[i + 1]);
        return most;
    };
    ImageEffect kept;
    kept.bounds = shown;
    for (const ImageFilter filter : {ImageFilter::Smooth, ImageFilter::PixelSharp}) {
        // As drawn: nothing of the strip, with the area named or not.
        CHECK(greenest(render(256, 114, [&](Compositor& c) { c.drawImage(gpu, shown, target, filter, 1.0f, 1.0f, kept); })) < 8);
        // Slid up by forty rows (a whip pan): without the area the strip comes back, with it the edge is repeated.
        const RectF slid{0, -10, 256, 114};
        CHECK(greenest(render(256, 114, [&](Compositor& c) { c.drawImage(gpu, slid, target, filter); })) > 200);
        CHECK(greenest(render(256, 114, [&](Compositor& c) { c.drawImage(gpu, slid, target, filter, 1.0f, 1.0f, kept); })) < 8);
    }
    // Motion blur reaches sixty rows up and down: the same.
    ImageEffect blurred;
    blurred.motionY = 120.0f;
    CHECK(greenest(render(256, 114, [&](Compositor& c) { c.drawImage(gpu, shown, target, ImageFilter::Smooth, 1.0f, 1.0f, blurred); })) > 40);
    blurred.bounds = shown;
    CHECK(greenest(render(256, 114, [&](Compositor& c) { c.drawImage(gpu, shown, target, ImageFilter::Smooth, 1.0f, 1.0f, blurred); })) < 8);
    // A glitch and a color split too.
    ImageEffect broken = kept;
    broken.glitch = 1.0f;
    CHECK(greenest(render(256, 114, [&](Compositor& c) { c.drawImage(gpu, RectF{0, 0, 256, 114}, target, ImageFilter::Smooth, 1.0f, 1.0f, broken); })) < 8);
    g_compositor->destroy(gpu);
}
