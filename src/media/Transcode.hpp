// Converts one capture into one deliverable: conform the frame rate, fit the
// picture into the output shape, carry the sound across in sync. This is the
// simplest complete path through the media layer; the compositor replaces the
// middle of it in the next milestone.
#pragma once

#include "media/Image.hpp"
#include "media/MovieWriter.hpp"

#include <filesystem>
#include <functional>
#include <string>

namespace tbr::media {

struct TranscodeOptions {
    std::filesystem::path input;
    std::filesystem::path output;
    MovieSettings movie;                           ///< Size, frame rate, format, speed.
    ScaleFilter filter = ScaleFilter::Smooth;
    /// Called now and then with progress from 0 to 1. Return false to cancel.
    std::function<bool(double)> progress;
};

struct TranscodeReport {
    std::int64_t framesWritten = 0;
    std::int64_t sourceFramesUsed = 0;   ///< Distinct source frames shown.
    std::int64_t audioFramesWritten = 0;
    bool sourceHadAudio = false;
    std::string videoEncoder;
};

/// Returns an empty string on success, otherwise what went wrong. On failure
/// or cancellation no output file is left behind.
[[nodiscard]] std::string transcode(const TranscodeOptions& options, TranscodeReport& report);

}  // namespace tbr::media
