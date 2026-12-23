#include "analysis/FootageAnalysis.hpp"
#include "core/SafeFile.hpp"

#include "core/JsonRead.hpp"
#include "core/PathText.hpp"
#include "media/AudioReader.hpp"
#include "media/Image.hpp"
#include "media/VideoReader.hpp"

#include <zlib.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <functional>
#include <limits>
#include <optional>
#include <sstream>
#include <system_error>

namespace tbr::analysis {
namespace {

namespace fs = std::filesystem;

constexpr int kWidth = 160, kHeight = 90;
constexpr double kAnalysisRate = 15.0;  // pictures compared per second
constexpr int kMaxShift = 16;           // the most camera travel looked for, in analysis pixels per picture
constexpr int kCell = 4;                // the patches movement is judged in, in analysis pixels
constexpr int kCellsAcross = kWidth / kCell, kCellsDown = (kHeight + kCell - 1) / kCell;
using Cells = std::array<float, static_cast<std::size_t>(kCellsAcross) * kCellsDown>;
constexpr double kFullTravel = 3.0;     // this much shift per picture is plain running

/// Raw measurements for one window, before scaling to 0..1.
struct Raw {
    double change = 0;  ///< Everything that moves, flickering scenery included.
    double motion = 0, flash = 0, sound = 0, weightX = 0, weightY = 0, weight = 0, brightness = 0, contrast = 0, shift = 0;
    std::array<double, 16> columns{};
    int pictures = 0;
};

/// The value below which `fraction` of the entries lie.
double percentile(std::vector<double> values, double fraction) {
    if (values.empty()) return 0.0;
    const auto index = static_cast<std::size_t>(fraction * static_cast<double>(values.size() - 1));
    std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(index), values.end());
    return values[index];
}

/// How likely a followed hero is at `x` (0 left, 1 right) before anything is
/// known: most in the middle, about a third of that at a quarter of the width
/// from the side.
double nearMiddle(double x) {
    const double away = (x - 0.5) / 0.17;
    return std::exp(-0.5 * away * away);
}

std::vector<std::uint8_t> buildMask(const std::vector<MaskRect>& masks) {
    std::vector<std::uint8_t> keep(static_cast<std::size_t>(kWidth) * kHeight, 1);
    for (const MaskRect& mask : masks) {
        const int x0 = std::clamp(static_cast<int>(std::floor(mask.x * kWidth)), 0, kWidth);
        const int y0 = std::clamp(static_cast<int>(std::floor(mask.y * kHeight)), 0, kHeight);
        const int x1 = std::clamp(static_cast<int>(std::ceil((mask.x + mask.width) * kWidth)), 0, kWidth);
        const int y1 = std::clamp(static_cast<int>(std::ceil((mask.y + mask.height) * kHeight)), 0, kHeight);
        for (int y = y0; y < y1; ++y) {
            for (int x = x0; x < x1; ++x) keep[static_cast<std::size_t>(y) * kWidth + x] = 0;
        }
    }
    return keep;
}

/// Follows the hero through the capture and writes their position into every
/// window. With camera travel taken out, the player's character is what
/// keeps moving near one place on screen; the path chosen is the one that
/// stays on the most movement from picture to picture without jumping, and
/// that does not stray far from that place without a reason.
void followHero(FootageAnalysis& analysis, const std::vector<std::array<float, kWidth>>& profiles,
                const std::vector<std::size_t>& profileWindow, const std::vector<int>& profileShift) {
    const std::size_t count = profiles.size();
    if (count < 2) return;
    constexpr int kHalfBody = 6;        // half the width of a figure, in analysis pixels
    constexpr int kMaxStep = 10;        // the farthest the hero moves across the screen between pictures
    constexpr float kStepCost = 0.02f;  // per pixel moved: prefers a steady path
    constexpr float kHomePull = 0.8f;   // per screen width away from the hero's usual place
    std::optional<double> home = analysis.heroPosition();
    // A sharper fix on the hero's place: while the camera travels, the world
    // and everyone standing in it slide across the screen, and with the
    // travel taken out they cancel. The player's character, whom the camera
    // is following, is the one thing that does not, so in those pictures
    // the movement that is left is the hero.
    {
        std::array<double, kWidth> traveling{};
        std::size_t pictures = 0;
        for (std::size_t t = 0; t < count; ++t) {
            if (profileShift[t] == 0) continue;
            double total = 0;
            for (const float v : profiles[t]) total += v;
            if (total <= 0) continue;
            for (std::size_t x = 0; x < kWidth; ++x) traveling[x] += profiles[t][x] / total;
            ++pictures;
        }
        if (pictures >= 15 && pictures * 50 >= count) {  // at least a second of travel, and 2% of the capture
            int peak = 0;
            double top = -1, topLikely = -1;
            for (int x = 0; x < kWidth; ++x) {
                double inside = 0;
                for (int k = std::max(0, x - kHalfBody); k <= std::min(kWidth - 1, x + kHalfBody); ++k) inside += traveling[static_cast<std::size_t>(k)];
                // A camera that follows somebody keeps them well inside the picture:
                // of two lively places the one nearer the middle is the hero.
                const double likely = inside * nearMiddle((x + 0.5) / kWidth);
                if (likely > topLikely) topLikely = likely, top = inside, peak = x;
            }
            // It must stand out: an even spread would put (2 * kHalfBody + 1) / kWidth of the movement in any such span.
            if (top / static_cast<double>(pictures) > 2.0 * (2 * kHalfBody + 1) / kWidth) home = (peak + 0.5) / kWidth;
        }
    }
    // With no such place found (too much else moves), the middle is the best guess.
    if (!home) home = 0.5;
    const float homeX = static_cast<float>(*home * kWidth);

    // The share of each picture's movement within a body's width of each position.
    std::vector<double> totals(count);
    for (std::size_t t = 0; t < count; ++t) {
        for (const float v : profiles[t]) totals[t] += v;
    }
    const double typical = std::max(percentile(totals, 0.5), 1e-6);
    std::vector<std::array<float, kWidth>> score(count);
    for (std::size_t t = 0; t < count; ++t) {
        // A picture in which hardly anything moves says little about where the hero is.
        const double trust = std::min(1.0, totals[t] / typical);
        for (int x = 0; x < kWidth; ++x) {
            double inside = 0;
            for (int k = std::max(0, x - kHalfBody); k <= std::min(kWidth - 1, x + kHalfBody); ++k) inside += profiles[t][static_cast<std::size_t>(k)];
            const double share = totals[t] > 0 ? inside / totals[t] : 0.0;
            const float pull = home ? kHomePull * std::fabs(static_cast<float>(x) - homeX) / kWidth : 0.0f;
            score[t][static_cast<std::size_t>(x)] = static_cast<float>(share * trust) - pull;
        }
    }
    // The best path, found from the end backwards (dynamic programming).
    std::vector<std::array<float, kWidth>> best(count);
    std::vector<std::array<std::int16_t, kWidth>> from(count);
    best[0] = score[0];
    for (std::size_t t = 1; t < count; ++t) {
        for (int x = 0; x < kWidth; ++x) {
            float top = -1e30f;
            int source = x;
            for (int p = std::max(0, x - kMaxStep); p <= std::min(kWidth - 1, x + kMaxStep); ++p) {
                const float value = best[t - 1][static_cast<std::size_t>(p)] - kStepCost * static_cast<float>(std::abs(x - p));
                if (value > top) top = value, source = p;
            }
            best[t][static_cast<std::size_t>(x)] = top + score[t][static_cast<std::size_t>(x)];
            from[t][static_cast<std::size_t>(x)] = static_cast<std::int16_t>(source);
        }
    }
    std::vector<double> path(count);
    int at = static_cast<int>(std::max_element(best[count - 1].begin(), best[count - 1].end()) - best[count - 1].begin());
    for (std::size_t t = count; t-- > 0;) {
        path[t] = at;
        if (t > 0) at = from[t][static_cast<std::size_t>(at)];
    }
    // Glide: a camera operator does not twitch with every punch.
    std::vector<double> smooth(count);
    constexpr int kReach = 6;  // pictures on each side, 0.4 s
    for (std::size_t t = 0; t < count; ++t) {
        double sum = 0, weight = 0;
        for (int k = -kReach; k <= kReach; ++k) {
            const auto j = static_cast<std::int64_t>(t) + k;
            if (j < 0 || j >= static_cast<std::int64_t>(count)) continue;
            const double w = kReach + 1 - std::abs(k);
            sum += path[static_cast<std::size_t>(j)] * w;
            weight += w;
        }
        smooth[t] = sum / weight;
    }
    // Into the windows; one without pictures takes its neighbor's.
    std::vector<double> sums(analysis.windows.size(), 0.0);
    std::vector<int> counts(analysis.windows.size(), 0);
    for (std::size_t t = 0; t < count; ++t) {
        sums[profileWindow[t]] += (smooth[t] + 0.5) / kWidth;
        ++counts[profileWindow[t]];
    }
    float last = static_cast<float>(home.value_or(0.5));
    for (std::size_t i = 0; i < analysis.windows.size(); ++i) {
        if (counts[i] > 0) last = static_cast<float>(sums[i] / counts[i]);
        analysis.windows[i].heroX = last;
    }
}

std::string cacheKey(const fs::path& file, const std::vector<MaskRect>& masks, const std::string& version) {
    std::error_code ec;
    const auto size = fs::file_size(file, ec);
    // The tick count is a 128-bit integer on some standard libraries.
    const auto time = static_cast<long long>(fs::last_write_time(file, ec).time_since_epoch().count());
    std::string text = pathToUtf8(fs::absolute(file, ec)) + "|" + std::to_string(size) + "|" + std::to_string(time) +
                       "|" + version;
    for (const MaskRect& m : masks) {
        text += "|" + std::to_string(m.x) + "," + std::to_string(m.y) + "," + std::to_string(m.width) + "," + std::to_string(m.height);
    }
    // FNV-1a, 64 bit: stable across platforms and runs (std::hash is neither).
    std::uint64_t hash = 14695981039346656037ull;
    for (const char c : text) {
        hash ^= static_cast<unsigned char>(c);
        hash *= 1099511628211ull;
    }
    char name[24];
    std::snprintf(name, sizeof name, "%016llx", static_cast<unsigned long long>(hash));
    return name;
}

/// Judges the small grey pictures of a capture, one after another, with the
/// masked areas left out. Fed either straight from the decoder or from the
/// pictures kept in the cache, so a mask change needs no decoding.
class Scorer {
public:
    Scorer(Time windowLength, std::size_t windows, const std::vector<MaskRect>& masks)
        : window(windowLength), windowCount(windows), raw(windows), keep(buildMask(masks)) {
        for (const std::uint8_t k : keep) kept += k;
    }
    [[nodiscard]] bool empty() const { return kept == 0; }

