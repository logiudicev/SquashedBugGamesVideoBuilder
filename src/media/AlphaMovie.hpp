// Moving pictures with see-through parts: an animated logo or sticker.
//
// Reads WebM (VP8 or VP9 with alpha), QuickTime (ProRes 4444, Animation,
// PNG), animated GIF and APNG, and any other video (opaque). WebM keeps its
// alpha as a second picture stream beside the first; it is decoded with a
// second decoder and joined, so no extra library is needed.
#pragma once

#include "media/Image.hpp"

#include <filesystem>
#include <memory>
#include <string>

namespace tbr::media {

/// True when the file name says it is a moving picture (.webm, .mov, .mp4,
/// .m4v, .mkv, .avi, .gif, .apng) rather than a still.
[[nodiscard]] bool isMovieFile(const std::filesystem::path& file);

class AlphaMovie {
public:
    /// Returns nullptr and sets `error` when the file has no picture that can be decoded.
    [[nodiscard]] static std::unique_ptr<AlphaMovie> open(const std::filesystem::path& file, std::string& error);
    ~AlphaMovie();
    AlphaMovie(const AlphaMovie&) = delete;
    AlphaMovie& operator=(const AlphaMovie&) = delete;

    [[nodiscard]] int width() const { return width_; }
    [[nodiscard]] int height() const { return height_; }
    /// From the start of the first frame to the end of the last.
    [[nodiscard]] double seconds() const { return seconds_; }
    /// Whether the file carries transparency at all.
    [[nodiscard]] bool hasAlpha() const { return alpha_; }

    /// Writes the picture shown `seconds` after the start into `out` (resized
    /// to width() x height()). Before the start: the first frame; past the end:
    /// the last. Going forward is cheap; going back starts again from the top.
    /// Returns an empty string, or the reason for failure.
    [[nodiscard]] std::string frameAt(double seconds, Image& out);

    /// The start time of the frame frameAt() last wrote, in seconds.
    [[nodiscard]] double shownTime() const { return shownTime_; }

private:
    AlphaMovie() = default;
    [[nodiscard]] bool decodeNext();  // fills next_ (and nextTime_); false at the end or on error
    [[nodiscard]] std::string rewind();
    [[nodiscard]] std::string convert(Image& out);

    struct State;
    std::unique_ptr<State> state_;
    int width_ = 0, height_ = 0;
    double seconds_ = 0.0;
    bool alpha_ = false;
    double shownTime_ = -1.0;
};

/// The settled picture of a moving logo: its last frame. Empty, with `error`
/// set, when the file cannot be read.
[[nodiscard]] Image movieStill(const std::filesystem::path& file, std::string& error);

}  // namespace tbr::media
