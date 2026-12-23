// Decodes the sound of a media file to the studio's internal format:
// 48 kHz, stereo, 32-bit float, interleaved (left, right, left, right, ...).
#pragma once

#include "media/FFmpeg.hpp"
#include "media/MediaInfo.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace tbr::media {

inline constexpr int kAudioChannels = 2;
inline constexpr Rate kAudioRate = rates::audio48k;

class AudioReader {
public:
    /// Returns nullptr and sets `error` when the file has no decodable audio.
    [[nodiscard]] static std::unique_ptr<AudioReader> open(const MediaInfo& info, std::string& error);
    ~AudioReader();

    /// Reads up to `frames` stereo frames into `out` (2 floats each) and
    /// returns how many were written; fewer than asked means the end.
    ///
    /// Sample 0 is the file's origin (see MediaInfo::origin). Audio that
    /// starts later than the picture is preceded by silence, audio that starts
    /// earlier is trimmed, and gaps inside the stream become silence, so the
    /// position in this stream is always the true time.
    [[nodiscard]] std::size_t read(float* out, std::size_t frames);

    /// Repositions so that the next read() starts exactly at `frame`.
    [[nodiscard]] bool seek(std::int64_t frame);

    /// Index of the next frame read() will return.
    [[nodiscard]] std::int64_t position() const { return position_; }
    [[nodiscard]] const std::string& error() const { return error_; }

private:
    AudioReader() = default;
    bool decodeMore();
    void appendConverted(const AVFrame* frame);
    void drainResampler();
    void appendSilence(std::int64_t frames);

    MediaInfo info_;
    FormatInputPtr format_;
    CodecContextPtr codec_;
    SwrPtr resampler_;
    int resamplerFormat_ = -1, resamplerRate_ = 0, resamplerChannels_ = 0;  ///< What resampler_ was made for.
    int badFrames_ = 0;  ///< Damaged frames skipped so far.
    PacketPtr packet_;
    FramePtr frame_;
    AVStream* stream_ = nullptr;

    std::vector<float> queue_;      ///< Converted audio not yet handed out.
    std::size_t queueStart_ = 0;    ///< First unread float in queue_.
    std::int64_t produced_ = 0;     ///< Timeline index just past the queue's end.
    bool producedValid_ = false;    ///< False until the first frame after open or seek.
    std::int64_t discardBefore_ = 0;  ///< Frames before this index are dropped (trim, seek).
    std::int64_t position_ = 0;
    bool draining_ = false;
    bool finished_ = false;
    std::string error_;
};

}  // namespace tbr::media