    void add(Time pts, const std::vector<std::uint8_t>& luma) {
        double sum = 0, squares = 0;
        for (std::size_t i = 0; i < luma.size(); ++i) {
            if (keep[i]) {
                sum += luma[i];
                squares += static_cast<double>(luma[i]) * luma[i];
            }
        }
        const double mean = sum / static_cast<double>(kept);
        const double brightness = mean / 255.0;
        const double contrast = std::sqrt(std::max(0.0, squares / static_cast<double>(kept) - mean * mean)) / 255.0;

        const auto index = static_cast<std::size_t>(std::clamp<std::int64_t>(floorDiv(pts.ticks(), window.ticks()), 0, static_cast<std::int64_t>(windowCount) - 1));
        Raw& w = raw[index];
        if (!previous.empty()) {
            // Camera travel: the sideways shift at which this picture best
            // matches the last one. Running and walking on scroll the whole
            // view; that is movement, but it is not action.
            // Differences this small are compression noise; they would only
            // blur the comparison between one shift and another.
            const auto quiet = [](int difference) { return difference < 6 ? 0 : difference; };
            int bestShift = 0;
            double bestCost = 1e300, stillCost = 0.0;
            for (int magnitude = 0; magnitude <= kMaxShift; ++magnitude) {
                for (const int shift : {magnitude, -magnitude}) {
                    if (magnitude == 0 && shift != 0) continue;
                    std::int64_t cost = 0, counted = 0;
                    const int x0 = std::max(0, shift), x1 = std::min(kWidth, kWidth + shift);
                    // Every other row and column is plenty to find the shift.
                    for (int y = 0; y < kHeight; y += 2) {
                        const std::size_t row = static_cast<std::size_t>(y) * kWidth;
                        for (int x = x0; x < x1; x += 2) {
                            const std::size_t i = row + static_cast<std::size_t>(x), j = row + static_cast<std::size_t>(x - shift);
                            if (!keep[i] || !keep[j]) continue;
                            cost += quiet(std::abs(static_cast<int>(luma[i]) - static_cast<int>(previous[j])));
                            ++counted;
                        }
                    }
                    if (counted == 0) continue;
                    // A shift must be clearly better than standing still to count.
                    const double perPixel = static_cast<double>(cost) / static_cast<double>(counted);
                    if (magnitude == 0) stillCost = perPixel;
                    if (perPixel < bestCost) bestCost = perPixel, bestShift = shift;
                }
            }
            // A shift must explain the change clearly better than a camera
            // standing still does; otherwise a repeating background, or one
            // large moving thing, would pass for travel.
            if (bestCost > stillCost * 0.85) bestShift = 0;
            // Travel moves the whole view. One big thing crossing a plain or
            // repeating background can be "explained" by a shift too, so look
            // region by region: the shift must help in most of the regions
            // that changed, and a good part of the picture must have changed.
            if (bestShift != 0) {
                constexpr int kColumns = 8, kRows = 4;
                int changed = 0, helped = 0;
                for (int by = 0; by < kRows; ++by) {
                    for (int bx = 0; bx < kColumns; ++bx) {
                        std::int64_t still = 0, moved = 0, counted = 0;
                        const int left = std::max(bx * kWidth / kColumns, std::max(0, bestShift));
                        const int right = std::min((bx + 1) * kWidth / kColumns, std::min(kWidth, kWidth + bestShift));
                        for (int y = by * kHeight / kRows; y < (by + 1) * kHeight / kRows; ++y) {
                            const std::size_t row = static_cast<std::size_t>(y) * kWidth;
                            for (int x = left; x < right; ++x) {
                                const std::size_t i = row + static_cast<std::size_t>(x), j = row + static_cast<std::size_t>(x - bestShift);
                                if (!keep[i] || !keep[j]) continue;
                                still += quiet(std::abs(static_cast<int>(luma[i]) - static_cast<int>(previous[i])));
                                moved += quiet(std::abs(static_cast<int>(luma[i]) - static_cast<int>(previous[j])));
                                ++counted;
                            }
                        }
                        if (counted == 0 || still < counted * 3) continue;  // nothing much changed here
                        ++changed;
                        if (moved * 100 < still * 85) ++helped;
                    }
                }
                if (changed * 100 < kColumns * kRows * 30 || helped * 100 < changed * 50) bestShift = 0;
            }
            w.shift += std::abs(bestShift);
            // What still changes with the travel taken out: the characters and
            // effects, and whatever flickers in the scenery (see calmScenery).
            double change = 0;
            Cells patches{};
            const int x0 = std::max(0, bestShift), x1 = std::min(kWidth, kWidth + bestShift);
            for (int y = 0; y < kHeight; ++y) {
                for (int x = x0; x < x1; ++x) {
                    const std::size_t i = static_cast<std::size_t>(y) * kWidth + x;
                    const std::size_t j = static_cast<std::size_t>(y) * kWidth + static_cast<std::size_t>(x - bestShift);
                    if (!keep[i] || !keep[j]) continue;
                    const int d = std::abs(static_cast<int>(luma[i]) - static_cast<int>(previous[j]));
                    if (d < 6) continue;  // below this is compression noise
                    change += d;
                    patches[static_cast<std::size_t>((y / kCell) * kCellsAcross + x / kCell)] += static_cast<float>(d);
                }
            }
            w.change += change / (255.0 * static_cast<double>(kept));
            w.flash = std::max(w.flash, brightness - previousBrightness);
            cells.push_back(patches);
            traveled += bestShift;
            worldX.push_back(traveled);
            profileWindow.push_back(index);
            profileShift.push_back(bestShift);
        }
        w.brightness += brightness;
        w.contrast += contrast;
        ++w.pictures;
        previous = luma;
        previousBrightness = brightness;
    }

