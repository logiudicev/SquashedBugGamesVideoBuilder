#include "media/TestPattern.hpp"

#include "media/AudioReader.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

namespace tbr::media {
namespace {

void fill(Image& image, int x0, int y0, int x1, int y1, int r, int g, int b) {
    x0 = std::clamp(x0, 0, image.width);
    x1 = std::clamp(x1, 0, image.width);
    y0 = std::clamp(y0, 0, image.height);
    y1 = std::clamp(y1, 0, image.height);
    for (int y = y0; y < y1; ++y) {
        std::uint8_t* p = image.at(x0, y);
        for (int x = x0; x < x1; ++x, p += 4) {
            p[0] = static_cast<std::uint8_t>(r);
            p[1] = static_cast<std::uint8_t>(g);
            p[2] = static_cast<std::uint8_t>(b);
            p[3] = 255;
        }
    }
}

}  // namespace

void drawTestPattern(Image& image, std::int64_t frameIndex, Rate rate) {
    const int w = image.width, h = image.height;
    // Top 60 %: 75 % colour bars.
    constexpr int bars[7][3] = {{191, 191, 191}, {191, 191, 0}, {0, 191, 191}, {0, 191, 0},
                                {191, 0, 191},   {191, 0, 0},   {0, 0, 191}};
    const int barsBottom = h * 6 / 10;
    for (int i = 0; i < 7; ++i) fill(image, i * w / 7, 0, (i + 1) * w / 7, barsBottom, bars[i][0], bars[i][1], bars[i][2]);
    // Next 15 %: a grey ramp from black to white.
    const int rampBottom = h * 75 / 100;
    for (int y = barsBottom; y < rampBottom; ++y) {
        std::uint8_t* p = image.row(y);
        for (int x = 0; x < w; ++x, p += 4) {
            const auto v = static_cast<std::uint8_t>(x * 255 / std::max(w - 1, 1));
            p[0] = p[1] = p[2] = v;
            p[3] = 255;
        }
    }
    // Bottom 25 %: black, with a marker that crosses the frame once a second
    // and a white flash on the first frame of every second.
    const std::int64_t perSecond = std::max<std::int64_t>(1, rate.num / rate.den);
    const std::int64_t phase = frameIndex % perSecond;
    const bool flash = phase == 0;
    fill(image, 0, rampBottom, w, h, flash ? 255 : 0, flash ? 255 : 0, flash ? 255 : 0);
    const int markerWidth = std::max(2, w / 60);
    const int markerX = static_cast<int>(phase * (w - markerWidth) / std::max<std::int64_t>(perSecond - 1, 1));
    if (!flash) fill(image, markerX, rampBottom + (h - rampBottom) / 4, markerX + markerWidth, h - (h - rampBottom) / 4, 255, 255, 255);
}

std::string writeTestPattern(const std::filesystem::path& file, const MovieSettings& settings, int seconds) {
    if (seconds <= 0) return "the length must be at least one second";
    std::string error;
    std::unique_ptr<MovieWriter> writer = MovieWriter::create(file, settings, error);
    if (!writer) return error;

    const Rate rate = settings.frameRate;
    const std::int64_t frames = rate.indexAt(Time::fromSeconds(seconds) - Time{1}) + 1;
    Image image(settings.width, settings.height);
    std::vector<float> audio;
    std::int64_t audioWritten = 0;
    for (std::int64_t index = 0; index < frames; ++index) {
        drawTestPattern(image, index, rate);
        if (!writer->writeVideo(image)) return writer->error();
        if (settings.audio) {
            const std::int64_t end = kAudioRate.indexAt(rate.timeOf(index + 1));
            audio.clear();
            for (std::int64_t n = audioWritten; n < end; ++n) {
                // A 1 kHz beep for the first 100 ms of every second, with the flash.
                const std::int64_t inSecond = n % 48000;
                const float v = inSecond < 4800
                                    ? 0.25f * static_cast<float>(std::sin(2.0 * std::numbers::pi * 1000.0 *
                                                                          static_cast<double>(inSecond) / 48000.0))
                                    : 0.0f;
                audio.push_back(v);
                audio.push_back(v);
            }
            if (!writer->writeAudio(audio)) return writer->error();
            audioWritten = end;
        }
    }
    if (!writer->finish()) return writer->error();
    return {};
}

}  // namespace tbr::media
