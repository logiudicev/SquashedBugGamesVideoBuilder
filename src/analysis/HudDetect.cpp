#include "analysis/HudDetect.hpp"

#include "core/PathText.hpp"
#include "media/Image.hpp"
#include "media/MediaInfo.hpp"
#include "media/VideoReader.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace tbr::analysis {
namespace {

constexpr int kMapWidth = 320;
constexpr int kFramesPerCapture = 24;
// A brightness step this large between neighbors counts as an edge.
constexpr int kEdgeStep = 24;
// A pixel with an edge in at least this fraction of frames belongs to the HUD.
constexpr float kPersistent = 0.6f;
// Next to a part that is always there, a weaker showing is enough: panels that
// come and go (an enemy's health, a second player) sit beside the fixed HUD.
constexpr float kSometimes = 0.45f;
// A bar beside such a panel is followed for as long as an edge shows this often.
constexpr float kBarTrace = 0.15f;
// A pixel whose brightness varies by more than this (standard deviation, of 255) is moving.
constexpr double kMovingDeviation = 8.0;
// A capture is only judged when at least this much of its picture moves.
constexpr double kMinMoving = 0.30;
// Breathing room added around whatever was found, as a fraction of the frame.
constexpr double kMargin = 0.015;
// Elements whose far edge is within this distance of the top or bottom can be trimmed away.
constexpr double kTrimReach = 0.22;
// Trimming is only worth the lost picture when the HUD in that strip is at
// least this wide in total; narrower elements get a blur patch instead.
constexpr double kTrimMinWidth = 0.20;

struct Blob {
    int x0, y0, x1, y1;  // inclusive, in map pixels
    int pixels;
};

/// Groups the marked pixels into blobs, joining marks up to `reach` pixels apart.
std::vector<Blob> findBlobs(const std::vector<std::uint8_t>& marked, int width, int height, int reach) {
    // Grow each mark so that the letters of a word and the parts of a bar join.
    std::vector<std::uint8_t> grown(marked.size(), 0);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            if (!marked[static_cast<std::size_t>(y) * width + x]) continue;
            for (int yy = std::max(0, y - reach); yy <= std::min(height - 1, y + reach); ++yy) {
                for (int xx = std::max(0, x - reach); xx <= std::min(width - 1, x + reach); ++xx) {
                    grown[static_cast<std::size_t>(yy) * width + xx] = 1;
                }
            }
        }
    }
    std::vector<Blob> blobs;
    std::vector<int> stack;
    for (int start = 0; start < width * height; ++start) {
        if (grown[static_cast<std::size_t>(start)] != 1) continue;
        Blob blob{width, height, -1, -1, 0};
        stack.assign(1, start);
        grown[static_cast<std::size_t>(start)] = 2;
        while (!stack.empty()) {
            const int at = stack.back();
            stack.pop_back();
            const int x = at % width, y = at / width;
            if (marked[static_cast<std::size_t>(at)]) {
                // The blob's box is measured on the original marks, not the grown ones.
                blob.x0 = std::min(blob.x0, x), blob.x1 = std::max(blob.x1, x);
                blob.y0 = std::min(blob.y0, y), blob.y1 = std::max(blob.y1, y);
                ++blob.pixels;
            }
            const int neighbors[4] = {x > 0 ? at - 1 : -1, x + 1 < width ? at + 1 : -1, y > 0 ? at - width : -1,
                                      y + 1 < height ? at + width : -1};
            for (const int next : neighbors) {
                if (next >= 0 && grown[static_cast<std::size_t>(next)] == 1) {
                    grown[static_cast<std::size_t>(next)] = 2;
                    stack.push_back(next);
                }
            }
        }
        blobs.push_back(blob);
    }
    return blobs;
}

double roundUp(double value) { return std::ceil(value * 100.0 - 1e-9) / 100.0; }

}  // namespace

EdgePersistence::EdgePersistence(int width, int height)
    : width_(width), height_(height), counts_(static_cast<std::size_t>(width) * height, 0), sum_(counts_.size(), 0.0),
      squares_(counts_.size(), 0.0) {}