    [[nodiscard]] FootageAnalysis finish(const std::vector<double>& sound, const std::vector<MaskRect>& masks) {
        for (std::size_t i = 0; i < windowCount && i < sound.size(); ++i) raw[i].sound = sound[i];
        calmScenery();
        FootageAnalysis analysis;
        analysis.windowLength = window;
        analysis.masks = masks;
        // --- scale to 0..1 within this file, and judge usability ---------------
        std::vector<double> motions, flashes, sounds;
        for (Raw& w : raw) {
            if (w.pictures > 0) {
                w.motion /= w.pictures;
                w.change /= w.pictures;
                w.shift /= w.pictures;
                w.brightness /= w.pictures;
                w.contrast /= w.pictures;
            }
            motions.push_back(w.motion);
            flashes.push_back(w.flash);
            sounds.push_back(w.sound);
        }
        // The 95th percentile is "as exciting as this file gets"; using it rather
        // than the maximum keeps one freak frame from flattening everything else.
        const double motionTop = std::max(percentile(motions, 0.95), 1e-4);
        const double flashTop = std::max(percentile(flashes, 0.95), 0.02);
        const double soundTop = std::max(percentile(sounds, 0.95), 1e-3);
        analysis.windows.resize(windowCount);
        for (std::size_t i = 0; i < windowCount; ++i) {
            const Raw& w = raw[i];
            FootageWindow& out = analysis.windows[i];
            out.motion = static_cast<float>(std::clamp(w.motion / motionTop, 0.0, 1.0));
            out.flash = static_cast<float>(std::clamp(w.flash / flashTop, 0.0, 1.0));
            out.sound = static_cast<float>(std::clamp(w.sound / soundTop, 0.0, 1.0));
            out.travel = static_cast<float>(std::clamp(w.shift / kFullTravel, 0.0, 1.0));
            out.brightness = static_cast<float>(w.brightness);
            if (w.weight > 0) {
                for (std::size_t s = 0; s < out.columns.size(); ++s) out.columns[s] = static_cast<float>(w.columns[s] / w.weight);
                out.centerX = static_cast<float>(std::clamp(w.weightX / w.weight, 0.0, 1.0));
                out.centerY = static_cast<float>(std::clamp(w.weightY / w.weight, 0.0, 1.0));
            }
            // Still pictures (pause, menus, loading) barely change at all; black
            // and blank frames have neither brightness nor detail.
            const bool still = w.change < 0.0002;
            const bool blank = w.brightness < 0.03 || w.contrast < 0.01;
            out.usable = w.pictures > 0 && !still && !blank;
        }
        // A window that borders a menu or a black stretch usually contains a few
        // frames of it. Give every unusable stretch a quarter second of margin
        // on both sides, so that not one such frame can reach an edit.
        {
            std::vector<bool> original;
            for (const FootageWindow& w : analysis.windows) original.push_back(w.usable);
            for (std::size_t i = 0; i < windowCount; ++i) {
                const bool before = i > 0 && !original[i - 1], after = i + 1 < windowCount && !original[i + 1];
                if (before || after) analysis.windows[i].usable = false;
            }
        }
        followHero(analysis, profiles, profileWindow, profileShift);
        analysis.motionLevel = motionTop;
        analysis.flashLevel = flashTop;
        analysis.soundLevel = soundTop;
        scoreTogether({&analysis});
        return analysis;
    }

private:
    /// Takes the flicker of the scenery out of the movement and spreads what
    /// is left over the windows and profiles. A fire burning behind a fight
    /// changes from picture to picture without a pause, at one place in the
    /// level; a fighter strikes, stands and steps. So what a patch of the
    /// level always does, over some seconds, is scenery, and only what goes
    /// well beyond it is somebody moving.
    void calmScenery() {
        constexpr int kReach = 60, kStep = 3;    // pictures looked at on each side (4 s), every third
        constexpr double kAlways = 0.30;         // the level a patch is above for seven tenths of the time
        constexpr float kBeyond = 2.5f;          // flicker varies: this many times its usual low is still flicker
        const auto count = static_cast<int>(cells.size());
        profiles.assign(cells.size(), {});
        std::vector<float> seen;
        for (int t = 0; t < count; ++t) {
            Raw& w = raw[profileWindow[static_cast<std::size_t>(t)]];
            double change = 0;
            for (int cx = 0; cx < kCellsAcross; ++cx) {
                for (int cy = 0; cy < kCellsDown; ++cy) {
                    const float now = cells[static_cast<std::size_t>(t)][static_cast<std::size_t>(cy * kCellsAcross + cx)];
                    if (now <= 0.0f) continue;
                    seen.clear();
                    for (int k = std::max(0, t - kReach); k <= std::min(count - 1, t + kReach); k += kStep) {
                        // The same patch of the level, wherever the camera had it then.
                        const int x = cx * kCell + kCell / 2 + worldX[static_cast<std::size_t>(k)] - worldX[static_cast<std::size_t>(t)];
                        if (x < 0 || x >= kWidth) continue;
                        seen.push_back(cells[static_cast<std::size_t>(k)][static_cast<std::size_t>(cy * kCellsAcross + x / kCell)]);
                    }
                    float usual = 0.0f;
                    if (seen.size() >= 10) {
                        const auto low = seen.begin() + static_cast<std::ptrdiff_t>(kAlways * static_cast<double>(seen.size() - 1));
                        std::nth_element(seen.begin(), low, seen.end());
                        usual = *low;
                    }
                    const float moved = std::max(0.0f, now - kBeyond * usual);
                    if (moved <= 0.0f) continue;
                    change += moved;
                    const double x = cx * kCell + kCell / 2.0, y = std::min(cy * kCell + kCell / 2.0, static_cast<double>(kHeight));
                    w.columns[static_cast<std::size_t>(static_cast<int>(x) * 16 / kWidth)] += moved;
                    w.weightX += moved * x / kWidth;
                    w.weightY += moved * y / kHeight;
                    for (int k = 0; k < kCell; ++k) profiles[static_cast<std::size_t>(t)][static_cast<std::size_t>(cx * kCell + k)] += moved / kCell;
                }
            }
            w.weight += change;
            w.motion += change / (255.0 * static_cast<double>(kept));
        }
    }

