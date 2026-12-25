#include "graphics/Thumbnail.hpp"

#include "graphics/TextRaster.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <sstream>
#include <thread>

namespace tbr::graphics {

namespace {

using media::Image;

struct Rgb {
    float r = 0, g = 0, b = 0;
};

Rgb rgb(Color c) { return {static_cast<float>(c.r), static_cast<float>(c.g), static_cast<float>(c.b)}; }
float luma(Rgb c) { return 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b; }
Rgb mix(Rgb a, Rgb b, float t) { return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t}; }
float smooth(float from, float to, float x) {
    const float t = std::clamp((x - from) / (to - from), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
Rgb pixel(const Image& image, int x, int y) {
    const std::uint8_t* p = image.at(std::clamp(x, 0, image.width - 1), std::clamp(y, 0, image.height - 1));
    return {static_cast<float>(p[0]), static_cast<float>(p[1]), static_cast<float>(p[2])};
}
std::uint8_t byte(float v) { return static_cast<std::uint8_t>(std::lround(std::clamp(v, 0.0f, 255.0f))); }
void put(Image& image, int x, int y, Rgb c) {
    std::uint8_t* p = image.at(x, y);
    p[0] = byte(c.r), p[1] = byte(c.g), p[2] = byte(c.b), p[3] = 255;
}

/// Between the pixels, at a point given in pixels.
Rgb sample(const Image& image, float x, float y) {
    const float fx = std::floor(x - 0.5f), fy = std::floor(y - 0.5f);
    const float tx = x - 0.5f - fx, ty = y - 0.5f - fy;
    const int ix = static_cast<int>(fx), iy = static_cast<int>(fy);
    return mix(mix(pixel(image, ix, iy), pixel(image, ix + 1, iy), tx), mix(pixel(image, ix, iy + 1), pixel(image, ix + 1, iy + 1), tx), ty);
}

/// Calls row(y) for every row, on all processors: a set is twenty-eight pictures, some of 8 million pixels.
template <typename Row>
void forRows(int height, Row&& row) {
    const int workers = std::clamp(static_cast<int>(std::thread::hardware_concurrency()), 1, std::clamp(height / 64, 1, 8));
    std::vector<std::thread> threads;
    for (int i = 1; i < workers; ++i) {
        threads.emplace_back([&row, i, workers, height] {
            for (int y = height * i / workers; y < height * (i + 1) / workers; ++y) row(y);
        });
    }
    for (int y = 0; y < height / workers; ++y) row(y);
    for (std::thread& thread : threads) thread.join();
}

/// The rectangle of `source` (in its pixels) at a new size. Shrinking averages.
Image resampled(const Image& source, float left, float top, float w, float h, int width, int height) {
    Image out(width, height);
    const float stepX = w / static_cast<float>(width), stepY = h / static_cast<float>(height);
    const int nx = std::clamp(static_cast<int>(std::ceil(stepX)), 1, 24), ny = std::clamp(static_cast<int>(std::ceil(stepY)), 1, 24);
    const float share = 1.0f / static_cast<float>(nx * ny);
    forRows(height, [&](int y) {
        for (int x = 0; x < width; ++x) {
            Rgb sum;
            for (int j = 0; j < ny; ++j) {
                for (int i = 0; i < nx; ++i) {
                    const Rgb c = sample(source, left + stepX * (static_cast<float>(x) + (static_cast<float>(i) + 0.5f) / static_cast<float>(nx)),
                                         top + stepY * (static_cast<float>(y) + (static_cast<float>(j) + 0.5f) / static_cast<float>(ny)));
                    sum.r += c.r, sum.g += c.g, sum.b += c.b;
                }
            }
            put(out, x, y, {sum.r * share, sum.g * share, sum.b * share});
        }
    });
    return out;
}

/// Softened strongly: shrunk, averaged with its neighbors a few times. Sampled back up when used.
Image softened(const Image& source) {
    const int w = std::max(8, source.width / 16), h = std::max(8, source.height / 16);
    Image small = resampled(source, 0, 0, static_cast<float>(source.width), static_cast<float>(source.height), w, h);
    for (int pass = 0; pass < 2; ++pass) {
        Image next(w, h);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                Rgb sum;
                for (int j = -1; j <= 1; ++j) {
                    for (int i = -1; i <= 1; ++i) {
                        const Rgb c = pixel(small, x + i, y + j);
                        sum.r += c.r, sum.g += c.g, sum.b += c.b;
                    }
                }
                put(next, x, y, {sum.r / 9, sum.g / 9, sum.b / 9});
            }
        }
        small = std::move(next);
    }
    return small;
}

struct Crop {
    float left = 0, top = 0, width = 0, height = 0;  // in source pixels
};

/// The part of the picture to show: `zoom` closer than filling the frame,
/// with the subject at (atX, atY) of it, as far as the picture reaches.
///
/// Games keep their health bars, scores and counters along the top and the
/// bottom edge: those strips stay out of the picture.
constexpr float kTopStrip = 0.13f, kBottomStrip = 0.115f;

Crop cropAround(const ThumbnailShot& shot, int width, int height, float zoom, float atX, float atY) {
    const auto w = static_cast<float>(shot.picture.width), h = static_cast<float>(shot.picture.height);
    const float shape = static_cast<float>(width) / static_cast<float>(height);
    Crop crop;
    crop.width = std::min({w / zoom, h * shape / zoom, h * (1.0f - kTopStrip - kBottomStrip) * shape});
    crop.height = crop.width / shape;
    crop.left = std::clamp(shot.focusX * w - atX * crop.width, 0.0f, w - crop.width);
    const float highest = h * kTopStrip;
    crop.top = std::clamp(shot.focusY * h - atY * crop.height, highest, std::max(highest, h * (1.0f - kBottomStrip) - crop.height));
    return crop;
}

/// The shot at the size of the thumbnail, brought to the light and color a
/// small picture needs (footage that has them already is left as it is), with
/// all but the subject pushed back: softer, darker, tinted at the edges.
/// Returns where the subject came to be, 0 to 1.
Image developed(const ThumbnailShot& shot, const Crop& crop, int width, int height, const BrandConfig& brand, float pushBack, float& subjectX, float& subjectY, const ThumbnailEdit& edit = {}) {
    const float exposure = std::exp2(std::clamp(edit.brightness, -1.0f, 1.0f)), saturation = std::clamp(edit.color, 0.0f, 2.0f);
    Image out = resampled(shot.picture, crop.left, crop.top, crop.width, crop.height, width, height);
    subjectX = (shot.focusX * static_cast<float>(shot.picture.width) - crop.left) / crop.width;
    subjectY = (shot.focusY * static_cast<float>(shot.picture.height) - crop.top) / crop.height;
    // Levels, measured around the subject (or as near to it as the picture comes).
    const float levelX = std::clamp(subjectX, 0.0f, 1.0f), levelY = std::clamp(subjectY, 0.0f, 1.0f);
    double colorful = 0;
    std::array<int, 256> histogram{};
    int counted = 0;
    for (int y = 0; y < height; y += 3) {
        for (int x = 0; x < width; x += 3) {
            const float dx = static_cast<float>(x) / static_cast<float>(width) - levelX, dy = static_cast<float>(y) / static_cast<float>(height) - levelY;
            if (dx * dx + dy * dy > 0.16f) continue;
            const Rgb c = pixel(out, x, y);
            ++histogram[static_cast<std::size_t>(std::clamp(luma(c), 0.0f, 255.0f))];
            colorful += std::max({c.r, c.g, c.b}) - std::min({c.r, c.g, c.b});
            ++counted;
        }
    }
    const auto level = [&](double share) {
        int sum = 0;
        for (int i = 0; i < 256; ++i) {
            sum += histogram[static_cast<std::size_t>(i)];
            if (sum >= share * counted) return static_cast<float>(i);
        }
        return 255.0f;
    };
    const float dark = std::min(level(0.01), 40.0f), bright = std::max(level(0.995), dark + 110.0f);
    const float middle = std::clamp((level(0.5) - dark) / (bright - dark), 0.05f, 0.95f);
    // The middle tones come up to where a phone in daylight still shows them.
    // (Less so where there is contrast already: it would burn out what is light.)
    const float contrasty = smooth(110.0f, 200.0f, level(0.95) - level(0.05));
    const float gamma = std::clamp(std::log(0.36f) / std::log(middle), 0.62f + 0.2f * contrasty, 1.0f);
    // Flat footage gets more contrast, and gray footage more color; what has plenty of either gets none.
    const float punch = 0.5f * (1.0f - contrasty);
    const float lively = 1.0f + 0.30f * (1.0f - smooth(35.0f, 95.0f, static_cast<float>(colorful / std::max(counted, 1))));
    std::array<float, 256> curve{};
    for (std::size_t i = 0; i < 256; ++i) {
        const float t = std::pow(std::clamp((static_cast<float>(i) - dark) / (bright - dark), 0.0f, 1.0f), gamma);
        curve[i] = 255.0f * ((1.0f - punch) * t + punch * t * t * (3.0f - 2.0f * t));
    }
    const Image soft = softened(out);
    const Rgb edge = rgb(brand.primary);
    const float across = static_cast<float>(width) / static_cast<float>(std::min(width, height)), down = static_cast<float>(height) / static_cast<float>(std::min(width, height));
    forRows(height, [&](int y) {
        const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(height);
        for (int x = 0; x < width; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(width);
            const float dx = (u - subjectX) * across, dy = (v - subjectY) * down * 0.8f;
            const float away = smooth(0.34f, 0.95f, std::sqrt(dx * dx + dy * dy)) * pushBack;
            Rgb c = mix(pixel(out, x, y), sample(soft, u * static_cast<float>(soft.width), v * static_cast<float>(soft.height)), away * 0.75f);
            // The curve on the brightness only, so that colors keep their hue.
            const float before = std::max(luma(c), 1.0f);
            // (Never past what a color can hold: orange driven further turns yellow.)
            const float gain = std::min(curve[static_cast<std::size_t>(std::clamp(before, 0.0f, 255.0f))] / before, std::max(1.0f, 250.0f / std::max({c.r, c.g, c.b, 1.0f})));
            c = {c.r * gain, c.g * gain, c.b * gain};
            const float gray = luma(c), color = lively - 0.30f * away;
            c = {gray + (c.r - gray) * color, gray + (c.g - gray) * color, gray + (c.b - gray) * color};
            const float shade = 1.0f - 0.62f * away;
            c = {c.r * shade, c.g * shade, c.b * shade};
            c = mix(c, {edge.r * 0.35f, edge.g * 0.35f, edge.b * 0.35f}, away * 0.22f);
            if (exposure != 1.0f || saturation != 1.0f) {
                const float l = luma(c);
                c = {(l + (c.r - l) * saturation) * exposure, (l + (c.g - l) * saturation) * exposure, (l + (c.b - l) * saturation) * exposure};
            }
            put(out, x, y, c);
        }
    });
    return out;
}

void drawMask(Image& target, const TextBitmap& text, const std::vector<std::uint8_t>& mask, int x, int y, Rgb color, float strength) {
    if (mask.empty()) return;
    for (int row = std::max(0, -y); row < text.height && y + row < target.height; ++row) {
        for (int col = std::max(0, -x); col < text.width && x + col < target.width; ++col) {
            const float a = static_cast<float>(mask[static_cast<std::size_t>(row) * static_cast<std::size_t>(text.width) + static_cast<std::size_t>(col)]) / 255.0f * strength;
            if (a > 0.0f) put(target, x + col, y + row, mix(pixel(target, x + col, y + row), color, a));
        }
    }
}

std::string upper(std::string text) {
    for (char& c : text) {
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    }
    return text;
}

std::vector<std::string> wordsOf(const std::string& line) {
    std::istringstream in(line);
    std::vector<std::string> out;
    for (std::string word; in >> word;) out.push_back(word);
    return out;
}

struct Block {
    std::vector<TextBitmap> lines;
    std::vector<float> tops;  // of the letters
    float width = 0, height = 0;
};

/// Words stacked like a poster: every line as wide as the block, so short words come out huge.
Block stacked(TextRasterizer& rasterizer, const std::string& words, const BrandConfig& brand, float width, float height, std::size_t mostLines, std::string& error) {
    std::vector<std::string> lines;
    if (words.find('\n') != std::string::npos) {
        std::istringstream in(words);
        for (std::string line; std::getline(in, line);) {
            if (!wordsOf(line).empty()) lines.push_back(line);
        }
    } else {
        // Of all ways to break the words into lines, the one with the most even lines.
        const std::vector<std::string> each = wordsOf(words);
        const std::size_t count = std::min(mostLines, each.size());
        double best = 1e9;
        for (std::size_t breaks = 0; each.size() <= 12 && breaks < (std::size_t{1} << (each.empty() ? 0 : each.size() - 1)); ++breaks) {
            std::vector<std::string> tried{each.empty() ? std::string() : each[0]};
            for (std::size_t i = 1; i < each.size(); ++i) {
                if (breaks & (std::size_t{1} << (i - 1))) tried.push_back(each[i]);
                else tried.back() += " " + each[i];
            }
            if (tried.size() > count) continue;
            // The size all lines could have, taken by the longest; more lines are larger while they fit in the height.
            std::size_t longest = 1, shortest = 100;
            for (const std::string& line : tried) longest = std::max(longest, line.size()), shortest = std::min(shortest, line.size());
            const double size = std::min(static_cast<double>(width) / (0.5 * static_cast<double>(longest)), static_cast<double>(height) / (1.05 * static_cast<double>(tried.size())));
            const double cost = -size + 0.12 * size * static_cast<double>(longest - shortest) / static_cast<double>(longest);
            if (cost < best) best = cost, lines = tried;
        }
        if (lines.empty() && !each.empty()) lines = {words};
    }
    Block block;
    if (lines.empty()) return block;
    TextStyle style;
    style.font = brand.displayFont.empty() ? brand.fontForCallouts() : brand.displayFont;
    std::vector<float> sizes;
    float total = 0;
    float smallest = 1e9f;
    for (std::string& line : lines) {
        line = upper(line);
        style.size = 100;
        const float natural = std::max(rasterizer.measure(line, style, error), 1.0f);
        sizes.push_back(100.0f * width / natural);
        smallest = std::min(smallest, sizes.back());
    }
    for (float& size : sizes) size = std::min(size, smallest * 1.7f), total += size;  // no one line shouts all others down
    const float fit = std::min(1.0f, height / (total * 0.92f));
    float y = 0;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        style.size = sizes[i] * fit;
        style.outline = style.size * 0.055f;
        style.shadowBlur = style.size * 0.10f;
        style.shadowOffsetY = style.size * 0.05f;
        style.align = TextAlign::Left;
        TextBitmap bitmap = rasterizer.rasterize(lines[i], style, error);
        if (bitmap.empty()) return {};
        // By the letters themselves, not the font's line height.
        int first = bitmap.height, last = 0;
        for (int row = 0; row < bitmap.height; ++row) {
            const auto begin = bitmap.fill.begin() + static_cast<std::ptrdiff_t>(row) * bitmap.width;
            if (std::any_of(begin, begin + bitmap.width, [](std::uint8_t v) { return v > 40; })) first = std::min(first, row), last = row;
        }
        if (first > last) continue;
        block.tops.push_back(y - static_cast<float>(first));
        y += static_cast<float>(last - first + 1) + style.size * 0.14f;
        block.height = y - style.size * 0.14f;
        block.width = std::max(block.width, bitmap.blockWidth);
        block.lines.push_back(std::move(bitmap));
    }
    return block;
}

