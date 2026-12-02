#include "analysis/FootageAnalysis.hpp"

#include "core/JsonRead.hpp"
#include "core/PathText.hpp"
#include "media/AudioReader.hpp"
#include "media/Image.hpp"
#include "media/VideoReader.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <functional>
#include <sstream>
#include <system_error>

namespace tbr::analysis {
namespace {

namespace fs = std::filesystem;

constexpr int kWidth = 160, kHeight = 90;
constexpr double kAnalysisRate = 15.0;  // pictures compared per second

/// Raw measurements for one window, before scaling to 0..1.
struct Raw {
    double motion = 0, flash = 0, sound = 0, weightX = 0, weightY = 0, weight = 0, brightness = 0, contrast = 0;
    int pictures = 0;
};

/// The value below which `fraction` of the entries lie.
double percentile(std::vector<double> values, double fraction) {
    if (values.empty()) return 0.0;
    const auto index = static_cast<std::size_t>(fraction * static_cast<double>(values.size() - 1));
    std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(index), values.end());
    return values[index];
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

std::string cacheKey(const fs::path& file, const std::vector<MaskRect>& masks) {
    std::error_code ec;
    const auto size = fs::file_size(file, ec);
    // The tick count is a 128-bit integer on some standard libraries.
    const auto time = static_cast<long long>(fs::last_write_time(file, ec).time_since_epoch().count());
    std::string text = pathToUtf8(fs::absolute(file, ec)) + "|" + std::to_string(size) + "|" + std::to_string(time) +
                       "|v" + std::to_string(FootageAnalysis::kVersion);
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
    AnalyzeResult result;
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
    FootageAnalysis analysis;
    analysis.masks = options.masks;
    const Time window = analysis.windowLength;
    const Time duration = info.video->duration;
    const auto windowCount = static_cast<std::size_t>(std::max<std::int64_t>(1, floorDiv(duration.ticks() + window.ticks() - 1, window.ticks())));
    std::vector<Raw> raw(windowCount);
    const std::vector<std::uint8_t> keep = buildMask(options.masks);
    std::size_t kept = 0;
    for (const std::uint8_t k : keep) kept += k;
    if (kept == 0) {
        result.error = "the ignore masks cover the whole picture";
        return result;
    }

    // --- picture ---------------------------------------------------------
    media::FrameConverter converter;
    media::Image small(kWidth, kHeight);
    std::vector<std::uint8_t> luma(static_cast<std::size_t>(kWidth) * kHeight), previous;
    media::FramePtr frame(av_frame_alloc());
    const Time step = Time::fromSecondsRounded(1.0 / kAnalysisRate);
    Time nextSample{}, pts{};
    double previousBrightness = -1.0;
    std::int64_t decoded = 0;
    const media::ColorInterpretation color{info.video->matrix, info.video->range};
    while (reader->next(frame.get(), pts)) {
        ++decoded;
        if (options.progress && decoded % 60 == 0 && duration > Time{}) {
            if (!options.progress(std::clamp(pts.seconds() / duration.seconds(), 0.0, 1.0) * 0.9)) {
                result.error = "cancelled";
                return result;
            }
        }
        if (pts < nextSample) continue;
        nextSample = pts + step - Time{step.ticks() / 4};  // tolerate jittered timestamps
        if (error = converter.convert(frame.get(), color, media::ScaleFilter::PixelSharp, small, 0, 0, kWidth, kHeight); !error.empty()) {
            result.error = error;
            return result;
        }
        double sum = 0, squares = 0;
        for (std::size_t i = 0; i < luma.size(); ++i) {
            const std::uint8_t* p = small.pixels.data() + i * 4;
            luma[i] = static_cast<std::uint8_t>((p[0] * 54 + p[1] * 183 + p[2] * 19) >> 8);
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
            double change = 0, wx = 0, wy = 0;
            for (int y = 0; y < kHeight; ++y) {
                for (int x = 0; x < kWidth; ++x) {
                    const std::size_t i = static_cast<std::size_t>(y) * kWidth + x;
                    if (!keep[i]) continue;
                    const int d = std::abs(static_cast<int>(luma[i]) - static_cast<int>(previous[i]));
                    if (d < 6) continue;  // below this is compression noise
                    change += d;
                    wx += d * (x + 0.5);
                    wy += d * (y + 0.5);
                }
            }
            w.motion += change / (255.0 * static_cast<double>(kept));
            w.weightX += wx / kWidth;
            w.weightY += wy / kHeight;
            w.weight += change;
            w.flash = std::max(w.flash, brightness - previousBrightness);
        }
        w.brightness += brightness;
        w.contrast += contrast;
        ++w.pictures;
        previous = luma;
        previousBrightness = brightness;
    }
    if (!reader->error().empty()) {
        result.error = reader->error();
        return result;
    }

    // --- sound: the largest jump in loudness between 20 ms blocks ---------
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
                if (index >= 0 && index < static_cast<std::int64_t>(windowCount)) {
                    raw[static_cast<std::size_t>(index)].sound = std::max(raw[static_cast<std::size_t>(index)].sound, level - previousLevel);
                }
                previousLevel = level;
                position += static_cast<std::int64_t>(got);
                if (got < kBlock) break;
            }
        }
    }

    // --- scale to 0..1 within this file, and judge usability ---------------
    std::vector<double> motions, flashes, sounds;
    for (Raw& w : raw) {
        if (w.pictures > 0) {
            w.motion /= w.pictures;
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
        out.intensity = 0.55f * out.motion + 0.20f * out.flash + 0.25f * out.sound;
        out.brightness = static_cast<float>(w.brightness);
        if (w.weight > 0) {
            out.centerX = static_cast<float>(std::clamp(w.weightX / w.weight, 0.0, 1.0));
            out.centerY = static_cast<float>(std::clamp(w.weightY / w.weight, 0.0, 1.0));
        }
        // Still pictures (pause, menus, loading) barely change at all; black
        // and blank frames have neither brightness nor detail.
        const bool still = w.motion < 0.0002;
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
    if (options.progress) (void)options.progress(1.0);
    result.analysis = std::move(analysis);
    return result;
}

std::string analysisToJson(const FootageAnalysis& analysis) {
    nlohmann::ordered_json root;
    root["version"] = FootageAnalysis::kVersion;
    root["window_ticks"] = analysis.windowLength.ticks();
    root["masks"] = nlohmann::ordered_json::array();
    for (const MaskRect& m : analysis.masks) root["masks"].push_back({m.x, m.y, m.width, m.height});
    // One compact row per window: motion, flash, sound, intensity, x, y, brightness, usable.
    root["windows"] = nlohmann::ordered_json::array();
    for (const FootageWindow& w : analysis.windows) {
        root["windows"].push_back({w.motion, w.flash, w.sound, w.intensity, w.centerX, w.centerY, w.brightness, w.usable ? 1 : 0});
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
    const fs::path cached = cacheDir / (cacheKey(file, options.masks) + ".json");
    if (std::ifstream stream(cached, std::ios::binary); stream) {
        std::ostringstream text;
        text << stream.rdbuf();
        AnalyzeResult fromCache = analysisFromJson(text.str());
        if (fromCache.ok()) return fromCache;  // otherwise fall through and redo it
    }
    AnalyzeResult result = analyzeFootage(file, options);
    if (result.ok()) {
        fs::create_directories(cacheDir, ec);
        fs::path temp = cached;
        temp += ".tmp";
        {
            std::ofstream stream(temp, std::ios::binary | std::ios::trunc);
            stream << analysisToJson(*result.analysis);
        }
        fs::rename(temp, cached, ec);  // a cache that cannot be written is not an error
        if (ec) fs::remove(temp, ec);
    }
    return result;
}

}  // namespace tbr::analysis