    Time window;
    std::size_t windowCount;
    std::vector<Raw> raw;
    std::vector<std::uint8_t> keep, previous;
    std::size_t kept = 0;
    double previousBrightness = -1.0;
    // For following the hero: for every picture compared, how the movement
    // (with camera travel taken out) is spread across the width, which
    // window it is in, and how far the camera traveled.
    std::vector<std::array<float, kWidth>> profiles;
    std::vector<std::size_t> profileWindow;
    std::vector<int> profileShift;
    // The movement of every picture by patches, and how far the level had scrolled.
    std::vector<Cells> cells;
    std::vector<int> worldX;
    int traveled = 0;
};

// --- the pictures kept in the cache -----------------------------------------
// A capture's small grey pictures, so that a change of masks re-scores
// without decoding. Each picture is stored as its difference from the one
// before, deflated; the loudness jumps per window follow at the end.
//   header:  "TBRP" u32 version, i64 window ticks, i64 duration ticks, u64 windows
//   picture: i64 pts (ticks), u32 size, size bytes   (repeated)
//   end:     i64 kEndOfPictures, then one double per window (sound)
constexpr std::uint32_t kPicturesVersion = 1;
constexpr std::int64_t kEndOfPictures = std::numeric_limits<std::int64_t>::min();

template <typename T>
void put(std::ostream& out, T value) {
    out.write(reinterpret_cast<const char*>(&value), sizeof value);
}
template <typename T>
bool get(std::istream& in, T& value) {
    return static_cast<bool>(in.read(reinterpret_cast<char*>(&value), sizeof value));
}

class PicturesWriter {
public:
    PicturesWriter(const fs::path& file, Time window, Time duration, std::size_t windows) : file_(file), temp_(file) {
        temp_ += ".tmp";
        out_.open(temp_, std::ios::binary | std::ios::trunc);
        if (!out_) return;
        out_.write("TBRP", 4);
        put(out_, kPicturesVersion);
        put(out_, window.ticks());
        put(out_, duration.ticks());
        put(out_, static_cast<std::uint64_t>(windows));
        previous_.assign(static_cast<std::size_t>(kWidth) * kHeight, 0);
    }
    ~PicturesWriter() {
        if (out_.is_open()) {  // never finished: leave nothing half-written behind
            out_.close();
            std::error_code ec;
            fs::remove(temp_, ec);
        }
    }
    void add(Time pts, const std::vector<std::uint8_t>& luma) {
        if (!out_) return;
        delta_.resize(luma.size());
        for (std::size_t i = 0; i < luma.size(); ++i) delta_[i] = static_cast<std::uint8_t>(luma[i] - previous_[i]);
        previous_ = luma;
        uLongf size = compressBound(static_cast<uLong>(delta_.size()));
        packed_.resize(size);
        if (compress2(packed_.data(), &size, delta_.data(), static_cast<uLong>(delta_.size()), 1) != Z_OK) {
            out_.setstate(std::ios::failbit);
            return;
        }
        put(out_, pts.ticks());
        put(out_, static_cast<std::uint32_t>(size));
        out_.write(reinterpret_cast<const char*>(packed_.data()), static_cast<std::streamsize>(size));
    }
    /// Writes the sound and moves the file into place; false if it could not be written.
    bool finish(const std::vector<double>& sound) {
        if (!out_) return false;
        put(out_, kEndOfPictures);
        for (const double v : sound) put(out_, v);
        out_.close();
        std::error_code ec;
        if (out_.fail()) {
            fs::remove(temp_, ec);
            return false;
        }
        return !replaceFileWith(temp_, file_);
    }

private:
    fs::path file_, temp_;
    std::ofstream out_;
    std::vector<std::uint8_t> previous_, delta_, packed_;
};

/// Decodes the whole capture once: every picture compared goes to `sink`
/// (shrunk and grey), and the loudness jumps come back per window.
struct Decoded {
    Time window, duration;
    std::size_t windowCount = 0;
    std::vector<double> sound;
    std::string error;
};

Decoded decodeFootage(const fs::path& file, Time window, const std::function<bool(double)>& progress,
                      const std::function<void(Time, const std::vector<std::uint8_t>&)>& sink,
                      const std::function<bool(Time, std::size_t)>& start) {
    Decoded result;
    result.window = window;
    const media::ProbeResult probed = media::probe(file);
    if (!probed.ok()) {
        result.error = probed.error;
        return result;
    }
    const media::MediaInfo& info = *probed.info;
    std::string error;
    std::unique_ptr<media::VideoReader> reader = media::VideoReader::open(info, error);
    if (!reader) {
        result.error = error;
        return result;
    }
    const Time duration = info.video->duration;
    result.duration = duration;
    result.windowCount = static_cast<std::size_t>(std::max<std::int64_t>(1, floorDiv(duration.ticks() + window.ticks() - 1, window.ticks())));
    if (!start(duration, result.windowCount)) {
        result.error = "the ignore masks cover the whole picture";
        return result;
    }

    // --- picture ---------------------------------------------------------
    media::FrameConverter converter;
    media::Image small(kWidth, kHeight);
    std::vector<std::uint8_t> luma(static_cast<std::size_t>(kWidth) * kHeight);
    media::FramePtr frame(av_frame_alloc());
    const Time step = Time::fromSecondsRounded(1.0 / kAnalysisRate);
    Time nextSample{}, pts{};
    std::int64_t decoded = 0;
    const media::ColorInterpretation color{info.video->matrix, info.video->range};
    while (reader->next(frame.get(), pts)) {
        ++decoded;
        if (progress && decoded % 60 == 0 && duration > Time{}) {
            if (!progress(std::clamp(pts.seconds() / duration.seconds(), 0.0, 1.0) * 0.9)) {
                result.error = "canceled";
                return result;
            }
        }
        if (pts < nextSample) continue;
        nextSample = pts + step - Time{step.ticks() / 4};  // tolerate jittered timestamps
        if (error = converter.convert(frame.get(), color, media::ScaleFilter::PixelSharp, small, 0, 0, kWidth, kHeight); !error.empty()) {
            result.error = error;
            return result;
        }
        for (std::size_t i = 0; i < luma.size(); ++i) {
            const std::uint8_t* p = small.pixels.data() + i * 4;
            luma[i] = static_cast<std::uint8_t>((p[0] * 54 + p[1] * 183 + p[2] * 19) >> 8);
        }
        sink(pts, luma);
    }
    if (!reader->error().empty()) {
        result.error = reader->error();
        return result;
    }

    // --- sound: the largest jump in loudness between 20 ms blocks ---------
    result.sound.assign(result.windowCount, 0.0);
    if (info.audio) {
        if (auto audio = media::AudioReader::open(info, error)) {
            constexpr std::size_t kBlock = 960;
            std::vector<float> block(kBlock * 2);
            double previousLevel = 0;
            std::int64_t position = 0;
            for (;;) {
                const std::size_t got = audio->read(block.data(), kBlock);
                if (got == 0) break;
                double squares = 0;
                for (std::size_t i = 0; i < got * 2; ++i) squares += static_cast<double>(block[i]) * block[i];
                const double level = std::sqrt(squares / static_cast<double>(got * 2));
                const Time at = media::kAudioRate.timeOf(position);
                const std::int64_t index = floorDiv(at.ticks(), window.ticks());
                if (index >= 0 && index < static_cast<std::int64_t>(result.windowCount)) {
                    double& slot = result.sound[static_cast<std::size_t>(index)];
                    slot = std::max(slot, level - previousLevel);
                }
                previousLevel = level;
                position += static_cast<std::int64_t>(got);
                if (got < kBlock) break;
            }
        }
    }
    return result;
}

/// Scores the pictures kept in `file` with `masks`. Nothing if the file is
/// missing, from another version or damaged (then it is decoded afresh).
std::optional<AnalyzeResult> scoreKeptPictures(const fs::path& file, Time window, const AnalyzeOptions& options) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return std::nullopt;
    char magic[4];
    std::uint32_t version = 0;
    std::int64_t windowTicks = 0, durationTicks = 0;
    std::uint64_t windows = 0;
    if (!in.read(magic, 4) || std::string_view(magic, 4) != "TBRP" || !get(in, version) || version != kPicturesVersion ||
        !get(in, windowTicks) || windowTicks != window.ticks() || !get(in, durationTicks) || !get(in, windows) || windows == 0 ||
        windows > (std::uint64_t{1} << 24)) {
        return std::nullopt;
    }
    Scorer scorer(window, static_cast<std::size_t>(windows), options.masks);
    AnalyzeResult result;
    if (scorer.empty()) {
        result.error = "the ignore masks cover the whole picture";
        return result;
    }
    const std::size_t pixels = static_cast<std::size_t>(kWidth) * kHeight;
    std::vector<std::uint8_t> luma(pixels, 0), delta(pixels);
    std::vector<std::uint8_t> packed;
    std::size_t count = 0;
    for (;;) {
        std::int64_t pts = 0;
        if (!get(in, pts)) return std::nullopt;
        if (pts == kEndOfPictures) break;
        std::uint32_t size = 0;
        if (!get(in, size) || size > compressBound(static_cast<uLong>(pixels))) return std::nullopt;
        packed.resize(size);
        if (!in.read(reinterpret_cast<char*>(packed.data()), size)) return std::nullopt;
        uLongf length = static_cast<uLongf>(pixels);
        if (uncompress(delta.data(), &length, packed.data(), size) != Z_OK || length != pixels) return std::nullopt;
        for (std::size_t i = 0; i < pixels; ++i) luma[i] = static_cast<std::uint8_t>(luma[i] + delta[i]);
        scorer.add(Time{pts}, luma);
        if (options.progress && ++count % 240 == 0 && durationTicks > 0) {
            if (!options.progress(std::clamp(static_cast<double>(pts) / static_cast<double>(durationTicks), 0.0, 1.0))) {
                result.error = "canceled";
                return result;
            }
        }
    }
    std::vector<double> sound(static_cast<std::size_t>(windows));
    for (double& v : sound) {
        if (!get(in, v)) return std::nullopt;
    }
    result.analysis = scorer.finish(sound, options.masks);
    if (options.progress) (void)options.progress(1.0);
    return result;
}

