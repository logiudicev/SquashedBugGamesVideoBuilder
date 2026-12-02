#include "media/CoverUp.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace tbr::media {

void blurPatch(Image& image, double x, double y, double width, double height) {
    if (image.empty() || !(width > 0.0) || !(height > 0.0)) return;
    // The rectangle to hide, in pixels.
    const int x0 = std::clamp(static_cast<int>(std::floor(x * image.width)), 0, image.width);
    const int y0 = std::clamp(static_cast<int>(std::floor(y * image.height)), 0, image.height);
    const int x1 = std::clamp(static_cast<int>(std::ceil((x + width) * image.width)), 0, image.width);
    const int y1 = std::clamp(static_cast<int>(std::ceil((y + height) * image.height)), 0, image.height);
    if (x1 <= x0 || y1 <= y0) return;

    // Three box blurs of this radius smear text beyond reading; it scales with
    // the picture so the result looks the same at any capture size.
    const int radius = std::max(3, std::min(image.width, image.height) / 40);
    // The blur fades out over this margin around the rectangle.
    const int feather = radius * 2;
    const int ex0 = std::max(0, x0 - feather), ey0 = std::max(0, y0 - feather);
    const int ex1 = std::min(image.width, x1 + feather), ey1 = std::min(image.height, y1 + feather);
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
    // across the margin. Where the rectangle touches the picture's edge there
    // is no margin on that side, so the blur runs right to the edge.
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
