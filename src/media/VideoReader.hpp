// Decodes the picture of a media file, in order, with exact timestamps.
#pragma once

#include "core/FrameConform.hpp"
#include "media/FFmpeg.hpp"
#include "media/MediaInfo.hpp"

#include <memory>
#include <string>

namespace tbr::media {

class VideoReader {
public:
    /// Returns nullptr and sets `error` when the file cannot be decoded.
    [[nodiscard]] static std::unique_ptr<VideoReader> open(const MediaInfo& info, std::string& error);
    ~VideoReader();

    /// Decodes the next frame in display order into `frame` (which is
    /// unreferenced first) and reports its time relative to the file's origin.
    /// Returns false at the end of the stream or on error; error() tells which.
    [[nodiscard]] bool next(AVFrame* frame, Time& pts);

    /// Repositions so that next() returns the nearest keyframe at or before
    /// `target`, then the frames after it. The caller skips forward as needed.
    [[nodiscard]] bool seek(Time target);

    /// Empty unless decoding failed.
    [[nodiscard]] const std::string& error() const { return error_; }
    [[nodiscard]] const MediaInfo& info() const { return info_; }

    /// How frames of this file should be interpreted for colour.
    [[nodiscard]] ColorMatrix matrix() const { return info_.video->matrix; }
    [[nodiscard]] ColorRange range() const { return info_.video->range; }

private:
    VideoReader() = default;

    MediaInfo info_;
    FormatInputPtr format_;
    CodecContextPtr codec_;
    PacketPtr packet_;
    AVStream* stream_ = nullptr;
    bool draining_ = false;
    bool finished_ = false;
    std::string error_;
};

/// A VideoReader resampled to a constant frame rate by nearest-frame choice.
class ConformedVideo {
public:
    ConformedVideo(std::unique_ptr<VideoReader> reader, Rate rate);

    /// The source frame to show for output frame `index`. Indices must not
    /// decrease between calls. Past the end of the file the last frame is
    /// held. Returns nullptr if the file has no frames or decoding failed.
    [[nodiscard]] AVFrame* frame(std::int64_t index);

    /// The source frame nearest to `target` (a time in the source). Targets
    /// must not decrease between calls, except after seekTo().
    [[nodiscard]] AVFrame* frameAtTime(Time target);

    /// Jumps so that the next frameAtTime() can be anywhere at or after
    /// `target`. Returns false if the file cannot seek.
    [[nodiscard]] bool seekTo(Time target);

    /// Timestamp of the frame last returned by frame().
    [[nodiscard]] Time sourceTime() const { return selector_.current(); }
    /// Number of distinct source frames returned so far.
    [[nodiscard]] std::int64_t distinctFrames() const { return distinct_; }
    [[nodiscard]] VideoReader& reader() { return *reader_; }
    [[nodiscard]] Rate rate() const { return rate_; }

private:
    void decodePending();

    std::unique_ptr<VideoReader> reader_;
    Rate rate_;
    NearestFrameSelector selector_;
    FramePtr current_, pending_;
    Time pendingPts_{};
    bool havePending_ = false;
    bool ended_ = false;
    std::int64_t distinct_ = 0;
};

}  // namespace tbr::media