/// Keeps the pictures in `dir` within `budget` bytes, letting the ones
/// used longest ago go first; `keep` is never removed.
void trimKeptPictures(const fs::path& dir, std::uintmax_t budget, const fs::path& keep) {
    std::error_code ec;
    struct Entry {
        fs::path path;
        std::uintmax_t size;
        fs::file_time_type time;
    };
    std::vector<Entry> entries;
    std::uintmax_t total = 0;
    // increment(ec), not ++: a file removed during the walk must not throw.
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const fs::directory_entry& entry = *it;
        if (entry.path().extension() != ".pictures") continue;
        std::error_code entryError;
        const std::uintmax_t size = entry.file_size(entryError);
        if (entryError) continue;
        entries.push_back({entry.path(), size, entry.last_write_time(entryError)});
        total += size;
    }
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.time < b.time; });
    for (const Entry& entry : entries) {
        if (total <= budget) break;
        if (fs::equivalent(entry.path, keep, ec)) continue;
        if (fs::remove(entry.path, ec)) total -= entry.size;
    }
}

}  // namespace

std::size_t FootageAnalysis::windowAt(Time t) const {
    if (windows.empty()) return 0;
    const std::int64_t index = floorDiv(t.ticks(), windowLength.ticks());
    return static_cast<std::size_t>(std::clamp<std::int64_t>(index, 0, static_cast<std::int64_t>(windows.size()) - 1));
}