/// The last line in the brand's second color when that reads well, the rest in its text color.
void drawBlock(Image& target, const Block& block, float x, float y, float align, const BrandConfig& brand) {
    for (std::size_t i = 0; i < block.lines.size(); ++i) {
        const TextBitmap& line = block.lines[i];
        const int left = static_cast<int>(std::lround(x + (block.width - line.blockWidth) * align)) + line.offsetX;
        const int top = static_cast<int>(std::lround(y + block.tops[i]));
        const bool accent = i + 1 == block.lines.size() && block.lines.size() > 1 && luma(rgb(brand.secondary)) > 95.0f;
        drawMask(target, line, line.shadow, left, top, rgb(brand.shadow), 0.9f);
        drawMask(target, line, line.outline, left, top, rgb(brand.shadow), 1.0f);
        drawMask(target, line, line.fill, left, top, rgb(accent ? brand.secondary : brand.text), 1.0f);
    }
}

// --- clickbait -------------------------------------------------------------------
// The colors are the genre's own, not the brand's: that is the joke.
constexpr Rgb kBaitRed{255, 24, 20}, kBaitYellow{255, 232, 0};

struct Point {
    float x = 0, y = 0;
};

/// How far a point is outside a polygon (below 0: inside).
float polygonDistance(std::span<const Point> corners, float x, float y) {
    float nearest = 1e18f;
    bool inside = false;
    for (std::size_t i = 0, j = corners.size() - 1; i < corners.size(); j = i++) {
        const Point a = corners[i], b = corners[j];
        const float ex = b.x - a.x, ey = b.y - a.y, wx = x - a.x, wy = y - a.y;
        const float t = std::clamp((wx * ex + wy * ey) / std::max(ex * ex + ey * ey, 1e-6f), 0.0f, 1.0f);
        const float dx = wx - ex * t, dy = wy - ey * t;
        nearest = std::min(nearest, dx * dx + dy * dy);
        if ((a.y > y) != (b.y > y) && x < (b.x - a.x) * (y - a.y) / (b.y - a.y) + a.x) inside = !inside;
    }
    return inside ? -std::sqrt(nearest) : std::sqrt(nearest);
}

