#include "media/CoverUp.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace tbr::media {
namespace {

using Color3 = std::array<float, 3>;

/// Smooths a line of colors with a running average, so that a detail next to
/// the patch does not become a streak across it.
void smoothLine(std::vector<Color3>& line, int radius) {
    if (line.empty() || radius < 1) return;
    const int count = static_cast<int>(line.size());
    std::vector<Color3> out(line.size());
    for (int c = 0; c < 3; ++c) {
        const auto value = [&](int i) { return line[static_cast<std::size_t>(std::clamp(i, 0, count - 1))][static_cast<std::size_t>(c)]; };
        float sum = 0;
        for (int i = -radius; i <= radius; ++i) sum += value(i);
        for (int i = 0; i < count; ++i) {
            out[static_cast<std::size_t>(i)][static_cast<std::size_t>(c)] = sum / static_cast<float>(2 * radius + 1);
            sum += value(i + radius + 1) - value(i - radius);
        }
    }
    line = std::move(out);
}

}  // namespace

void hidePatch(Image& image, double x, double y, double width, double height, const VisibleArea& visible) {
    if (image.empty() || !(width > 0.0) || !(height > 0.0)) return;
    // The shown part of the picture, and the rectangle to hide, in pixels.
    const int vx0 = std::clamp(static_cast<int>(std::lround(visible.left * image.width)), 0, image.width);
    const int vy0 = std::clamp(static_cast<int>(std::lround(visible.top * image.height)), 0, image.height);
    const int vx1 = std::clamp(static_cast<int>(std::lround(visible.right * image.width)), vx0, image.width);
    const int vy1 = std::clamp(static_cast<int>(std::lround(visible.bottom * image.height)), vy0, image.height);
    const int x0 = std::clamp(static_cast<int>(std::floor(x * image.width)), vx0, vx1);
    const int y0 = std::clamp(static_cast<int>(std::floor(y * image.height)), vy0, vy1);
    const int x1 = std::clamp(static_cast<int>(std::ceil((x + width) * image.width)), vx0, vx1);
    const int y1 = std::clamp(static_cast<int>(std::ceil((y + height) * image.height)), vy0, vy1);
    if (x1 <= x0 || y1 <= y0) return;

    // Sizes scale with the picture so the result looks the same at any capture size.
    const int radius = std::max(3, std::min(image.width, image.height) / 40);
    const int band = std::max(2, radius / 3);  // how much of the surroundings each edge looks at

    // --- 1. Rebuild the inside from what lies just outside each edge. ---------
    // A side only counts when there is shown picture beyond it.
    const bool useLeft = x0 - band >= vx0, useRight = x1 + band <= vx1;
    const bool useTop = y0 - band >= vy0, useBottom = y1 + band <= vy1;
    const auto average = [&](int ax0, int ay0, int ax1, int ay1) {
        Color3 sum{0, 0, 0};
        for (int py = ay0; py < ay1; ++py) {
            const std::uint8_t* row = image.at(ax0, py);
            for (int px = 0; px < ax1 - ax0; ++px) {
                sum[0] += row[px * 4], sum[1] += row[px * 4 + 1], sum[2] += row[px * 4 + 2];
            }
        }
        const auto count = static_cast<float>((ax1 - ax0) * (ay1 - ay0));
        return Color3{sum[0] / count, sum[1] / count, sum[2] / count};
    };
    std::vector<Color3> left, right, top, bottom;
    if (useLeft || useRight) {
        for (int py = y0; py < y1; ++py) {
            if (useLeft) left.push_back(average(x0 - band, py, x0, py + 1));
            if (useRight) right.push_back(average(x1, py, x1 + band, py + 1));
        }
    }
    if (useTop || useBottom) {
        for (int px = x0; px < x1; ++px) {
            if (useTop) top.push_back(average(px, y0 - band, px + 1, y0));
            if (useBottom) bottom.push_back(average(px, y1, px + 1, y1 + band));
        }
    }
    smoothLine(left, radius), smoothLine(right, radius), smoothLine(top, radius), smoothLine(bottom, radius);
    if (useLeft || useRight || useTop || useBottom) {
        for (int py = y0; py < y1; ++py) {
            std::uint8_t* row = image.at(x0, py);
            for (int px = x0; px < x1; ++px) {
                // Each side pulls with a strength that falls off with distance.
                Color3 sum{0, 0, 0};
                float total = 0;
                const auto pull = [&](const Color3& color, int distance) {
                    const float weight = 1.0f / static_cast<float>((distance + 1) * (distance + 1));
                    for (std::size_t c = 0; c < 3; ++c) sum[c] += color[c] * weight;
                    total += weight;
                };
                if (useLeft) pull(left[static_cast<std::size_t>(py - y0)], px - x0);
                if (useRight) pull(right[static_cast<std::size_t>(py - y0)], x1 - 1 - px);
                if (useTop) pull(top[static_cast<std::size_t>(px - x0)], py - y0);
                if (useBottom) pull(bottom[static_cast<std::size_t>(px - x0)], y1 - 1 - py);
                for (std::size_t c = 0; c < 3; ++c) {
                    row[(px - x0) * 4 + static_cast<int>(c)] = static_cast<std::uint8_t>(std::lround(std::clamp(sum[c] / total, 0.0f, 255.0f)));
                }
            }
        }
    }

    // --- 2. Blur the area and a margin around it, fading out across the margin. --
    // (With no usable side this blur alone does the hiding.) The blur never
    // reaches outside the shown picture, so a trimmed strip cannot bleed in.
    const int feather = radius * 2;
    const int ex0 = std::max(vx0, x0 - feather), ey0 = std::max(vy0, y0 - feather);
    const int ex1 = std::min(vx1, x1 + feather), ey1 = std::min(vy1, y1 + feather);
    const int w = ex1 - ex0, h = ey1 - ey0;

    std::vector<float> a(static_cast<std::size_t>(w) * h * 3), b(a.size());
    for (int row = 0; row < h; ++row) {
        const std::uint8_t* in = image.at(ex0, ey0 + row);
        float* out = a.data() + static_cast<std::size_t>(row) * w * 3;
        for (int col = 0; col < w; ++col) {
            out[col * 3] = in[col * 4], out[col * 3 + 1] = in[col * 4 + 1], out[col * 3 + 2] = in[col * 4 + 2];
        }
    }
    // A running-sum box blur along one direction; edges repeat.
    const auto pass = [&](const std::vector<float>& in, std::vector<float>& out, bool horizontal) {
        const int outer = horizontal ? h : w, inner = horizontal ? w : h;
        const std::size_t stride = static_cast<std::size_t>(horizontal ? 1 : w) * 3;
        const float scale = 1.0f / static_cast<float>(2 * radius + 1);
        for (int o = 0; o < outer; ++o) {
            const std::size_t base = static_cast<std::size_t>(horizontal ? o * w : o) * 3;
            for (int c = 0; c < 3; ++c) {
                const auto value = [&](int i) { return in[base + static_cast<std::size_t>(std::clamp(i, 0, inner - 1)) * stride + c]; };
                float sum = 0;
                for (int i = -radius; i <= radius; ++i) sum += value(i);
                for (int i = 0; i < inner; ++i) {
                    out[base + static_cast<std::size_t>(i) * stride + c] = sum * scale;
                    sum += value(i + radius + 1) - value(i - radius);
                }
            }
        }
    };
    for (int i = 0; i < 3; ++i) {
        pass(a, b, true);
        pass(b, a, false);
    }
    // Put it back: fully blurred inside the rectangle, fading to the original
    // across the margin. Where the rectangle touches the edge of the shown
    // picture there is no margin on that side.
    for (int row = 0; row < h; ++row) {
        const int py = ey0 + row;
        const int dy = py < y0 ? y0 - py : py >= y1 ? py - y1 + 1 : 0;
        std::uint8_t* out = image.at(ex0, py);
        const float* in = a.data() + static_cast<std::size_t>(row) * w * 3;
        for (int col = 0; col < w; ++col) {
            const int px = ex0 + col;
            const int dx = px < x0 ? x0 - px : px >= x1 ? px - x1 + 1 : 0;
            const float distance = std::sqrt(static_cast<float>(dx * dx + dy * dy)) / static_cast<float>(feather);
            if (distance >= 1.0f) continue;
            const float t = 1.0f - distance;
            const float weight = t * t * (3.0f - 2.0f * t);
            for (int c = 0; c < 3; ++c) {
                const float mixed = static_cast<float>(out[col * 4 + c]) * (1.0f - weight) + in[col * 3 + c] * weight;
                out[col * 4 + c] = static_cast<std::uint8_t>(std::lround(std::clamp(mixed, 0.0f, 255.0f)));
            }
        }
    }
}

}  // namespace tbr::media