double FootageAnalysis::intensityOver(Time start, Time length) const {
    if (windows.empty() || length <= Time{}) return 0.0;
    const std::size_t first = windowAt(start), last = windowAt(start + length - Time{1});
    double sum = 0;
    for (std::size_t i = first; i <= last; ++i) sum += windows[i].usable ? windows[i].intensity : 0.0f;
    return sum / static_cast<double>(last - first + 1);
}

bool FootageAnalysis::usableOver(Time start, Time length) const {
    if (windows.empty() || length <= Time{} || start < Time{} || start + length > duration()) return false;
    const std::size_t first = windowAt(start), last = windowAt(start + length - Time{1});
    for (std::size_t i = first; i <= last; ++i) {
        if (!windows[i].usable) return false;
    }
    return true;
}

std::vector<std::pair<Time, Time>> FootageAnalysis::unusableRanges() const {
    std::vector<std::pair<Time, Time>> ranges;
    for (std::size_t i = 0; i < windows.size(); ++i) {
        if (windows[i].usable) continue;
        const Time start = windowLength * static_cast<std::int64_t>(i);
        if (!ranges.empty() && ranges.back().second == start) {
            ranges.back().second = start + windowLength;
        } else {
            ranges.emplace_back(start, start + windowLength);
        }
    }
    return ranges;
}

void FootageAnalysis::centerOver(Time start, Time length, double& x, double& y) const {
    x = y = 0.5;
    if (windows.empty() || length <= Time{}) return;
    const std::size_t first = windowAt(start), last = windowAt(start + length - Time{1});
    double sumX = 0, sumY = 0, weight = 0;
    for (std::size_t i = first; i <= last; ++i) {
        const double w = windows[i].motion + 1e-3;
        sumX += windows[i].centerX * w;
        sumY += windows[i].centerY * w;
        weight += w;
    }
    x = sumX / weight;
    y = sumY / weight;
}

double FootageAnalysis::cropCenterOver(Time start, Time length, double cropWidth) const {
    if (windows.empty() || length <= Time{} || cropWidth >= 1.0) return 0.5;
    cropWidth = std::max(cropWidth, 0.05);
    const std::size_t first = windowAt(start), last = windowAt(start + length - Time{1});
    constexpr std::size_t kStrips = 16;
    // Add the strips up over the range. Each window counts by how much moves
    // in it, but no window counts for much more than another: one explosion
    // must not outvote the fighter who is there the whole time.
    std::array<double, kStrips> strips{};
    double total = 0;
    for (std::size_t i = first; i <= last; ++i) {
        const double weight = 0.25 + 0.75 * windows[i].motion;
        for (std::size_t s = 0; s < kStrips; ++s) strips[s] += windows[i].columns[s] * weight;
    }
    // Games keep the hero near the middle: lean that way a little.
    for (std::size_t s = 0; s < kStrips; ++s) {
        const double x = (static_cast<double>(s) + 0.5) / kStrips;
        strips[s] *= 1.0 - 0.5 * std::fabs(x - 0.5);
        total += strips[s];
    }
    if (total <= 0.0) return 0.5;
    // Movement inside a crop from `left` to `left + cropWidth`, strips counted in part.
    const auto inside = [&](double left) {
        double sum = 0;
        for (std::size_t s = 0; s < kStrips; ++s) {
            const double a = static_cast<double>(s) / kStrips, b = static_cast<double>(s + 1) / kStrips;
            const double overlap = std::min(b, left + cropWidth) - std::max(a, left);
            if (overlap > 0) sum += strips[s] * overlap * kStrips;
        }
        return sum;
    };
    constexpr int kSteps = 96;
    double best = -1.0;
    for (int i = 0; i <= kSteps; ++i) best = std::max(best, inside((1.0 - cropWidth) * i / kSteps));
    // Several positions hold nearly everything; take the middle of them, so
    // the action sits in the middle of the crop and not against its edge.
    double sum = 0;
    int count = 0;
    for (int i = 0; i <= kSteps; ++i) {
        const double left = (1.0 - cropWidth) * i / kSteps;
        if (inside(left) >= best * 0.97) sum += left, ++count;
    }
    return sum / count + cropWidth / 2.0;
}

std::optional<double> FootageAnalysis::heroPosition() const {
    constexpr std::size_t kStrips = 16;
    std::array<double, kStrips> strips{};
    double total = 0;
    for (const FootageWindow& w : windows) {
        if (!w.usable) continue;
        for (std::size_t s = 0; s < kStrips; ++s) strips[s] += w.columns[s], total += w.columns[s];
    }
    if (total <= 0.0) return std::nullopt;
    // The busiest pair of neighboring strips, one nearer the middle before one
    // at the side: a camera that follows somebody keeps them well inside the
    // picture, and a fire or a sign at the side can be busier than they are.
    std::size_t best = 0;
    double bestLikely = -1.0;
    for (std::size_t s = 0; s + 1 < kStrips; ++s) {
        const double likely = (strips[s] + strips[s + 1]) * nearMiddle(static_cast<double>(s + 1) / kStrips);
        if (likely > bestLikely) bestLikely = likely, best = s;
    }
    // It must stand out: an even spread would give each pair an eighth.
    if ((strips[best] + strips[best + 1]) / total < 0.18) return std::nullopt;
    // Its center of weight, with one strip of margin on each side.
    double sum = 0, weight = 0;
    for (std::size_t s = best > 0 ? best - 1 : 0; s <= std::min(kStrips - 1, best + 2); ++s) {
        sum += strips[s] * (static_cast<double>(s) + 0.5) / kStrips;
        weight += strips[s];
    }
    return sum / weight;
}