/// A shape in red with a white rim and a dark halo, from how far each pixel is outside it.
template <typename Distance>
void drawSign(Image& image, float rim, Distance&& distance) {
    for (int y = 0; y < image.height; ++y) {
        for (int x = 0; x < image.width; ++x) {
            const float d = distance(static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f);
            if (d > rim * 3.0f) continue;
            Rgb c = mix(pixel(image, x, y), {0, 0, 0}, 0.6f * (1.0f - smooth(rim, rim * 3.0f, d)));
            c = mix(c, {255, 255, 255}, std::clamp(rim - d + 0.5f, 0.0f, 1.0f));
            put(image, x, y, mix(c, kBaitRed, std::clamp(0.5f - d, 0.0f, 1.0f)));
        }
    }
}

void drawRing(Image& image, Point center, float radius, float thick) {
    drawSign(image, thick * 0.3f, [&](float x, float y) { return std::fabs(std::hypot(x - center.x, y - center.y) - radius) - thick * 0.5f; });
}

void drawArrow(Image& image, Point from, Point to, float thick) {
    const float length = std::max(std::hypot(to.x - from.x, to.y - from.y), 1.0f);
    const float ux = (to.x - from.x) / length, uy = (to.y - from.y) / length, head = std::min(thick * 2.0f, length * 0.6f);
    const auto at = [&](float along, float aside) { return Point{from.x + ux * along - uy * aside, from.y + uy * along + ux * aside}; };
    const Point corners[] = {at(0, -thick * 0.32f), at(length - head, -thick * 0.5f), at(length - head, -thick * 1.25f), at(length, 0),
                             at(length - head, thick * 1.25f), at(length - head, thick * 0.5f), at(0, thick * 0.32f)};
    drawSign(image, thick * 0.16f, [&](float x, float y) { return polygonDistance(corners, x, y); });
}

