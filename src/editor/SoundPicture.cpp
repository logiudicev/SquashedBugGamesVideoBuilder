#include "editor/SoundPicture.hpp"

#include "media/AudioReader.hpp"
#include "media/MediaInfo.hpp"

#include <algorithm>
#include <cmath>
#include <memory>

namespace tbr::editor {

float SoundPicture::peakBetween(double fromSeconds, double toSeconds) const {
    if (peaks.empty() || toSeconds <= 0.0) return 0.0f;
    const auto first = static_cast<std::ptrdiff_t>(std::floor(std::max(0.0, fromSeconds) * kPeaksPerSecond));
    const auto last = static_cast<std::ptrdiff_t>(std::ceil(toSeconds * kPeaksPerSecond));
    const auto size = static_cast<std::ptrdiff_t>(peaks.size());
    if (first >= size) return 0.0f;
    float loudest = 0.0f;
    for (std::ptrdiff_t i = first; i < std::min(std::max(last, first + 1), size); ++i) loudest = std::max(loudest, peaks[static_cast<std::size_t>(i)]);
    return loudest;
}

std::vector<float> peakEnvelope(std::span<const float> mono, int perSecond) {
    const std::size_t step = static_cast<std::size_t>(std::max(1, 48000 / std::max(1, perSecond)));
    std::vector<float> peaks((mono.size() + step - 1) / step, 0.0f);
    for (std::size_t i = 0; i < mono.size(); ++i) {
        float& peak = peaks[i / step];
        peak = std::max(peak, std::min(1.0f, std::abs(mono[i])));
    }
    return peaks;
}

SoundPicture readSoundPicture(const std::filesystem::path& file, const SoundPictureOptions& options) {
    SoundPicture picture;
    const media::ProbeResult probed = media::probe(file);
    if (!probed.ok()) {
        picture.error = probed.error;
        return picture;
    }
    std::unique_ptr<media::AudioReader> reader = media::AudioReader::open(*probed.info, picture.error);
    if (!reader) return picture;
    constexpr std::size_t kMaxFrames = 48000u * 600u;
    constexpr std::size_t kChunk = 8192;
    std::vector<float> mono, chunk(kChunk * 2);
    for (;;) {
        if (options.cancel && options.cancel->load()) return picture;
        const std::size_t got = reader->read(chunk.data(), kChunk);
        for (std::size_t i = 0; i < got; ++i) mono.push_back(0.5f * (chunk[i * 2] + chunk[i * 2 + 1]));
        if (got < kChunk || mono.size() >= kMaxFrames) break;
    }
    if (!reader->error().empty()) {
        picture.error = reader->error();
        return picture;
    }
    picture.peaks = peakEnvelope(mono);
    picture.seconds = static_cast<double>(mono.size()) / 48000.0;
    if (options.beats) {
        analysis::BeatOptions beatOptions;
        beatOptions.forcedBpm = options.forcedBpm;
        picture.beats = analysis::trackBeats(mono, beatOptions);
        analysis::shiftDownbeat(picture.beats, options.downbeatShift);
    }
    return picture;
}

}  // namespace tbr::editor