double FootageAnalysis::heroCropCenterOver(Time start, Time length, double cropWidth) const {
    const double action = cropCenterOver(start, length, cropWidth);
    const std::optional<double> hero = heroPosition();
    if (!hero || cropWidth >= 1.0) return action;
    // Lean toward the action, but keep the hero within the middle of the crop.
    const double reach = 0.2 * cropWidth;
    return std::clamp(action, *hero - reach, *hero + reach);
}

double FootageAnalysis::actionHeight() const {
    double sum = 0, weight = 0;
    for (const FootageWindow& w : windows) {
        if (!w.usable) continue;
        sum += w.centerY * w.motion;
        weight += w.motion;
    }
    return weight > 0 ? sum / weight : 0.5;
}

std::optional<double> FootageAnalysis::heroAt(Time t) const {
    if (windows.empty()) return std::nullopt;
    // Each window's position belongs to the middle of the window.
    const double position = static_cast<double>(t.ticks()) / static_cast<double>(windowLength.ticks()) - 0.5;
    const double clamped = std::clamp(position, 0.0, static_cast<double>(windows.size() - 1));
    const auto first = static_cast<std::size_t>(clamped);
    const std::size_t second = std::min(first + 1, windows.size() - 1);
    if (windows[first].heroX < 0.0f || windows[second].heroX < 0.0f) return std::nullopt;
    const double blend = clamped - static_cast<double>(first);
    return windows[first].heroX * (1.0 - blend) + windows[second].heroX * blend;
}

double FootageAnalysis::besideHero(std::size_t index) const {
    const FootageWindow& w = windows[index];
    const float hero = w.heroX < 0.0f ? 0.5f : w.heroX;
    double share = 0;
    for (std::size_t s = 0; s < w.columns.size(); ++s) {
        const float away = std::fabs((static_cast<float>(s) + 0.5f) / static_cast<float>(w.columns.size()) - hero);
        if (away > 0.05f && away < 0.28f) share += w.columns[s];
    }
    return share;
}

void scoreTogether(const std::vector<FootageAnalysis*>& captures) {
    // What counts as a lot, over all the captures: the middle one's own level.
    const auto middle = [&](double FootageAnalysis::*level) {
        std::vector<double> levels;
        for (const FootageAnalysis* capture : captures) {
            if (capture->*level > 0.0) levels.push_back(capture->*level);
        }
        if (levels.empty()) return 0.0;
        std::sort(levels.begin(), levels.end());
        return levels.size() % 2 ? levels[levels.size() / 2] : 0.5 * (levels[levels.size() / 2 - 1] + levels[levels.size() / 2]);
    };
    const double motionLevel = middle(&FootageAnalysis::motionLevel), flashLevel = middle(&FootageAnalysis::flashLevel),
                 soundLevel = middle(&FootageAnalysis::soundLevel);
    for (FootageAnalysis* capture : captures) {
        if (capture->motionLevel <= 0.0 || motionLevel <= 0.0) continue;  // not measured: scored by hand
        std::vector<FootageWindow>& windows = capture->windows;
        const std::size_t count = windows.size();
        const double motionScale = capture->motionLevel / motionLevel, flashScale = capture->flashLevel / flashLevel,
                     soundScale = capture->soundLevel / soundLevel;
        std::vector<double> beside(count);
        for (std::size_t i = 0; i < count; ++i) beside[i] = std::min(windows[i].motion * motionScale, 1.3) * capture->besideHero(i);
        for (std::size_t i = 0; i < count; ++i) {
            // Travel that goes on, judged over a second and a quarter, is
            // running or walking on, and is marked down; a camera that only
            // jolts with a blow is not, and a window with a clear hit in it
            // keeps most of its score even while traveling.
            double travel = 0, near = 0;
            int n = 0, m = 0;
            for (std::size_t j = i >= 2 ? i - 2 : 0; j <= std::min(count - 1, i + 2); ++j) travel += windows[j].travel, ++n;
            for (std::size_t j = i >= 3 ? i - 3 : 0; j <= std::min(count - 1, i + 3); ++j) near += beside[j], ++m;
            FootageWindow& w = windows[i];
            const double motion = std::min(w.motion * motionScale, 1.3), flash = std::min(w.flash * flashScale, 1.3), sound = std::min(w.sound * soundScale, 1.3);
            const double steady = std::clamp((travel / n - 0.15) / 0.45, 0.0, 1.0);
            const double hit = std::min(std::max(flash, sound), 1.0);
            // A hit is heard and seen, so sound and flashes count beside
            // movement. And a fight takes two: what moves beside the hero for
            // more than a moment counts most, a hero alone little.
            const double score = 0.20 * motion + 0.15 * flash + 0.35 * sound + 0.80 * near / m;
            w.intensity = static_cast<float>(std::clamp(score * (1.0 - 0.8 * steady * (1.0 - 0.7 * hit)), 0.0, 1.0));
        }
    }
}

std::vector<Moment> findMoments(const FootageAnalysis& analysis, Time minimumGap) {
    // Smooth over three windows so a moment is a burst of action, not one frame.
    const std::size_t count = analysis.windows.size();
    std::vector<double> smooth(count, 0.0);
    for (std::size_t i = 0; i < count; ++i) {
        if (!analysis.windows[i].usable) continue;
        double sum = 0;
        int n = 0;
        for (std::size_t j = i > 0 ? i - 1 : 0; j <= std::min(count - 1, i + 1); ++j) {
            sum += analysis.windows[j].usable ? analysis.windows[j].intensity : 0.0f;
            ++n;
        }
        smooth[i] = sum / n;
    }
    std::vector<std::size_t> order;
    for (std::size_t i = 0; i < count; ++i) {
        const bool peak = smooth[i] > 0.0 && (i == 0 || smooth[i] >= smooth[i - 1]) && (i + 1 == count || smooth[i] > smooth[i + 1]);
        if (peak) order.push_back(i);
    }
    std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        return smooth[a] != smooth[b] ? smooth[a] > smooth[b] : a < b;  // ties: earlier first, for determinism
    });
    std::vector<Moment> moments;
    for (const std::size_t index : order) {
        const Time peak = analysis.windowLength * static_cast<std::int64_t>(index) + Time{analysis.windowLength.ticks() / 2};
        const bool tooClose = std::any_of(moments.begin(), moments.end(), [&](const Moment& m) {
            const Ticks distance = m.peak.ticks() - peak.ticks();
            return (distance < 0 ? -distance : distance) < minimumGap.ticks();
        });
        if (!tooClose) moments.push_back({peak, smooth[index]});
    }
    return moments;
}