/// A block of words turned about its middle: yellow, white last line, a heavy black edge.
void drawTilted(Image& target, const Block& block, Point middle, float degrees) {
    const float turn = degrees * 3.14159265f / 180.0f, c = std::cos(turn), s = std::sin(turn);
    const auto reach = static_cast<int>(std::hypot(block.width, block.height) * 0.5f + block.height * 0.3f);
    for (int layer = 0; layer < 3; ++layer) {
        for (int y = std::max(0, static_cast<int>(middle.y) - reach); y < std::min(target.height, static_cast<int>(middle.y) + reach); ++y) {
            for (int x = std::max(0, static_cast<int>(middle.x) - reach); x < std::min(target.width, static_cast<int>(middle.x) + reach); ++x) {
                const float dx = static_cast<float>(x) - middle.x, dy = static_cast<float>(y) - middle.y;
                const float bx = c * dx + s * dy + block.width * 0.5f, by = -s * dx + c * dy + block.height * 0.5f;
                for (std::size_t i = 0; i < block.lines.size(); ++i) {
                    const TextBitmap& line = block.lines[i];
                    const std::vector<std::uint8_t>& mask = layer == 0 ? line.shadow : layer == 1 ? line.outline : line.fill;
                    if (mask.empty()) continue;
                    const float mx = bx - (block.width - line.blockWidth) * 0.5f - static_cast<float>(line.offsetX), my = by - block.tops[i];
                    const int ix = static_cast<int>(std::floor(mx)), iy = static_cast<int>(std::floor(my));
                    if (ix < 0 || iy < 0 || ix + 1 >= line.width || iy + 1 >= line.height) continue;
                    const auto value = [&](int px, int py) { return static_cast<float>(mask[static_cast<std::size_t>(py) * static_cast<std::size_t>(line.width) + static_cast<std::size_t>(px)]); };
                    const float tx = mx - static_cast<float>(ix), ty = my - static_cast<float>(iy);
                    const float a = ((value(ix, iy) * (1 - tx) + value(ix + 1, iy) * tx) * (1 - ty) + (value(ix, iy + 1) * (1 - tx) + value(ix + 1, iy + 1) * tx) * ty) / 255.0f;
                    if (a <= 0.0f) continue;
                    const bool last = block.lines.size() > 1 && i + 1 == block.lines.size();
                    put(target, x, y, mix(pixel(target, x, y), layer < 2 ? Rgb{0, 0, 0} : last ? Rgb{255, 255, 255} : kBaitYellow, a));
                }
            }
        }
    }
}

/// Darkens toward one side so that words stand on calm ground.
void shadeSide(Image& image, float fromX, float toX, float fromY, float toY, float strength) {
    for (int y = 0; y < image.height; ++y) {
        const float v = static_cast<float>(y) / static_cast<float>(image.height);
        for (int x = 0; x < image.width; ++x) {
            const float u = static_cast<float>(x) / static_cast<float>(image.width);
            const float across = fromX == toX ? 1.0f : fromX < toX ? 1.0f - smooth(fromX, toX, u) : smooth(toX, fromX, u);
            const float down = fromY == toY ? 1.0f : smooth(toY, fromY, v);
            const float keep = 1.0f - strength * across * down;
            const Rgb c = pixel(image, x, y);
            put(image, x, y, {c.r * keep, c.g * keep, c.b * keep});
        }
    }
}

}  // namespace

const char* thumbnailDesignId(ThumbnailDesign design) {
    switch (design) {
        case ThumbnailDesign::BigHit: return "big-hit";
        case ThumbnailDesign::CloseUp: return "close-up";
        case ThumbnailDesign::TwoMoments: return "two-moments";
        case ThumbnailDesign::ClickbaitCircle: return "clickbait-circle";
        case ThumbnailDesign::ClickbaitZoom: return "clickbait-zoom";
        case ThumbnailDesign::WholeFight: break;
    }
    return "whole-fight";
}

const char* thumbnailDesignLabel(ThumbnailDesign design) {
    switch (design) {
        case ThumbnailDesign::BigHit: return "Big hit, with words";
        case ThumbnailDesign::CloseUp: return "Close-up, no words";
        case ThumbnailDesign::TwoMoments: return "Two moments";
        case ThumbnailDesign::ClickbaitCircle: return "Clickbait: circle and arrow";
        case ThumbnailDesign::ClickbaitZoom: return "Clickbait: magnifier";
        case ThumbnailDesign::WholeFight: break;
    }
    return "Whole fight, with the title";
}