void EdgePersistence::add(const std::uint8_t* gray) {
    for (int y = 0; y < height_; ++y) {
        const std::uint8_t* row = gray + static_cast<std::size_t>(y) * width_;
        const std::uint8_t* above = y > 0 ? row - width_ : row;
        std::uint32_t* out = counts_.data() + static_cast<std::size_t>(y) * width_;
        for (int x = 0; x < width_; ++x) {
            const int across = std::abs(row[x] - row[x > 0 ? x - 1 : 0]);
            const int down = std::abs(row[x] - above[x]);
            if (std::max(across, down) > kEdgeStep) ++out[x];
            const std::size_t i = static_cast<std::size_t>(y) * width_ + x;
            sum_[i] += row[x];
            squares_[i] += static_cast<double>(row[x]) * row[x];
        }
    }
    ++frames_;
}

std::vector<float> EdgePersistence::fractions() const {
    std::vector<float> out(counts_.size(), 0.0f);
    if (frames_ == 0) return out;
    for (std::size_t i = 0; i < counts_.size(); ++i) out[i] = static_cast<float>(counts_[i]) / static_cast<float>(frames_);
    return out;
}

double EdgePersistence::movingFraction() const {
    if (frames_ < 2) return 0.0;
    std::size_t moving = 0;
    for (std::size_t i = 0; i < sum_.size(); ++i) {
        const double mean = sum_[i] / frames_;
        const double variance = squares_[i] / frames_ - mean * mean;
        moving += variance > kMovingDeviation * kMovingDeviation;
    }
    return static_cast<double>(moving) / static_cast<double>(sum_.size());
}

std::string HudSuggestion::describe() const {
    std::string text;
    const auto add = [&](const std::string& part) { text += (text.empty() ? "" : ", ") + part; };
    char buffer[64];
    if (trim.top > 0) {
        std::snprintf(buffer, sizeof buffer, "trim the top %d %%", static_cast<int>(std::lround(trim.top * 100)));
        add(buffer);
    }
    if (trim.bottom > 0) {
        std::snprintf(buffer, sizeof buffer, "trim the bottom %d %%", static_cast<int>(std::lround(trim.bottom * 100)));
        add(buffer);
    }
    if (!covers.empty()) {
        std::snprintf(buffer, sizeof buffer, "blur %d %s", static_cast<int>(covers.size()), covers.size() == 1 ? "area" : "areas");
        add(buffer);
    }
    return text.empty() ? "no fixed interface found" : text;
}