AnalyzeResult analyzeFootage(const fs::path& file, const AnalyzeOptions& options) {
    return analyzeFootageKeeping(file, options, {});
}

AnalyzeResult analyzeFootageKeeping(const fs::path& file, const AnalyzeOptions& options, const fs::path& picturesFile) {
    AnalyzeResult result;
    const Time window = FootageAnalysis{}.windowLength;
    std::optional<Scorer> scorer;
    std::optional<PicturesWriter> writer;
    const auto start = [&](Time duration, std::size_t windows) {
        scorer.emplace(window, windows, options.masks);
        if (scorer->empty()) return false;
        if (!picturesFile.empty()) writer.emplace(picturesFile, window, duration, windows);
        return true;
    };
    const auto sink = [&](Time pts, const std::vector<std::uint8_t>& luma) {
        scorer->add(pts, luma);
        if (writer) writer->add(pts, luma);
    };
    Decoded decoded = decodeFootage(file, window, options.progress, sink, start);
    if (!decoded.error.empty()) {
        result.error = decoded.error;
        return result;
    }
    if (writer) (void)writer->finish(decoded.sound);  // pictures that cannot be kept are not an error
    result.analysis = scorer->finish(decoded.sound, options.masks);
    if (options.progress) (void)options.progress(1.0);
    return result;
}

std::string analysisToJson(const FootageAnalysis& analysis) {
    nlohmann::ordered_json root;
    root["version"] = FootageAnalysis::kVersion;
    root["window_ticks"] = analysis.windowLength.ticks();
    root["levels"] = {analysis.motionLevel, analysis.flashLevel, analysis.soundLevel};
    root["masks"] = nlohmann::ordered_json::array();
    for (const MaskRect& m : analysis.masks) root["masks"].push_back({m.x, m.y, m.width, m.height});
    // One compact row per window: motion, flash, sound, intensity, x, y, brightness, usable, travel.
    root["windows"] = nlohmann::ordered_json::array();
    for (const FootageWindow& w : analysis.windows) {
        root["windows"].push_back({w.motion, w.flash, w.sound, w.intensity, w.centerX, w.centerY, w.brightness, w.usable ? 1 : 0, w.travel});
        for (const float share : w.columns) root["windows"].back().push_back(share);
        root["windows"].back().push_back(w.heroX);
    }
    return root.dump();
}

AnalyzeResult analysisFromJson(std::string_view text) {
    AnalyzeResult result;
    try {
        const json::Json root = json::Json::parse(text);
        if (root.value("version", 0) != FootageAnalysis::kVersion) {
            result.error = "the cached analysis is from a different version";
            return result;
        }
        FootageAnalysis analysis;
        analysis.windowLength = Time{root.at("window_ticks").get<std::int64_t>()};
        if (analysis.windowLength <= Time{}) throw std::runtime_error("bad window length");
        analysis.motionLevel = root.at("levels").at(0).get<double>();
        analysis.flashLevel = root.at("levels").at(1).get<double>();
        analysis.soundLevel = root.at("levels").at(2).get<double>();
        for (const auto& m : root.at("masks")) {
            analysis.masks.push_back({m.at(0).get<double>(), m.at(1).get<double>(), m.at(2).get<double>(), m.at(3).get<double>()});
        }
        for (const auto& row : root.at("windows")) {
            FootageWindow w;
            w.motion = row.at(0).get<float>();
            w.flash = row.at(1).get<float>();
            w.sound = row.at(2).get<float>();
            w.intensity = row.at(3).get<float>();
            w.centerX = row.at(4).get<float>();
            w.centerY = row.at(5).get<float>();
            w.brightness = row.at(6).get<float>();
            w.usable = row.at(7).get<int>() != 0;
            w.travel = row.at(8).get<float>();
            for (std::size_t s = 0; s < w.columns.size(); ++s) w.columns[s] = row.at(9 + s).get<float>();
            w.heroX = row.at(25).get<float>();
            analysis.windows.push_back(w);
        }
        result.analysis = std::move(analysis);
    } catch (const std::exception& e) {
        result.error = std::string("the cached analysis cannot be read: ") + e.what();
    }
    return result;
}

AnalyzeResult analyzeFootageCached(const fs::path& file, const fs::path& cacheDir, const AnalyzeOptions& options) {
    std::error_code ec;
    const fs::path cached = cacheDir / (cacheKey(file, options.masks, "v" + std::to_string(FootageAnalysis::kVersion)) + ".json");
    if (std::ifstream stream(cached, std::ios::binary); stream) {
        std::ostringstream text;
        text << stream.rdbuf();
        AnalyzeResult fromCache = analysisFromJson(text.str());
        if (fromCache.ok()) return fromCache;  // otherwise fall through and redo it
    }
    // The pictures do not depend on the masks: with them kept, other masks
    // only need the scoring done again, which takes a small part of the time.
    const fs::path pictures = cacheDir / (cacheKey(file, {}, "p" + std::to_string(kPicturesVersion)) + ".pictures");
    AnalyzeResult result;
    if (std::optional<AnalyzeResult> rescored = scoreKeptPictures(pictures, FootageAnalysis{}.windowLength, options)) {
        result = std::move(*rescored);
        fs::last_write_time(pictures, fs::file_time_type::clock::now(), ec);  // recently used: trimmed last
    } else {
        fs::create_directories(cacheDir, ec);
        result = analyzeFootageKeeping(file, options, options.picturesBudget > 0 ? pictures : fs::path{});
        if (result.ok() && options.picturesBudget > 0) trimKeptPictures(cacheDir, options.picturesBudget, pictures);
    }
    if (result.ok()) {
        fs::create_directories(cacheDir, ec);
        fs::path temp = cached;
        temp += ".tmp";
        {
            std::ofstream stream(temp, std::ios::binary | std::ios::trunc);
            stream << analysisToJson(*result.analysis);
        }
        (void)replaceFileWith(temp, cached);  // a cache that cannot be written is not an error
    }
    return result;
}

}  // namespace tbr::analysis
