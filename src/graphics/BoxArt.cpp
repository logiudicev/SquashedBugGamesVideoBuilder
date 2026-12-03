#include "graphics/BoxArt.hpp"

#include "graphics/TextRaster.hpp"
#include "media/ImageFile.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <vector>

namespace tbr::graphics {
namespace {

// ---------------------------------------------------------------------------
// Color and pictures in linear light
// ---------------------------------------------------------------------------
struct Rgb {
    float r = 0, g = 0, b = 0;
    Rgb operator*(float k) const { return {r * k, g * k, b * k}; }
    Rgb operator+(Rgb o) const { return {r + o.r, g + o.g, b + o.b}; }
};

float toLinear(float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); }
float toDisplay(float v) {
    v = std::clamp(v, 0.0f, 1.0f);
    return v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
}
const std::array<float, 256>& linearTable() {
    static const std::array<float, 256> table = [] {
        std::array<float, 256> t{};
        for (std::size_t i = 0; i < t.size(); ++i) t[i] = toLinear(static_cast<float>(i) / 255.0f);
        return t;
    }();
    return table;
}
Rgb linear(Color c) { return {linearTable()[c.r], linearTable()[c.g], linearTable()[c.b]}; }
Rgb mix(Rgb a, Rgb b, float t) { return a * (1.0f - t) + b * t; }
float smooth(float edge0, float edge1, float x) {
    const float t = std::clamp((x - edge0) / (edge1 - edge0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

/// A picture with premultiplied alpha, in linear light.
struct Picture {
    int w = 0, h = 0;
    std::vector<float> px;  // r, g, b, a
    Picture() = default;
    Picture(int width, int height) : w(width), h(height), px(static_cast<std::size_t>(width) * height * 4, 0.0f) {}
    float* at(int x, int y) { return px.data() + (static_cast<std::size_t>(y) * w + x) * 4; }
    const float* at(int x, int y) const { return px.data() + (static_cast<std::size_t>(y) * w + x) * 4; }
    bool empty() const { return px.empty(); }

    void fill(Rgb c, float alpha = 1.0f) {
        for (std::size_t i = 0; i < px.size(); i += 4) {
            px[i] = c.r * alpha, px[i + 1] = c.g * alpha, px[i + 2] = c.b * alpha, px[i + 3] = alpha;
        }
    }
    /// Blends a premultiplied color over one pixel.
    void over(int x, int y, Rgb c, float alpha) {
        if (x < 0 || y < 0 || x >= w || y >= h || alpha <= 0.0f) return;
        float* p = at(x, y);
        const float keep = 1.0f - alpha;
        p[0] = c.r * alpha + p[0] * keep, p[1] = c.g * alpha + p[1] * keep, p[2] = c.b * alpha + p[2] * keep;
        p[3] = alpha + p[3] * keep;
    }
    void fillRect(int x0, int y0, int x1, int y1, Rgb c, float alpha = 1.0f) {
        for (int y = std::max(0, y0); y < std::min(h, y1); ++y) {
            for (int x = std::max(0, x0); x < std::min(w, x1); ++x) over(x, y, c, alpha);
        }
    }
    /// Bilinear sample at a position in pixels (pixel centers at .5); clamps at the edges.
    void sample(float x, float y, float out[4]) const {
        x = std::clamp(x - 0.5f, 0.0f, static_cast<float>(w - 1));
        y = std::clamp(y - 0.5f, 0.0f, static_cast<float>(h - 1));
        const int x0 = static_cast<int>(x), y0 = static_cast<int>(y);
        const int x1 = std::min(x0 + 1, w - 1), y1 = std::min(y0 + 1, h - 1);
        const float fx = x - static_cast<float>(x0), fy = y - static_cast<float>(y0);
        const float *a = at(x0, y0), *b = at(x1, y0), *c = at(x0, y1), *d = at(x1, y1);
        for (int i = 0; i < 4; ++i) {
            out[i] = (a[i] * (1 - fx) + b[i] * fx) * (1 - fy) + (c[i] * (1 - fx) + d[i] * fx) * fy;
        }
    }
};

Picture fromImage(const media::Image& image) {
    Picture out(image.width, image.height);
    const auto& table = linearTable();
    for (std::size_t i = 0; i < image.pixels.size(); i += 4) {
        const float a = static_cast<float>(image.pixels[i + 3]) / 255.0f;
        out.px[i] = table[image.pixels[i]] * a;
        out.px[i + 1] = table[image.pixels[i + 1]] * a;
        out.px[i + 2] = table[image.pixels[i + 2]] * a;
        out.px[i + 3] = a;
    }
    return out;
}

/// Resamples the rectangle (sx, sy, sw, sh) of `source` to a new size by
/// averaging the area each new pixel covers, which is right for both shrinking
/// (no shimmer) and modest enlarging.
Picture resample(const Picture& source, double sx, double sy, double sw, double sh, int width, int height) {
    Picture out(width, height);
    // Horizontal pass into a temporary, then vertical.
    Picture temp(width, source.h);
    const auto pass = [](const float* in, int inCount, int inStride, float* outRow, int outCount, int outStride, double start,
                         double length) {
        const double step = length / outCount;
        for (int o = 0; o < outCount; ++o) {
            const double a = start + o * step, b = a + step;
            float sum[4] = {0, 0, 0, 0};
            double weight = 0;
            if (step <= 1.0) {  // enlarging: interpolate
                const double c = std::clamp((a + b) / 2.0 - 0.5, 0.0, static_cast<double>(inCount - 1));
                const int i0 = static_cast<int>(c), i1 = std::min(i0 + 1, inCount - 1);
                const auto f = static_cast<float>(c - i0);
                for (int k = 0; k < 4; ++k) sum[k] = in[i0 * inStride + k] * (1 - f) + in[i1 * inStride + k] * f;
                weight = 1;
            } else {
                for (int i = std::max(0, static_cast<int>(std::floor(a))); i < std::min(inCount, static_cast<int>(std::ceil(b))); ++i) {
                    const double cover = std::min<double>(b, i + 1) - std::max<double>(a, i);
                    if (cover <= 0) continue;
                    for (int k = 0; k < 4; ++k) sum[k] += in[i * inStride + k] * static_cast<float>(cover);
                    weight += cover;
                }
            }
            if (weight > 0) {
                for (int k = 0; k < 4; ++k) outRow[o * outStride + k] = sum[k] / static_cast<float>(weight);
            }
        }
    };
    for (int y = 0; y < source.h; ++y) pass(source.at(0, y), source.w, 4, temp.at(0, y), width, 4, sx, sw);
    for (int x = 0; x < width; ++x) pass(temp.at(x, 0), temp.h, temp.w * 4, out.at(x, 0), height, width * 4, sy, sh);
    return out;
}

/// The part of `source` with the target's shape, centered on (focusX, focusY)
/// as fractions, scaled to fill the target.
Picture cover(const Picture& source, int width, int height, double focusX = 0.5, double focusY = 0.5) {
    const double shape = static_cast<double>(width) / height;
    double sw = source.w, sh = source.h;
    if (sw / sh > shape) sw = sh * shape;
    else sh = sw / shape;
    const double sx = std::clamp(source.w * focusX - sw / 2.0, 0.0, source.w - sw);
    const double sy = std::clamp(source.h * focusY - sh / 2.0, 0.0, source.h - sh);
    return resample(source, sx, sy, sw, sh, width, height);
}

void drawPicture(Picture& target, const Picture& picture, int x, int y, float opacity = 1.0f) {
    for (int row = 0; row < picture.h; ++row) {
        for (int col = 0; col < picture.w; ++col) {
            const int tx = x + col, ty = y + row;
            if (tx < 0 || ty < 0 || tx >= target.w || ty >= target.h) continue;
            const float* s = picture.at(col, row);
            float* d = target.at(tx, ty);
            const float keep = 1.0f - s[3] * opacity;
            for (int k = 0; k < 4; ++k) d[k] = s[k] * opacity + d[k] * keep;
        }
    }
}

/// Three box blurs, which is close to a Gaussian of the given radius.
void blur(std::vector<float>& values, int w, int h, int channels, int radius) {
    if (radius < 1) return;
    std::vector<float> temp(values.size());
    const auto pass = [&](const std::vector<float>& in, std::vector<float>& out, bool horizontal) {
        const int outer = horizontal ? h : w, inner = horizontal ? w : h;
        const int stride = (horizontal ? 1 : w) * channels;
        for (int o = 0; o < outer; ++o) {
            const std::size_t base = static_cast<std::size_t>(horizontal ? o * w : o) * channels;
            for (int c = 0; c < channels; ++c) {
                double sum = 0;
                const auto value = [&](int i) { return in[base + static_cast<std::size_t>(std::clamp(i, 0, inner - 1)) * stride + c]; };
                for (int i = -radius; i <= radius; ++i) sum += value(i);
                for (int i = 0; i < inner; ++i) {
                    out[base + static_cast<std::size_t>(i) * stride + c] = static_cast<float>(sum / (2 * radius + 1));
                    sum += value(i + radius + 1) - value(i - radius);
                }
            }
        }
    };
    for (int i = 0; i < 3; ++i) {
        pass(values, temp, true);
        pass(temp, values, false);
    }
}

// ---------------------------------------------------------------------------
// Text
// ---------------------------------------------------------------------------
struct TextBlock {
    TextBitmap bitmap;
    float width() const { return bitmap.blockWidth; }
    float height() const { return bitmap.blockHeight; }
};

/// Rasterizes text at the largest size up to `size` at which its block fits in `maxWidth`.
TextBlock fitText(TextRasterizer& rasterizer, const std::string& text, TextStyle style, float maxWidth) {
    std::string error;
    TextBlock block;
    block.bitmap = rasterizer.rasterize(text, style, error);
    if (!block.bitmap.empty() && block.bitmap.blockWidth > maxWidth) {
        style.size *= maxWidth / block.bitmap.blockWidth;
        style.shadowBlur *= maxWidth / block.bitmap.blockWidth;
        block.bitmap = rasterizer.rasterize(text, style, error);
    }
    return block;
}

/// Draws a text block with its top-left corner at (x, y).
void drawText(Picture& target, const TextBlock& block, float x, float y, Rgb color, Rgb shadowColor = {}, float shadowAlpha = 0.0f) {
    const TextBitmap& b = block.bitmap;
    const int ox = static_cast<int>(std::lround(x)) + b.offsetX, oy = static_cast<int>(std::lround(y)) + b.offsetY;
    for (int row = 0; row < b.height; ++row) {
        for (int col = 0; col < b.width; ++col) {
            const std::size_t i = static_cast<std::size_t>(row) * b.width + col;
            if (shadowAlpha > 0.0f && !b.shadow.empty()) target.over(ox + col, oy + row, shadowColor, static_cast<float>(b.shadow[i]) / 255.0f * shadowAlpha);
            target.over(ox + col, oy + row, color, static_cast<float>(b.fill[i]) / 255.0f);
        }
    }
}

std::string upper(std::string text) {
    for (char& c : text) {
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    }
    return text;
}

// ---------------------------------------------------------------------------
// Geometry
// ---------------------------------------------------------------------------
struct Vec2 {
    double x = 0, y = 0;
};
struct Vec3 {
    double x = 0, y = 0, z = 0;
};

/// Maps the unit square to a four-sided shape and back (a projective map).
struct Projection {
    std::array<double, 9> m{};    // unit square -> shape
    std::array<double, 9> inv{};  // shape -> unit square

    /// Corners in the order: top-left, top-right, bottom-right, bottom-left.
    explicit Projection(const std::array<Vec2, 4>& q) {
        const double dx1 = q[1].x - q[2].x, dx2 = q[3].x - q[2].x, sx = q[0].x - q[1].x + q[2].x - q[3].x;
        const double dy1 = q[1].y - q[2].y, dy2 = q[3].y - q[2].y, sy = q[0].y - q[1].y + q[2].y - q[3].y;
        const double det = dx1 * dy2 - dx2 * dy1;
        const double g = (sx * dy2 - dx2 * sy) / det, h = (dx1 * sy - sx * dy1) / det;
        m = {q[1].x - q[0].x + g * q[1].x, q[3].x - q[0].x + h * q[3].x, q[0].x,
             q[1].y - q[0].y + g * q[1].y, q[3].y - q[0].y + h * q[3].y, q[0].y,
             g, h, 1.0};
        inv = {m[4] * m[8] - m[5] * m[7], m[2] * m[7] - m[1] * m[8], m[1] * m[5] - m[2] * m[4],
               m[5] * m[6] - m[3] * m[8], m[0] * m[8] - m[2] * m[6], m[2] * m[3] - m[0] * m[5],
               m[3] * m[7] - m[4] * m[6], m[1] * m[6] - m[0] * m[7], m[0] * m[4] - m[1] * m[3]};
    }
    /// Returns false when the point is behind the shape's plane horizon.
    bool toUnit(double x, double y, double& u, double& v) const {
        const double w = inv[6] * x + inv[7] * y + inv[8];
        if (std::abs(w) < 1e-12) return false;
        u = (inv[0] * x + inv[1] * y + inv[2]) / w;
        v = (inv[3] * x + inv[4] * y + inv[5]) / w;
        return true;
    }
};

/// What a face looks like at (u, v): a multiplier on its picture, light added
/// on top, and how solid it is.
struct Shade {
    float multiply = 1.0f;
    float add = 0.0f;
    float opacity = 1.0f;
};

/// Draws `texture` onto the four-sided shape `corners` of `target`.
template <typename ShadeFn>
void drawFace(Picture& target, const Picture& texture, const std::array<Vec2, 4>& corners, ShadeFn&& shade) {
    const Projection projection(corners);
    double minX = corners[0].x, maxX = minX, minY = corners[0].y, maxY = minY;
    for (const Vec2& c : corners) {
        minX = std::min(minX, c.x), maxX = std::max(maxX, c.x), minY = std::min(minY, c.y), maxY = std::max(maxY, c.y);
    }
    for (int y = std::max(0, static_cast<int>(minY)); y <= std::min(target.h - 1, static_cast<int>(maxY)); ++y) {
        for (int x = std::max(0, static_cast<int>(minX)); x <= std::min(target.w - 1, static_cast<int>(maxX)); ++x) {
            double u = 0, v = 0;
            if (!projection.toUnit(x + 0.5, y + 0.5, u, v) || u < 0.0 || u > 1.0 || v < 0.0 || v > 1.0) continue;
            float s[4];
            texture.sample(static_cast<float>(u * texture.w), static_cast<float>(v * texture.h), s);
            const Shade look = shade(static_cast<float>(u), static_cast<float>(v));
            const float alpha = s[3] * look.opacity;
            float* d = target.at(x, y);
            const float keep = 1.0f - alpha;
            for (int k = 0; k < 3; ++k) d[k] = (s[k] * look.multiply + look.add * s[3]) * look.opacity + d[k] * keep;
            d[3] = alpha + d[3] * keep;
        }
    }
}

/// How close (u, v) is to the border of a face, for a worn-cardboard edge
/// highlight: 1 on the edge, 0 a little way in.
float edgeGlow(float u, float v, float widthU, float widthV) {
    const float du = std::min(u, 1.0f - u) / widthU, dv = std::min(v, 1.0f - v) / widthV;
    return 1.0f - std::clamp(std::min(du, dv), 0.0f, 1.0f);
}

// ---------------------------------------------------------------------------
// The box's printed faces
// ---------------------------------------------------------------------------
struct Faces {
    Picture front, spine, top;
};

/// A small tile holding the studio logo, or the studio name when there is no logo.
Picture studioTile(const Picture& logo, const BrandConfig& brand, TextRasterizer& text, int height, int maxWidth) {
    if (!logo.empty()) {
        const int width = std::min(maxWidth, static_cast<int>(std::lround(height * static_cast<double>(logo.w) / logo.h)));
        return cover(logo, std::max(1, width), height);
    }
    TextStyle style;
    style.font = brand.bodyFont;
    style.size = static_cast<float>(height) * 0.42f;
    style.tracking = 60;
    const TextBlock name = fitText(text, upper(brand.studioName), style, static_cast<float>(maxWidth));
    Picture tile(std::max(1, static_cast<int>(std::ceil(name.width()))), height);
    drawText(tile, name, 0, (static_cast<float>(height) - name.height()) / 2.0f, linear(brand.text));
    return tile;
}

Faces printFaces(const BrandConfig& brand, const Picture& keyArt, const Picture& logo, TextRasterizer& text, int frontW, int frontH,
                 int depth) {
    const Rgb primary = linear(brand.primary), accent = linear(brand.secondary), ink = linear(brand.text), dark = linear(brand.shadow);
    const Rgb deep = mix(dark, primary, 0.22f);
    const std::string title = upper(brand.gameTitle);
    Faces faces;

    // --- front cover ---------------------------------------------------------
    faces.front = Picture(frontW, frontH);
    const int band = static_cast<int>(std::lround(frontH * 0.095));  // top and bottom strips
    const int artH = frontH - 2 * band;
    if (!keyArt.empty()) {
        drawPicture(faces.front, cover(keyArt, frontW, artH), 0, band);
    } else {
        // No key art: a brand-colored cover with the title set in type.
        for (int y = band; y < band + artH; ++y) {
            const float t = static_cast<float>(y - band) / static_cast<float>(artH);
            faces.front.fillRect(0, y, frontW, y + 1, mix(deep, primary, t * t * 0.8f));
        }
        TextStyle style;
        style.font = brand.displayFont;
        style.size = static_cast<float>(frontW) * 0.30f;
        style.lineSpacing = 0.95f;
        style.shadowBlur = static_cast<float>(frontW) * 0.02f;
        style.shadowOffsetY = static_cast<float>(frontW) * 0.012f;
        std::string stacked = title;
        if (const auto colon = stacked.find(": "); colon != std::string::npos) stacked.replace(colon, 2, "\n");
        const TextBlock block = fitText(text, stacked, style, static_cast<float>(frontW) * 0.84f);
        drawText(faces.front, block, (static_cast<float>(frontW) - block.width()) / 2.0f,
                 static_cast<float>(band) + (static_cast<float>(artH) - block.height()) / 2.0f, ink, dark, 0.8f);
    }
    // Top strip: the studio presents.
    faces.front.fillRect(0, 0, frontW, band, deep);
    faces.front.fillRect(0, band - std::max(2, band / 14), frontW, band, primary);
    {
        TextStyle style;
        style.font = brand.bodyFont;
        style.size = static_cast<float>(band) * 0.36f;
        style.tracking = 220;
        const TextBlock block = fitText(text, upper(brand.studioName), style, static_cast<float>(frontW) * 0.86f);
        drawText(faces.front, block, (static_cast<float>(frontW) - block.width()) / 2.0f, (static_cast<float>(band) * 0.92f - block.height()) / 2.0f, ink);
    }
    // Bottom strip: logo tile at the left, a line of copy at the right.
    const int bottomY = frontH - band;
    faces.front.fillRect(0, bottomY, frontW, frontH, deep);
    faces.front.fillRect(0, bottomY, frontW, bottomY + std::max(2, band / 14), accent);
    const int pad = band / 6;
    const Picture tile = studioTile(logo, brand, text, band - 2 * pad - std::max(2, band / 14), frontW / 2);
    drawPicture(faces.front, tile, pad * 2, bottomY + std::max(2, band / 14) + pad);
    {
        const std::string copy = !brand.tagline.empty() ? upper(brand.tagline)
                                 : !brand.featureCallouts.empty() ? upper(brand.featureCallouts.front())
                                                                  : title;
        TextStyle style;
        style.font = brand.displayFont;
        style.size = static_cast<float>(band) * 0.42f;
        style.tracking = 40;
        const float room = static_cast<float>(frontW - tile.w - pad * 6);
        const TextBlock block = fitText(text, copy, style, room);
        drawText(faces.front, block, static_cast<float>(frontW - pad * 2) - block.width(),
                 static_cast<float>(bottomY) + (static_cast<float>(band) * 1.06f - block.height()) / 2.0f, ink);
    }

    // --- spine: drawn lying on its side, its left end is the top of the box ---
    faces.spine = Picture(frontH, depth);
    for (int x = 0; x < frontH; ++x) {
        const float t = static_cast<float>(x) / static_cast<float>(frontH);
        faces.spine.fillRect(x, 0, x + 1, depth, mix(deep, primary, smooth(0.15f, 1.0f, t) * 0.75f));
    }
    faces.spine.fillRect(0, 0, band, depth, deep);
    faces.spine.fillRect(band - std::max(2, band / 14), 0, band, depth, primary);
    faces.spine.fillRect(bottomY, 0, bottomY + std::max(2, band / 14), depth, accent);
    faces.spine.fillRect(bottomY + std::max(2, band / 14), 0, frontH, depth, deep);
    {
        TextStyle style;
        style.font = brand.displayFont;
        style.size = static_cast<float>(depth) * 0.56f;
        style.tracking = 30;
        style.shadowBlur = static_cast<float>(depth) * 0.05f;
        style.shadowOffsetY = static_cast<float>(depth) * 0.03f;
        const TextBlock block = fitText(text, title, style, static_cast<float>(artH) * 0.9f);
        drawText(faces.spine, block, static_cast<float>(band) + (static_cast<float>(artH) - block.width()) / 2.0f,
                 (static_cast<float>(depth) - block.height()) / 2.0f, ink, dark, 0.7f);
        TextStyle small;
        small.font = brand.bodyFont;
        small.size = static_cast<float>(depth) * 0.16f;
        small.tracking = 120;
        std::string words = upper(brand.studioName);
        for (char& c : words) {
            if (c == ' ') c = '\n';
        }
        small.lineSpacing = 1.05f;
        const TextBlock studio = fitText(text, words, small, static_cast<float>(band) * 0.8f);
        drawText(faces.spine, studio, static_cast<float>(bottomY) + (static_cast<float>(band) * 1.06f - studio.width()) / 2.0f,
                 (static_cast<float>(depth) - studio.height()) / 2.0f, ink);
    }

    // --- top ------------------------------------------------------------------
    faces.top = Picture(frontW, depth);
    faces.top.fill(deep);
    {
        TextStyle style;
        style.font = brand.displayFont;
        style.size = static_cast<float>(depth) * 0.42f;
        style.tracking = 30;
        const TextBlock block = fitText(text, title, style, static_cast<float>(frontW) * 0.8f);
        drawText(faces.top, block, (static_cast<float>(frontW) - block.width()) / 2.0f, (static_cast<float>(depth) - block.height()) / 2.0f, ink);
    }
    return faces;
}

// ---------------------------------------------------------------------------
// The backdrop
// ---------------------------------------------------------------------------
float hashNoise(int x, int y) {
    auto n = static_cast<std::uint32_t>(x) * 374761393u + static_cast<std::uint32_t>(y) * 668265263u;
    n = (n ^ (n >> 13)) * 1274126177u;
    return static_cast<float>((n ^ (n >> 16)) & 0xFFFF) / 65535.0f;
}

void paintBackdrop(Picture& canvas, const BrandConfig& brand, const Picture& keyArt, double floorY) {
    const Rgb primary = linear(brand.primary), accent = linear(brand.secondary), dark = linear(brand.shadow);
    const int w = canvas.w, h = canvas.h;
    // A heavily blurred, darkened copy of the key art gives the wall some life.
    Picture wall;
    if (!keyArt.empty()) {
        Picture tiny = cover(keyArt, 96, std::max(1, 96 * h / w));
        blur(tiny.px, tiny.w, tiny.h, 4, 3);
        wall = std::move(tiny);
    }
    // Diagonal light streaks: where along the diagonal, how wide, how strong, which color.
    struct Streak {
        float center, width, strength;
        bool accent;
    };
    const std::array<Streak, 7> streaks{{{0.08f, 0.050f, 0.55f, false},
                                         {0.21f, 0.014f, 0.60f, true},
                                         {0.30f, 0.110f, 0.80f, false},
                                         {0.52f, 0.030f, 0.35f, false},
                                         {0.70f, 0.090f, 0.70f, false},
                                         {0.83f, 0.010f, 0.55f, true},
                                         {0.93f, 0.045f, 0.50f, false}}};
    const float slope = 0.46f;  // how far a streak leans, as a fraction of the height
    for (int y = 0; y < h; ++y) {
        const float fy = (static_cast<float>(y) + 0.5f) / static_cast<float>(h);
        for (int x = 0; x < w; ++x) {
            const float fx = (static_cast<float>(x) + 0.5f) / static_cast<float>(w);
            Rgb color = mix(dark * 0.5f, mix(dark, primary, 0.05f), fy);
            if (!wall.empty()) {
                float s[4];
                wall.sample(fx * static_cast<float>(wall.w), fy * static_cast<float>(wall.h), s);
                color = color + Rgb{s[0], s[1], s[2]} * 0.10f;
            }
            // Position across the streaks, measured along a leaning axis.
            const float across = (fx + (1.0f - fy) * slope * static_cast<float>(h) / static_cast<float>(w)) / (1.0f + slope * static_cast<float>(h) / static_cast<float>(w));
            for (const Streak& streak : streaks) {
                const float d = std::abs(across - streak.center) / streak.width;
                if (d >= 1.0f) continue;
                // Hard on one side, feathered on the other, like cut paper under light.
                const float body = across < streak.center ? smooth(1.0f, 0.82f, d) : smooth(1.0f, 0.0f, d);
                // Streaks fade toward the top and bottom of the frame.
                const float fade = 0.35f + 0.65f * smooth(0.0f, 0.5f, fy) * smooth(1.25f, 0.55f, fy);
                const float amount = body * streak.strength * fade;
                // Brand-color shards add light; the thin accent lines are solid so they keep their hue.
                color = streak.accent ? mix(color, accent * 0.85f, amount) : color + primary * (amount * 0.34f);
            }
            // Floor: darker, with a soft horizon.
            const float floorT = smooth(static_cast<float>(floorY) - 0.02f * static_cast<float>(h), static_cast<float>(floorY) + 0.02f * static_cast<float>(h), static_cast<float>(y));
            color = mix(color, color * 0.42f + dark * 0.2f, floorT);
            // Vignette.
            const float cx = fx - 0.5f, cy = fy - 0.5f;
            color = color * (1.0f - 0.75f * smooth(0.25f, 0.95f, std::sqrt(cx * cx * 1.2f + cy * cy * 1.6f)));
            float* p = canvas.at(x, y);
            p[0] = color.r, p[1] = color.g, p[2] = color.b, p[3] = 1.0f;
        }
    }
}

/// Adds a soft round glow.
void addGlow(Picture& canvas, double cx, double cy, double radius, Rgb color, float strength) {
    for (int y = std::max(0, static_cast<int>(cy - radius)); y < std::min(canvas.h, static_cast<int>(cy + radius)); ++y) {
        for (int x = std::max(0, static_cast<int>(cx - radius)); x < std::min(canvas.w, static_cast<int>(cx + radius)); ++x) {
            const double d = std::hypot(x - cx, y - cy) / radius;
            if (d >= 1.0) continue;
            const auto g = static_cast<float>((1.0 - d) * (1.0 - d)) * strength;
            float* p = canvas.at(x, y);
            p[0] += color.r * g, p[1] += color.g * g, p[2] += color.b * g;
        }
    }
}

/// Darkens the canvas under a four-sided footprint, blurred to a soft shadow.
void castShadow(Picture& canvas, const std::array<Vec2, 4>& footprint, int softness, float strength) {
    std::vector<float> mask(static_cast<std::size_t>(canvas.w) * canvas.h, 0.0f);
    const Projection projection(footprint);
    for (int y = 0; y < canvas.h; ++y) {
        for (int x = 0; x < canvas.w; ++x) {
            double u = 0, v = 0;
            if (projection.toUnit(x + 0.5, y + 0.5, u, v) && u >= 0.0 && u <= 1.0 && v >= 0.0 && v <= 1.0) {
                mask[static_cast<std::size_t>(y) * canvas.w + x] = 1.0f;
            }
        }
    }
    blur(mask, canvas.w, canvas.h, 1, softness);
    for (int y = 0; y < canvas.h; ++y) {
        for (int x = 0; x < canvas.w; ++x) {
            const float k = 1.0f - strength * mask[static_cast<std::size_t>(y) * canvas.w + x];
            float* p = canvas.at(x, y);
            p[0] *= k, p[1] *= k, p[2] *= k;
        }
    }
}

}  // namespace

media::Image renderBoxArt(const BrandConfig& brand, const BoxArtOptions& options, std::string& error) {
    error.clear();
    if (options.width < 160 || options.height < 90 || options.width > 7680 || options.height > 7680) {
        error = "the thumbnail size must be between 160 x 90 and 7680 x 7680";
        return {};
    }
    TextRasterizer text;
    {
        TextStyle probe;
        probe.font = brand.displayFont;
        probe.size = 32;
        std::string fontError;
        if (text.rasterize("A", probe, fontError).empty()) {
            error = "the thumbnail needs the brand's display font: " + fontError;
            return {};
        }
    }
    std::string ignored;  // a missing or unreadable picture just means the type-only layout
    Picture keyArt, logo;
    if (!brand.gameLogo.empty()) {
        if (const media::Image image = media::loadImage(brand.gameLogo, ignored); !image.empty()) keyArt = fromImage(image);
    }
    if (!brand.studioLogo.empty()) {
        if (const media::Image image = media::loadImage(brand.studioLogo, ignored); !image.empty()) logo = fromImage(image);
    }

    // Draw at three times the size (two for very large pictures) and average down.
    const int ss = static_cast<long long>(options.width) * options.height > 2600000 ? 2 : 3;
    const int w = options.width * ss, h = options.height * ss;
    Picture canvas(w, h);
    const bool hasHeadline = !options.headline.empty();

    // --- the box in space ------------------------------------------------------
    // A classic big box is about 8 x 10 x 2 inches. Units: the box is 1 tall.
    const double halfW = 0.40, halfH = 0.5, halfD = 0.105;
    const double turn = options.turnDegrees * std::numbers::pi / 180.0, tilt = options.tiltDegrees * std::numbers::pi / 180.0;
    const double distance = 2.7;                 // camera distance, in box heights
    // In a wide picture the box stands about 70 % of the frame tall, with any
    // headline beside it. In a tall one the width decides, and the headline
    // goes underneath.
    const bool tall = h > w;
    const double boxHeight = std::min(h * (tall && hasHeadline ? 0.56 : 0.72), w * 0.86);
    const double scale = boxHeight * distance;
    const double centerX = w * (hasHeadline && !tall ? 0.32 : 0.5), centerY = h * (tall && hasHeadline ? 0.40 : 0.49);
    const auto project = [&](Vec3 p) {
        // Turn about the vertical axis, then tilt toward the camera.
        // A positive turn swings the left edge toward the camera, showing the left side.
        const double x1 = p.x * std::cos(turn) - p.z * std::sin(turn), z1 = p.x * std::sin(turn) + p.z * std::cos(turn);
        const double y2 = p.y * std::cos(tilt) + z1 * std::sin(tilt), z2 = -p.y * std::sin(tilt) + z1 * std::cos(tilt);
        const double k = scale / (distance + z2);
        return Vec2{centerX + x1 * k, centerY - y2 * k};
    };
    // Corners: front face is z = -halfD (toward the camera), +y is up.
    const auto corner = [&](int sx, int sy, int sz) { return project({sx * halfW, sy * halfH, sz * halfD}); };
    const bool showLeft = options.turnDegrees >= 0.0;
    const int side = showLeft ? -1 : 1;
    const std::array<Vec2, 4> front{corner(-1, 1, -1), corner(1, 1, -1), corner(1, -1, -1), corner(-1, -1, -1)};
    // The spine picture lies on its side: its left end is the top of the box.
    // Seen from outside, the visible side face runs back (far edge) to front (near edge).
    const std::array<Vec2, 4> spine = showLeft
        ? std::array<Vec2, 4>{corner(side, 1, -1), corner(side, -1, -1), corner(side, -1, 1), corner(side, 1, 1)}
        : std::array<Vec2, 4>{corner(side, 1, 1), corner(side, -1, 1), corner(side, -1, -1), corner(side, 1, -1)};
    const std::array<Vec2, 4> top{corner(-1, 1, 1), corner(1, 1, 1), corner(1, 1, -1), corner(-1, 1, -1)};
    const auto mirrored = [&](int sx, int sy, int sz) { return project({sx * halfW, -halfH - (sy + 1) * halfH, sz * halfD}); };
    const std::array<Vec2, 4> frontMirror{mirrored(-1, 1, -1), mirrored(1, 1, -1), mirrored(1, -1, -1), mirrored(-1, -1, -1)};
    const std::array<Vec2, 4> spineMirror = showLeft
        ? std::array<Vec2, 4>{mirrored(side, 1, -1), mirrored(side, -1, -1), mirrored(side, -1, 1), mirrored(side, 1, 1)}
        : std::array<Vec2, 4>{mirrored(side, 1, 1), mirrored(side, -1, 1), mirrored(side, -1, -1), mirrored(side, 1, -1)};
    const std::array<Vec2, 4> footprint{corner(-1, -1, 1), corner(1, -1, 1), corner(1, -1, -1), corner(-1, -1, -1)};
    const double floorY = (footprint[0].y + footprint[1].y) / 2.0;  // the horizon sits at the back of the box

    // --- backdrop, glow, reflection, shadow, box --------------------------------
    paintBackdrop(canvas, brand, keyArt, floorY);
    addGlow(canvas, centerX, centerY, boxHeight * 0.85, linear(brand.primary), 0.16f);

    const int frontH = static_cast<int>(std::lround(front[3].y - front[0].y));
    const int frontW = std::max(8, static_cast<int>(std::lround(frontH * halfW / halfH)));
    const int depth = std::max(4, static_cast<int>(std::lround(frontH * halfD / halfH)));
    const Faces faces = printFaces(brand, keyArt, logo, text, frontW, std::max(8, frontH), depth);

    // The floor is glossy: a faint reflection, strongest where the box stands
    // (the mirrored pictures' far ends are the top of the box) and gone quickly.
    drawFace(canvas, faces.spine, spineMirror, [](float u, float) { return Shade{0.45f, 0.0f, 0.30f * u * u * u}; });
    drawFace(canvas, faces.front, frontMirror, [](float, float v) { return Shade{0.9f, 0.0f, 0.34f * v * v * v}; });
    // Contact shadow, tight under the box, and a wider soft one.
    castShadow(canvas, footprint, std::max(1, h / 28), 0.55f);
    castShadow(canvas, footprint, std::max(1, h / 150), 0.65f);

    const float edgeU = 0.006f;
    drawFace(canvas, faces.top, top, [&](float u, float v) {
        return Shade{0.95f + 0.25f * v, 0.05f * edgeGlow(u, v, edgeU, edgeU * 4.0f), 1.0f};
    });
    drawFace(canvas, faces.spine, spine, [&](float u, float v) {
        // Light falls off toward the back of the box and toward the floor.
        const float back = showLeft ? v : 1.0f - v;
        return Shade{0.62f - 0.20f * back - 0.10f * u, 0.04f * edgeGlow(u, v, edgeU, edgeU * 4.0f), 1.0f};
    });
    drawFace(canvas, faces.front, front, [&](float u, float v) {
        // A broad diagonal sheen, as on shrink wrap, and lighter worn edges.
        const float along = u * 0.8f + v * 0.6f;
        const float sheen = 0.060f * smooth(0.18f, 0.34f, along) * smooth(0.62f, 0.40f, along)
                          + 0.025f * smooth(0.70f, 0.76f, along) * smooth(0.86f, 0.78f, along);
        return Shade{1.0f - 0.10f * v, sheen + 0.06f * edgeGlow(u, v, edgeU, edgeU * 0.8f), 1.0f};
    });

    // --- headline -----------------------------------------------------------------
    if (hasHeadline) {
        const float room = static_cast<float>(w) * (tall ? 0.84f : 0.39f);
        const float maxHeight = static_cast<float>(h) * (tall ? 0.20f : 0.62f);
        TextStyle style;
        style.font = brand.displayFont;
        style.size = (tall ? static_cast<float>(w) * 0.26f : static_cast<float>(h) * 0.22f);
        style.lineSpacing = 0.98f;
        style.align = tall ? TextAlign::Center : TextAlign::Left;
        style.shadowBlur = static_cast<float>(std::min(w, h)) * 0.012f;
        style.shadowOffsetY = static_cast<float>(std::min(w, h)) * 0.010f;
        TextBlock block = fitText(text, upper(options.headline), style, room);
        if (block.height() > maxHeight) {
            style.size *= maxHeight / block.height();
            block = fitText(text, upper(options.headline), style, room);
        }
        if (tall) {
            // Centered under the box, with an accent rule above it.
            const float x = (static_cast<float>(w) - block.width()) / 2.0f;
            const float y = static_cast<float>(h) * 0.74f + (maxHeight - block.height()) / 2.0f;
            const int rule = std::max(2, w / 160);
            canvas.fillRect(static_cast<int>(static_cast<float>(w) * 0.38f), static_cast<int>(static_cast<float>(h) * 0.725f) - rule,
                            static_cast<int>(static_cast<float>(w) * 0.62f), static_cast<int>(static_cast<float>(h) * 0.725f), linear(brand.secondary));
            drawText(canvas, block, x, y, linear(brand.text), linear(brand.shadow), 0.9f);
        } else {
            const float left = static_cast<float>(w) * 0.56f;
            const float y = (static_cast<float>(h) - block.height()) / 2.0f;
            const int bar = std::max(2, h / 90);
            canvas.fillRect(static_cast<int>(left) - bar * 3, static_cast<int>(y), static_cast<int>(left) - bar * 2,
                            static_cast<int>(y + block.height()), linear(brand.secondary));
            drawText(canvas, block, left, y, linear(brand.text), linear(brand.shadow), 0.9f);
        }
    }

    // --- average down, with a little noise against banding in the dark gradients ----
    media::Image out(options.width, options.height);
    for (int y = 0; y < options.height; ++y) {
        for (int x = 0; x < options.width; ++x) {
            float sum[3] = {0, 0, 0};
            for (int sy = 0; sy < ss; ++sy) {
                for (int sx = 0; sx < ss; ++sx) {
                    const float* p = canvas.at(x * ss + sx, y * ss + sy);
                    sum[0] += p[0], sum[1] += p[1], sum[2] += p[2];
                }
            }
            const float dither = (hashNoise(x, y) - 0.5f) / 255.0f;
            std::uint8_t* d = out.at(x, y);
            for (int k = 0; k < 3; ++k) {
                d[k] = static_cast<std::uint8_t>(std::clamp(std::lround((toDisplay(sum[k] / static_cast<float>(ss * ss)) + dither) * 255.0f), 0L, 255L));
            }
            d[3] = 255;
        }
    }
    return out;
}

}  // namespace tbr::graphics