std::string clickbaitWords(int number) {
    static constexpr const char* kLines[] = {"BIG MISTAKE!",     "WAIT... WHAT?!",  "HE HAD ONE JOB", "DON'T BLINK!",
                                             "THAT GOTTA HURT!", "WHO DOES THIS?!", "BAD IDEA, BRO",  "WATCH HIS FACE!"};
    constexpr int count = static_cast<int>(std::size(kLines));
    return kLines[((number % count) + count) % count];
}

double findFocus(const Image& before, const Image& after, float nearX, float& x, float& y) {
    x = nearX >= 0.0f ? nearX : 0.5f;
    y = 0.55f;
    if (before.empty() || before.width != after.width || before.height != after.height) return 0.0;
    // Change in blocks of a 48th of the width; what changes everywhere alike (a flash, the camera) is taken out.
    const int size = std::max(1, before.width / 48), columns = before.width / size, rows = before.height / size;
    std::vector<float> change(static_cast<std::size_t>(columns * rows));
    for (int row = 0; row < rows; ++row) {
        for (int column = 0; column < columns; ++column) {
            float sum = 0;
            for (int j = 0; j < size; j += 2) {
                for (int i = 0; i < size; i += 2) {
                    sum += std::fabs(luma(pixel(before, column * size + i, row * size + j)) - luma(pixel(after, column * size + i, row * size + j)));
                }
            }
            change[static_cast<std::size_t>(row * columns + column)] = sum;
        }
    }
    std::vector<float> sorted = change;
    std::nth_element(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(sorted.size() * 3 / 4), sorted.end());
    const float common = sorted[sorted.size() * 3 / 4];
    double weight = 0, sumX = 0, sumY = 0;
    for (int row = 0; row < rows; ++row) {
        const float v = (static_cast<float>(row) + 0.5f) / static_cast<float>(rows);
        if (v < 0.16f || v > 0.92f) continue;  // health bars and counters
        for (int column = 0; column < columns; ++column) {
            const float u = (static_cast<float>(column) + 0.5f) / static_cast<float>(columns);
            const float near = nearX < 0.0f ? 1.0f : std::exp(-(u - nearX) * (u - nearX) / (2.0f * 0.11f * 0.11f));
            const double w = std::max(0.0f, change[static_cast<std::size_t>(row * columns + column)] - common) * near;
            weight += w, sumX += w * u, sumY += w * v;
        }
    }
    if (weight < 1.0) return 0.0;
    // Between the one who strikes and what flies off the blow.
    const auto movement = static_cast<float>(sumX / weight);
    x = nearX >= 0.0f ? 0.5f * (nearX + movement) : movement;
    y = std::clamp(static_cast<float>(sumY / weight), 0.35f, 0.72f);
    // As if a tenth of the picture had changed by a quarter of full brightness.
    const double pixels = static_cast<double>((size + 1) / 2) * ((size + 1) / 2);
    return std::min(1.0, weight / (pixels * columns * rows * 0.1 * 64.0) * 8.0);
}

double judgeFrame(const Image& picture, float focusX, float focusY) {
    if (picture.empty()) return 0.0;
    struct Zone {
        double count = 0, light = 0, light2 = 0, edge = 0, color = 0, r = 0, g = 0, b = 0, burnt = 0, black = 0;
    } in, out;
    const float shape = static_cast<float>(picture.width) / static_cast<float>(picture.height);
    for (int y = 1; y + 1 < picture.height; y += 2) {
        for (int x = 1; x + 1 < picture.width; x += 2) {
            const float dx = static_cast<float>(x) / static_cast<float>(picture.width) - focusX, dy = static_cast<float>(y) / static_cast<float>(picture.height) - focusY;
            const float far = std::sqrt(dx * dx * shape * shape + dy * dy);
            if (far > 0.75f) continue;
            Zone& zone = far < 0.32f ? in : out;
            const Rgb c = pixel(picture, x, y);
            const float l = luma(c);
            zone.count += 1;
            zone.light += l, zone.light2 += static_cast<double>(l) * l;
            zone.edge += std::fabs(luma(pixel(picture, x + 1, y)) - l) + std::fabs(luma(pixel(picture, x, y + 1)) - l);
            zone.color += std::max({c.r, c.g, c.b}) - std::min({c.r, c.g, c.b});
            zone.r += c.r, zone.g += c.g, zone.b += c.b;
            zone.burnt += l > 240 ? 1 : 0, zone.black += l < 14 ? 1 : 0;
        }
    }
    if (in.count < 1 || out.count < 1) return 0.0;
    const auto upTo = [](double value, double full) { return std::clamp(value / full, 0.0, 1.0); };
    const double light = in.light / in.count, spread = std::sqrt(std::max(0.0, in.light2 / in.count - light * light));
    const double sharp = upTo(in.edge / in.count, 26.0), colorful = upTo(in.color / in.count, 90.0), contrast = upTo(spread, 62.0);
    const double apart = upTo(std::fabs(in.r / in.count - out.r / out.count) + std::fabs(in.g / in.count - out.g / out.count) + std::fabs(in.b / in.count - out.b / out.count), 75.0);
    const double busier = upTo((in.edge / in.count) / std::max(out.edge / out.count, 1.0) - 0.7, 0.9);
    const double lit = upTo(light, 70.0) * (1.0 - upTo(light - 175.0, 60.0));
    double score = 0.26 * sharp + 0.18 * colorful + 0.18 * contrast + 0.16 * apart + 0.10 * busier + 0.12 * lit;
    score *= 1.0 - upTo(in.burnt / in.count - 0.12, 0.4);
    score *= 1.0 - 0.8 * upTo(in.black / in.count - 0.35, 0.5);
    return score;
}

double frameDifference(const Image& a, const Image& b) {
    if (a.empty() || b.empty()) return 1.0;
    constexpr int kAcross = 16, kDown = 9;
    const Image first = resampled(a, 0, 0, static_cast<float>(a.width), static_cast<float>(a.height), kAcross, kDown);
    const Image second = resampled(b, 0, 0, static_cast<float>(b.width), static_cast<float>(b.height), kAcross, kDown);
    double sum = 0;
    for (int y = 0; y < kDown; ++y) {
        for (int x = 0; x < kAcross; ++x) {
            const Rgb p = pixel(first, x, y), q = pixel(second, x, y);
            sum += std::fabs(p.r - q.r) + std::fabs(p.g - q.g) + std::fabs(p.b - q.b);
        }
    }
    return std::min(1.0, sum / (kAcross * kDown * 3) / 80.0);
}