HudSuggestion suggestHudFix(const std::vector<float>& fractions, int width, int height) {
    HudSuggestion suggestion;
    if (width <= 0 || height <= 0 || fractions.size() != static_cast<std::size_t>(width) * height) return suggestion;
    std::vector<std::uint8_t> marked(fractions.size());
    for (std::size_t i = 0; i < fractions.size(); ++i) marked[i] = fractions[i] >= kPersistent;

    std::vector<Blob> blobs = findBlobs(marked, width, height, std::max(2, width / 80));

    // Specks are noise (a lamp post that happens to stay put), not interface.
    const int minPixels = std::max(4, width * height / 9000);
    std::erase_if(blobs, [&](const Blob& b) { return b.pixels < minPixels; });
    // A picture that is "HUD" nearly everywhere is a still scene, not a HUD.
    std::size_t total = 0;
    for (const std::uint8_t m : marked) total += m;
    if (blobs.empty() || total > fractions.size() / 5) return suggestion;

    const auto fx = [&](int x) { return static_cast<double>(x) / width; };
    const auto fy = [&](int y) { return static_cast<double>(y) / height; };

    // Strips: how far in the HUD reaches from the top and from the bottom, and
    // how much of the width it takes up there.
    const auto strip = [&](bool top) {
        double reach = 0;
        std::vector<std::uint8_t> columns(static_cast<std::size_t>(width), 0);
        for (const Blob& b : blobs) {
            const double far = top ? fy(b.y1 + 1) : 1.0 - fy(b.y0);
            if (far > kTrimReach) continue;
            reach = std::max(reach, far);
            for (int x = b.x0; x <= b.x1; ++x) columns[static_cast<std::size_t>(x)] = 1;
        }
        std::size_t covered = 0;
        for (const std::uint8_t c : columns) covered += c;
        return static_cast<double>(covered) / width >= kTrimMinWidth ? std::min(0.35, roundUp(reach + kMargin)) : 0.0;
    };
    suggestion.trim.top = strip(true);
    suggestion.trim.bottom = strip(false);

    // Everything the trims do not remove gets a patch. Here the parts that are
    // only sometimes on screen count too, but only where they touch a part
    // that is always there; on their own they could be scenery.
    const int reach = std::max(2, width / 80);
    const int topRows = static_cast<int>(std::ceil(suggestion.trim.top * height - 1e-9));
    const int bottomRows = static_cast<int>(std::ceil(suggestion.trim.bottom * height - 1e-9));
    std::vector<std::uint8_t> candidates(fractions.size(), 0);
    for (int y = topRows; y < height - bottomRows; ++y) {
        for (int x = 0; x < width; ++x) {
            const std::size_t i = static_cast<std::size_t>(y) * width + x;
            candidates[i] = fractions[i] >= kSometimes;
        }
    }
    std::vector<CoverRect> covers;
    for (Blob b : findBlobs(candidates, width, height, reach)) {
        if (b.pixels < minPixels) continue;
        // Does it contain, or touch, something that is always there (possibly
        // inside a trimmed strip)? And is it mostly "always" or mostly "sometimes"?
        bool anchored = false;
        for (int y = std::max(0, b.y0 - reach); y <= std::min(height - 1, b.y1 + reach) && !anchored; ++y) {
            for (int x = std::max(0, b.x0 - reach); x <= std::min(width - 1, b.x1 + reach); ++x) {
                if (marked[static_cast<std::size_t>(y) * width + x]) {
                    anchored = true;
                    break;
                }
            }
        }
        if (!anchored) continue;
        int always = 0, sometimes = 0;
        for (int y = b.y0; y <= b.y1; ++y) {
            for (int x = b.x0; x <= b.x1; ++x) {
                const std::size_t i = static_cast<std::size_t>(y) * width + x;
                always += marked[i];
                sometimes += candidates[i] && !marked[i];
            }
        }
        if (sometimes > always) {
            // A panel that comes and goes usually has bars that grow and shrink
            // beside it. Follow them sideways while anything shows there at all.
            const auto shows = [&](int x) {
                for (int y = b.y0; y <= b.y1; ++y) {
                    if (fractions[static_cast<std::size_t>(y) * width + x] >= kBarTrace) return true;
                }
                return false;
            };
            const int limit = width / 5;  // never more than a fifth of the picture
            const auto follow = [&](int from, int direction) {
                int edge = from;
                for (int x = from + direction; x >= 0 && x < width && std::abs(x - from) <= limit && std::abs(x - edge) <= reach; x += direction) {
                    if (shows(x)) edge = x;
                }
                return edge;
            };
            b.x0 = follow(b.x0, -1);
            b.x1 = follow(b.x1, 1);
        }
        const double x0 = std::max(0.0, fx(b.x0) - kMargin), y0 = std::max(suggestion.trim.top, fy(b.y0) - kMargin);
        const double x1 = std::min(1.0, fx(b.x1 + 1) + kMargin), y1 = std::min(1.0 - suggestion.trim.bottom, fy(b.y1 + 1) + kMargin);
        // A patch over a large part of the picture would be worse than the HUD.
        if ((x1 - x0) * (y1 - y0) > 0.08) continue;
        covers.push_back({x0, y0, x1 - x0, y1 - y0});
    }
    // Merge patches that overlap, so one element is one patch.
    for (bool merged = true; merged;) {
        merged = false;
        for (std::size_t i = 0; i < covers.size() && !merged; ++i) {
            for (std::size_t j = i + 1; j < covers.size() && !merged; ++j) {
                const CoverRect &a = covers[i], &b = covers[j];
                if (a.x < b.x + b.width && b.x < a.x + a.width && a.y < b.y + b.height && b.y < a.y + a.height) {
                    const double x0 = std::min(a.x, b.x), y0 = std::min(a.y, b.y);
                    const double x1 = std::max(a.x + a.width, b.x + b.width), y1 = std::max(a.y + a.height, b.y + b.height);
                    covers[i] = {x0, y0, x1 - x0, y1 - y0};
                    covers.erase(covers.begin() + static_cast<std::ptrdiff_t>(j));
                    merged = true;
                }
            }
        }
    }
    std::sort(covers.begin(), covers.end(),
              [](const CoverRect& a, const CoverRect& b) { return a.width * a.height > b.width * b.height; });
    if (covers.size() > kMaxCovers) covers.resize(kMaxCovers);
    // Round to thousandths: these numbers end up in project files and on screen.
    for (CoverRect& c : covers) {
        const auto tidy = [](double v) { return std::round(v * 1000.0) / 1000.0; };
        c = {tidy(c.x), tidy(c.y), tidy(c.width), tidy(c.height)};
    }
    suggestion.covers = std::move(covers);
    return suggestion;
}

