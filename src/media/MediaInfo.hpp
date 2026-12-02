// What a media file contains, as far as the studio cares.
#pragma once

#include "core/Time.hpp"

#include <filesystem>
#include <optional>
#include <string>

namespace tbr::media {

enum class ColorMatrix { BT709, BT601, BT2020, RGB };
enum class ColorRange { Limited, Full };

[[nodiscard]] const char* name(ColorMatrix matrix);
[[nodiscard]] const char* name(ColorRange range);

struct VideoStreamInfo {
    int streamIndex = -1;
    std::string codec;          ///< "h264", "hevc", "av1", ...
    std::string pixelFormat;    ///< "yuv420p", "nv12", ...
    int width = 0;              ///< Coded size, before rotation.
    int height = 0;
    int rotationDegrees = 0;    ///< 0, 90, 180 or 270, clockwise, from container metadata.
    Rate averageRate{0, 1};     ///< Frames divided by duration; what players report.
    Rate nominalRate{0, 1};     ///< The rate the container claims.
    bool variableFrameRate = false;  ///< The two rates disagree by more than 0.5 %.
    std::int64_t frameCount = 0;     ///< From the container; 0 when unknown.
    Time duration{};

    ColorMatrix matrix = ColorMatrix::BT709;
    ColorRange range = ColorRange::Limited;
    bool matrixGuessed = false;  ///< The file did not say; the stated rule was applied.
    bool rangeGuessed = false;
    bool hdr = false;            ///< PQ or HLG transfer. Not supported in version 1.
    bool hasAlpha = false;
    bool interlaced = false;
};

struct AudioStreamInfo {
    int streamIndex = -1;
    std::string codec;
    int sampleRate = 0;
    int channels = 0;
    Time duration{};
};

struct MediaInfo {
    std::filesystem::path file;
    std::string container;   ///< "mov,mp4,m4a,3gp,3g2,mj2", "matroska,webm", ...
    Time duration{};         ///< Longest stream, measured from `origin`.
    /// The file's zero point. Timestamps reported by VideoReader and
    /// AudioReader are relative to this, so picture and sound keep the offset
    /// they have in the file. It is the first video frame's timestamp, or the
    /// start of the audio when there is no video.
    Time origin{};
    std::optional<VideoStreamInfo> video;
    std::optional<AudioStreamInfo> audio;

    /// A one-paragraph description for logs and the command line.
    [[nodiscard]] std::string describe() const;
};

struct ProbeResult {
    std::optional<MediaInfo> info;
    std::string error;
    [[nodiscard]] bool ok() const { return info.has_value(); }
};

/// Opens the file and reads its headers. Does not decode frames.
[[nodiscard]] ProbeResult probe(const std::filesystem::path& file);

/// The rule for files that do not tag their colour: BT.709 at 720 lines and
/// above, BT.601 below; limited range unless the pixel format is a full-range one.
[[nodiscard]] ColorMatrix guessMatrix(int height);

}  // namespace tbr::media