std::string thumbnailWords(const std::string& line, int most) {
    const std::vector<std::string> words = wordsOf(line);
    return words.empty() || words.size() > static_cast<std::size_t>(std::max(most, 1)) ? std::string() : line;
}

Image composeThumbnail(ThumbnailDesign design, std::span<const ThumbnailShot> shots, const std::string& words, const BrandConfig& brand,
                       int width, int height, std::string& error, const ThumbnailEdit& edit, ThumbnailHandles* handles) {
    error.clear();
    const std::size_t needed = design == ThumbnailDesign::TwoMoments ? 2 : 1;
    if (width < 64 || height < 64 || width > 8192 || height > 8192) {
        error = "a thumbnail must be 64 to 8192 pixels each way";
        return {};
    }
    if (shots.size() < needed || std::any_of(shots.begin(), shots.begin() + static_cast<std::ptrdiff_t>(needed), [](const ThumbnailShot& s) { return s.picture.empty(); })) {
        error = "no frame to make the thumbnail from";
        return {};
    }
    const bool tall = height > width, wide = width * 5 > height * 6;
    const auto w = static_cast<float>(width), h = static_cast<float>(height);
    TextRasterizer rasterizer;
    float subjectX = 0.5f, subjectY = 0.5f;
    // A tall cover's outer eighths are cut off where profiles show it at 3:4,
    // and the app's own signs lie over its lowest part.
    // Laid out as if nothing had been moved, so that moving one part never makes
    // another jump: only the picture itself is taken from the moved place.
    Crop shown;
    const auto view = [&](std::size_t which, int across, int down, float zoom, float atX, float atY, float pushBack, float& x, float& y) {
        const ThumbnailShot& from = shots[which];
        const auto pw = static_cast<float>(from.picture.width), ph = static_cast<float>(from.picture.height);
        shown = cropAround(from, across, down, zoom, atX, atY);
        x = (from.focusX * pw - shown.left) / shown.width;
        y = (from.focusY * ph - shown.top) / shown.height;
        const float closer = std::clamp(edit.zoom[which], 0.5f, 4.0f);
        const ThumbnailEdit::Shift moved = edit.picture[which];
        if (closer != 1.0f || moved != ThumbnailEdit::Shift{}) {
            const float shape = static_cast<float>(across) / static_cast<float>(down);
            const float middleX = shown.left + shown.width * 0.5f, middleY = shown.top + shown.height * 0.5f;
            shown.width = std::min({shown.width / closer, pw, ph * shape});
            shown.height = shown.width / shape;
            shown.left = std::clamp(middleX - shown.width * (0.5f + moved.x), 0.0f, pw - shown.width);
            // Out of the game's own signs along the edges, unless it is zoomed out so far that they must show.
            const bool clear = shown.height <= ph * (1.0f - kTopStrip - kBottomStrip) + 0.5f;
            const float highest = clear ? ph * kTopStrip : 0.0f, lowest = clear ? ph * (1.0f - kBottomStrip) : ph;
            shown.top = std::clamp(middleY - shown.height * (0.5f + moved.y), highest, std::max(highest, lowest - shown.height));
        }
        float ignoreX = 0, ignoreY = 0;
        return developed(from, shown, across, down, brand, pushBack, ignoreX, ignoreY, edit);
    };
    ThumbnailHandles parts;
    const auto part = [&](float x, float y, float halfWidth, float halfHeight) { return ThumbnailHandles::Part{true, x / w, y / h, halfWidth / w, halfHeight / h}; };
    const auto done = [&](Image image) {
        if (handles) *handles = parts;
        return image;
    };
    const float larger = std::clamp(edit.wordsSize, 0.3f, 2.5f);
    const auto block = [&](float across, float down, std::size_t lines) { return stacked(rasterizer, words, brand, across * larger, down * larger, lines, error); };
    // The shade under the words stays behind when they are moved well away from it.
    const float shaded = 1.0f - smooth(0.05f, 0.25f, std::hypot(edit.words.x, edit.words.y));
    const auto placeWords = [&](Image& image, const Block& text, float x, float y, float align) {
        x += edit.words.x * w, y += edit.words.y * h;
        drawBlock(image, text, x, y, align, brand);
        parts.words = part(x + text.width * 0.5f, y + text.height * 0.5f, text.width * 0.5f, text.height * 0.5f);
    };
    const auto tiltWords = [&](Image& image, const Block& text, Point middle, float degrees) {
        middle.x += edit.words.x * w, middle.y += edit.words.y * h;
        drawTilted(image, text, middle, degrees);
        parts.words = part(middle.x, middle.y, text.width * 0.5f, text.height * 0.5f);
    };
    const float topEdge = tall ? h * 0.15f : h * 0.07f, bottomEdge = tall ? h * 0.80f : h * 0.93f;

    if (design == ThumbnailDesign::TwoMoments) {
        float ignoreX = 0, ignoreY = 0;
        Image out, other;
        const float zoom = wide ? 1.5f : 1.0f;
        if (tall) {
            // One above the other, each filling a little over half.
            const int half = static_cast<int>(h * 0.58f);
            out = Image(width, height);
            const Image upperShot = view(0, width, half, 1.25f, 0.5f, 0.55f, 0.6f, ignoreX, ignoreY);
            const Image lowerShot = view(1, width, half, 1.25f, 0.5f, 0.55f, 0.6f, ignoreX, ignoreY);
            const int from = height - half;
            for (int y = 0; y < height; ++y) {
                for (int x = 0; x < width; ++x) {
                    const float slash = h * 0.5f + (0.5f - static_cast<float>(x) / w) * h * 0.09f;
                    const bool above = static_cast<float>(y) < slash;
                    put(out, x, y, above ? pixel(upperShot, x, y) : pixel(lowerShot, x, y - from));
                }
            }
        } else {
            out = view(0, width, height, zoom, 0.25f, 0.56f, 0.6f, ignoreX, ignoreY);
            other = view(1, width, height, zoom, 0.75f, 0.56f, 0.6f, ignoreX, ignoreY);
            for (int y = 0; y < height; ++y) {
                const float slash = w * 0.5f + (0.5f - static_cast<float>(y) / h) * w * 0.14f;
                for (int x = static_cast<int>(std::max(0.0f, slash)); x < width; ++x) put(out, x, y, pixel(other, x, y));
            }
        }
        // The slash itself: the brand's color with a white heart.
        const float thick = std::min(w, h) * 0.022f;
        const Rgb accent = rgb(brand.primary);
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                const float away = tall ? std::fabs(static_cast<float>(y) - (h * 0.5f + (0.5f - static_cast<float>(x) / w) * h * 0.09f))
                                        : std::fabs(static_cast<float>(x) - (w * 0.5f + (0.5f - static_cast<float>(y) / h) * w * 0.14f));
                if (away > thick * 1.5f) continue;
                Rgb c = mix(pixel(out, x, y), accent, 1.0f - smooth(thick, thick * 1.12f, away));
                c = mix(c, {255, 255, 255}, 1.0f - smooth(thick * 0.34f, thick * 0.46f, away));
                put(out, x, y, c);
            }
        }
        if (!words.empty()) {
            const Block text = block(w * (wide ? 0.62f : 0.82f), h * (tall ? 0.13f : 0.22f), 1);
            if (text.lines.empty()) return {};
            const float y = tall ? h * 0.5f - text.height / 2.0f : bottomEdge - text.height;
            if (!tall) shadeSide(out, 0, 0, 0.88f, 0.62f, 0.55f * shaded);
            placeWords(out, text, (w - text.width) / 2.0f, y, 0.5f);
        }
        return done(std::move(out));
    }

    const ThumbnailShot& shot = shots[0];
    if (design == ThumbnailDesign::CloseUp) {
        return done(view(0, width, height, wide ? 2.2f : 1.3f, 0.5f, 0.52f, 0.75f, subjectX, subjectY));
    }
    if (design == ThumbnailDesign::BigHit) {
        if (!wide) {
            // Words above, the blow under them.
            Image out = view(0, width, height, tall ? 1.12f : 1.3f, 0.5f, 0.62f, 0.8f, subjectX, subjectY);
            const Block text = block(w * 0.86f, h * (tall ? 0.24f : 0.32f), 3);
            if (!words.empty() && text.lines.empty()) return {};
            if (!words.empty()) {
                shadeSide(out, 0, 0, 0.0f, tall ? 0.52f : 0.5f, 0.6f * shaded);
                placeWords(out, text, (w - text.width) / 2.0f, topEdge, 0.5f);
            }
            return done(std::move(out));
        }
        // On whichever side leaves the picture the most room beyond the subject.
        const bool subjectRight = shot.focusX >= 0.5f;
        Image out = view(0, width, height, 1.75f, words.empty() ? 0.5f : subjectRight ? 0.70f : 0.30f, 0.54f, 0.85f, subjectX, subjectY);
        if (words.empty()) return done(std::move(out));
        const Block text = block(w * 0.42f, h * 0.72f, 3);
        if (text.lines.empty()) return {};
        const bool wordsLeft = subjectX >= 0.5f;
        if (wordsLeft) shadeSide(out, 0.30f, 0.62f, 0, 0, 0.62f * shaded);
        else shadeSide(out, 0.70f, 0.38f, 0, 0, 0.62f * shaded);
        // (The lower right corner is where the video's length is shown.)
        const float y = wordsLeft ? (h - text.height) / 2.0f : std::min((h - text.height) / 2.0f, h * 0.84f - text.height);
        placeWords(out, text, wordsLeft ? w * 0.045f : w * 0.955f - text.width, std::max(y, h * 0.05f), wordsLeft ? 0.0f : 1.0f);
        return done(std::move(out));
    }
    if (design == ThumbnailDesign::ClickbaitCircle) {
        const float atX = !wide ? 0.5f : shot.focusX >= 0.5f ? 0.70f : 0.30f;
        Image out = view(0, width, height, wide ? 1.75f : tall ? 1.1f : 1.25f, atX, 0.6f, 0.6f, subjectX, subjectY);
        const float lift = wide ? 0.15f : tall ? 0.075f : 0.10f;  // from the middle of the action up to fists and faces
        const float thick = std::min(w, h) * 0.034f;
        float radius = h * (wide ? 0.27f : tall ? 0.15f : 0.20f);
        Point center{std::clamp(subjectX * w, radius * 0.9f, w - radius * 0.9f), std::clamp((subjectY - lift) * h, radius, h * 0.95f - radius)};
        const bool wordsLeft = center.x >= w * 0.5f;
        // The arrow comes from under the words, and points at the circle wherever that is.
        const float side = wordsLeft ? -1.0f : 1.0f;
        Point tail = wide ? Point{wordsLeft ? w * 0.10f : w * 0.90f, h * 0.80f}
                          : Point{std::clamp(center.x + side * w * 0.42f, w * 0.06f, w * 0.94f), std::min(center.y + radius + h * 0.17f, h * 0.88f)};
        tail.x += edit.arrow.x * w, tail.y += edit.arrow.y * h;
        center.x += edit.circle.x * w, center.y += edit.circle.y * h;
        radius *= std::clamp(edit.circleSize, 0.3f, 2.5f);
        const float shaft = std::min(w, h) * (wide ? 0.085f : 0.06f);
        if (edit.showCircle) {
            drawRing(out, center, radius, thick);
            parts.circle = part(center.x, center.y, radius, radius);
        }
        if (edit.showArrow) {
            const float apart = std::max(std::hypot(tail.x - center.x, tail.y - center.y), 1.0f), gap = edit.showCircle ? radius + thick * 1.1f : 0.0f;
            if (apart - gap > shaft) drawArrow(out, tail, {center.x + (tail.x - center.x) / apart * gap, center.y + (tail.y - center.y) / apart * gap}, shaft);
            parts.arrow = part(tail.x, tail.y, shaft, shaft);
        }
        if (!words.empty()) {
            const Block text = block(w * (wide ? 0.38f : 0.78f), h * (wide ? 0.46f : tall ? 0.20f : 0.26f), 2);
            if (text.lines.empty()) return {};
            tiltWords(out, text, {wide ? (wordsLeft ? w * 0.235f : w * 0.765f) : w * 0.5f, wide ? h * 0.35f : (tall ? topEdge : h * 0.09f) + text.height * 0.5f}, wordsLeft ? -5.0f : 5.0f);
        }
        return done(std::move(out));
    }
    if (design == ThumbnailDesign::ClickbaitZoom) {
        const bool phone = height * 2 > width * 3;
        const float atX = shot.focusX >= 0.5f ? (wide ? 0.74f : 0.80f) : (wide ? 0.26f : 0.20f);
        Image out = view(0, width, height, wide ? 1.3f : 1.0f, atX, 0.68f, 0.45f, subjectX, subjectY);
        const float thick = std::min(w, h) * 0.03f;
        float radius = std::min(w, h) * (wide ? 0.32f : phone ? 0.34f : 0.26f);
        const float small = radius * 0.42f * std::clamp(edit.spotSize, 0.3f, 2.5f);
        Point spot{subjectX * w, (subjectY - 0.13f) * h};
        const bool loupeLeft = spot.x >= w * 0.5f;
        Point center{loupeLeft ? radius + thick * 1.6f : w - radius - thick * 1.6f, wide ? h * 0.60f : phone ? h * 0.44f : tall ? h * 0.52f : h * 0.56f};
        spot.x += edit.spot.x * w, spot.y += edit.spot.y * h;
        center.x += edit.circle.x * w, center.y += edit.circle.y * h;
        radius *= std::clamp(edit.circleSize, 0.3f, 2.5f);
        // The large circle holds exactly what the small one is around.
        const int size = static_cast<int>(radius * 2.0f);
        const float scaleX = shown.width / w, scaleY = shown.height / h;
        const Crop within{shown.left + (spot.x - small) * scaleX, shown.top + (spot.y - small) * scaleY, small * 2.0f * scaleX, small * 2.0f * scaleY};
        float ignoreX = 0, ignoreY = 0;
        const Image close = developed(shot, within, size, size, brand, 0.0f, ignoreX, ignoreY, edit);
        parts.spot = part(spot.x, spot.y, small, small);
        parts.circle = part(center.x, center.y, radius, radius);
        drawRing(out, spot, small, thick * 0.6f);
        // From the small circle to the large one, when there is room between them.
        const float apart = std::max(std::hypot(center.x - spot.x, center.y - spot.y), 1.0f), from = small + thick, until = apart - radius - thick * 0.9f;
        if (edit.showArrow && until - from > thick * 3.0f) {
            const Point along{(center.x - spot.x) / apart, (center.y - spot.y) / apart};
            drawArrow(out, {spot.x + along.x * from, spot.y + along.y * from}, {spot.x + along.x * until, spot.y + along.y * until}, thick * 1.7f);
        }
        for (int y = 0; y < size; ++y) {
            for (int x = 0; x < size; ++x) {
                const int tx = static_cast<int>(center.x - radius) + x, ty = static_cast<int>(center.y - radius) + y;
                if (tx < 0 || ty < 0 || tx >= width || ty >= height) continue;
                if (std::hypot(static_cast<float>(x) - radius, static_cast<float>(y) - radius) < radius) put(out, tx, ty, pixel(close, x, y));
            }
        }
        drawRing(out, center, radius, thick);
        if (!words.empty()) {
            const Block text = block(w * (wide ? 0.66f : 0.80f), h * (wide ? 0.19f : tall ? 0.13f : 0.20f), 1);
            if (text.lines.empty()) return {};
            tiltWords(out, text, {w * 0.5f, (tall ? topEdge : h * 0.06f) + text.height * 0.5f}, -2.5f);
        }
        return done(std::move(out));
    }
    // The whole fight, under its title (the fighters stand on the ground, in the lower half).
    Image out;
    const bool phone = height * 2 > width * 3;
    if (phone) {
        // As wide a view as a tall cover allows: a band across it, on itself out of focus.
        const int band = static_cast<int>(w * 1.06f), from = static_cast<int>(h * 0.36f);
        const Image scene = view(0, width, band, 1.0f, 0.5f, 0.6f, 0.35f, subjectX, subjectY);
        const Image soft = softened(scene);
        out = Image(width, height);
        const float edge = w * 0.008f;
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                const auto row = static_cast<float>(y - from);
                if (row >= 0 && y - from < band) {
                    put(out, x, y, pixel(scene, x, y - from));
                } else if (row >= -edge && row < static_cast<float>(band) + edge) {
                    put(out, x, y, rgb(brand.primary));
                } else {
                    const float u = 0.2f + 0.6f * static_cast<float>(x) / w;
                    const Rgb c = sample(soft, u * static_cast<float>(soft.width), static_cast<float>(y) / h * static_cast<float>(soft.height));
                    put(out, x, y, {c.r * 0.38f, c.g * 0.38f, c.b * 0.38f});
                }
            }
        }
    } else {
        out = view(0, width, height, 1.0f, 0.5f, 0.66f, 0.5f, subjectX, subjectY);
    }
    if (!words.empty()) {
        const Block text = block(w * (wide ? 0.56f : 0.84f), h * (wide ? 0.34f : phone ? 0.19f : 0.26f), phone ? 3 : 2);
        if (text.lines.empty()) return {};
        if (!phone) shadeSide(out, 0, 0, 0.12f, 0.55f, 0.72f * shaded);
        // Clear of the subject: over the emptier side.
        const float x = wide ? (subjectX >= 0.5f ? w * 0.045f : w * 0.955f - text.width) : (w - text.width) / 2.0f;
        placeWords(out, text, x, phone ? h * 0.345f - text.height : h * 0.07f, wide ? (subjectX >= 0.5f ? 0.0f : 1.0f) : 0.5f);
    }
    return done(std::move(out));
}

}  // namespace tbr::graphics