HudDetectResult detectHud(const std::vector<std::filesystem::path>& captures, const std::function<bool(double)>& progress) {
    HudDetectResult result;
    std::vector<float> average;
    int mapHeight = 0, used = 0;
    for (std::size_t index = 0; index < captures.size(); ++index) {
        const media::ProbeResult probed = media::probe(captures[index]);
        if (!probed.ok() || !probed.info->video) {
            result.error = probed.ok() ? pathToUtf8(captures[index]) + " has no picture" : probed.error;
            return result;
        }
        const media::MediaInfo& info = *probed.info;
        const int height = std::max(2, static_cast<int>(std::lround(kMapWidth * static_cast<double>(info.video->height) / info.video->width)));
        if (mapHeight == 0) mapHeight = height;
        // Captures of another shape cannot share a map; the first one's shape decides.
        if (height != mapHeight) continue;

        std::string error;
        std::unique_ptr<media::VideoReader> reader = media::VideoReader::open(info, error);
        if (!reader) {
            result.error = error;
            return result;
        }
        EdgePersistence persistence(kMapWidth, mapHeight);
        media::FrameConverter converter;
        media::Image small(kMapWidth, mapHeight);
        std::vector<std::uint8_t> gray(static_cast<std::size_t>(kMapWidth) * mapHeight);
        media::FramePtr frame(av_frame_alloc());
        const media::ColorInterpretation color{info.video->matrix, info.video->range};
        const double seconds = info.video->duration.seconds();
        for (int sample = 0; sample < kFramesPerCapture; ++sample) {
            if (progress && !progress((static_cast<double>(index) + static_cast<double>(sample) / kFramesPerCapture) / static_cast<double>(captures.size()))) {
                result.error = "canceled";
                return result;
            }
            // Spread across the capture, away from the very start and end.
            const Time target = Time::fromSecondsRounded(seconds * (sample + 0.5) / kFramesPerCapture);
            Time pts{};
            if (!reader->seek(target) || !reader->next(frame.get(), pts)) continue;
            if (error = converter.convert(frame.get(), color, media::ScaleFilter::Smooth, small, 0, 0, kMapWidth, mapHeight); !error.empty()) {
                result.error = error;
                return result;
            }
            for (std::size_t i = 0; i < gray.size(); ++i) {
                const std::uint8_t* p = small.pixels.data() + i * 4;
                gray[i] = static_cast<std::uint8_t>((p[0] * 54 + p[1] * 183 + p[2] * 19) >> 8);
            }
            persistence.add(gray.data());
        }
        // Too few frames say nothing about what stays put.
        if (persistence.frames() < 6) continue;
        // In a locked-off or frozen capture everything stays put; that is not a HUD.
        if (persistence.movingFraction() < kMinMoving) continue;
        const std::vector<float> fractions = persistence.fractions();
        if (average.empty()) average.assign(fractions.size(), 0.0f);
        for (std::size_t i = 0; i < fractions.size(); ++i) average[i] += fractions[i];
        ++used;
    }
    if (used == 0) return result;
    for (float& value : average) value /= static_cast<float>(used);
    result.suggestion = suggestHudFix(average, kMapWidth, mapHeight);
    return result;
}

}  // namespace tbr::analysis
