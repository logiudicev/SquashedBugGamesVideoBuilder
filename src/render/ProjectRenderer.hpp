// Renders one cut of a project to a movie file in one output format.
#pragma once

#include "core/BrandConfig.hpp"
#include "core/OutputPreset.hpp"
#include "core/Project.hpp"
#include "media/MovieWriter.hpp"

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace tbr {

struct RenderOptions {
    std::string cutId;                 ///< Empty renders the project's first cut.
    OutputPreset preset;
    media::MovieFormat format = media::MovieFormat::H264Mp4;
    media::EncodeSpeed speed = media::EncodeSpeed::Master;
    int quality = 0;                   ///< See MovieSettings::quality.
    std::string encoderName;
    /// Render only frames [firstFrame, firstFrame + frameCount). 0 count means to the end.
    std::int64_t firstFrame = 0;
    std::int64_t frameCount = 0;
    /// Called with progress 0 to 1. Return false to cancel.
    std::function<bool(double)> progress;
};

struct RenderReport {
    std::int64_t framesWritten = 0;
    std::int64_t audioFramesWritten = 0;
    std::string videoEncoder;
    std::vector<std::string> warnings;  ///< Missing logos, characters a font lacks, and the like.
};

/// Requires an initialised GpuDevice on the calling thread. Returns an empty
/// string on success. On failure or cancellation no output file remains.
[[nodiscard]] std::string renderCut(const Project& project, const BrandConfig& brand,
                                    const std::filesystem::path& output, const RenderOptions& options,
                                    RenderReport& report);

/// Renders a single frame of a cut to a picture (for posters and previews).
[[nodiscard]] std::string renderStill(const Project& project, const BrandConfig& brand, const RenderOptions& options,
                                      std::int64_t frame, media::Image& out, RenderReport& report);

}  // namespace tbr
