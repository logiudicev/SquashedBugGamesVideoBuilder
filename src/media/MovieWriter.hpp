// Writes a finished movie file: H.264 + AAC in MP4, or ProRes + PCM in MOV.
#pragma once

#include "core/Time.hpp"
#include "media/FFmpeg.hpp"
#include "media/Image.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>

namespace tbr::media {

enum class MovieFormat {
    H264Mp4,    ///< The delivery master: H.264 High, 4:2:0 8-bit, AAC, MP4.
    ProResMov,  ///< The archive master: ProRes 422 HQ 10-bit, 24-bit PCM, MOV.
};

enum class EncodeSpeed {
    Draft,   ///< Fast, larger and slightly softer. For checking an edit.
    Master,  ///< Slow, best quality per bit. For upload.
};

struct MovieSettings {
    MovieFormat format = MovieFormat::H264Mp4;
    EncodeSpeed speed = EncodeSpeed::Master;
    int width = 1920;   ///< Must be even.
    int height = 1080;  ///< Must be even.
    Rate frameRate = rates::fps60;
    bool audio = true;  ///< Write a 48 kHz stereo sound track.
    /// H.264 constant-quality level: lower is better and larger. 0 picks the
    /// default for the speed (15 for Master, 20 for Draft).
    int quality = 0;
    /// H.264 peak bit rate in bits per second; 0 means no ceiling.
    std::int64_t maxBitRate = 0;
    /// Force a specific encoder by FFmpeg name, e.g. "h264_nvenc". Empty picks
    /// libx264 when present and the best available hardware encoder otherwise.
    std::string encoderName;
    /// The length of the finished movie in seconds, when known. With it,
    /// create() checks that the disk has room for about that much movie and
    /// refuses to start otherwise. 0 skips the check.
    double expectedSeconds = 0.0;
};

/// A generous estimate of the file size, in bytes, of `seconds` of movie with
/// these settings: high enough that a movie rarely ends up larger, so a disk
/// that passes the check does not fill up partway through.
[[nodiscard]] std::int64_t estimatedMovieBytes(const MovieSettings& settings, double seconds);

class MovieWriter {
public:
    /// Starts writing to "<file>.part"; the real name appears only when
    /// finish() succeeds. Returns nullptr and sets `error` on failure.
    [[nodiscard]] static std::unique_ptr<MovieWriter> create(const std::filesystem::path& file,
                                                             const MovieSettings& settings, std::string& error);
    /// Abandons the file (and deletes the partial one) unless finish() was called.
    ~MovieWriter();

    /// Appends one picture. It must be exactly width x height. Frames are
    /// numbered 0, 1, 2, ...; passing `frameIndex` explicitly allows gaps,
    /// which produces a variable frame rate file (used by tests).
    [[nodiscard]] bool writeVideo(const Image& image, std::int64_t frameIndex = -1);

    /// Appends sound: interleaved stereo float at 48 kHz, 2 values per frame.
    [[nodiscard]] bool writeAudio(std::span<const float> interleaved);

    /// Flushes the encoders, completes the file and renames it into place.
    [[nodiscard]] bool finish();

    [[nodiscard]] const std::string& error() const { return error_; }
    [[nodiscard]] std::int64_t videoFramesWritten() const { return videoFrames_; }
    [[nodiscard]] std::int64_t audioFramesWritten() const { return audioFrames_; }
    /// The encoder actually in use, e.g. "libx264".
    [[nodiscard]] const std::string& videoEncoderName() const { return videoEncoderName_; }

private:
    MovieWriter() = default;
    bool openVideo(std::string& error);
    bool openAudio(std::string& error);
    bool encode(AVCodecContext* codec, AVStream* stream, AVFrame* frame);
    bool flushAudio(bool final);
    void fail(const std::string& what, int code);

    MovieSettings settings_;
    std::filesystem::path finalFile_, partFile_;
    AVFormatContext* format_ = nullptr;
    CodecContextPtr video_, audio_;
    AVStream* videoStream_ = nullptr;
    AVStream* audioStream_ = nullptr;
    SwsPtr scaler_;
    FramePtr rgb_;
    PacketPtr packet_;
    std::vector<float> audioPending_;
    std::int64_t videoFrames_ = 0, nextVideoIndex_ = 0, audioFrames_ = 0, audioEncoded_ = 0;
    std::string videoEncoderName_;
    bool headerWritten_ = false, finished_ = false;
    std::string error_;
};

}  // namespace tbr::media
