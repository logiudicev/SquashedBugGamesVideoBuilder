// Renders one cut of a project to a movie file in one output format.
#pragma once

#include "core/BrandConfig.hpp"
#include "core/OutputPreset.hpp"
#include "core/Project.hpp"
#include "core/SafeZones.hpp"
#include "media/MovieWriter.hpp"

#include <bgfx/bgfx.h>

#include <filesystem>
#include <functional>
#include <memory>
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
    /// Platform interface areas to keep text out of.
    SafeZones safeZones = SafeZones::defaults();
    /// A folder of recorded sounds to use in place of the built-in effects:
    /// files whose names start with "whoosh", "impact" or "riser". Empty or
    /// missing: the built-in ones.
    std::filesystem::path soundFolder;
    /// For the editor's live preview: work with footage no taller than this
    /// many pixels, converted the fast way. Decoding, converting and
    /// uploading full-size frames for a picture shown at a quarter of the
    /// size is what makes playback stutter. 0 (exports): full size, exact.
    int sourceHeightLimit = 0;
    /// For the editor's live preview: a capture that cannot be opened (moved
    /// or deleted) is shown as a striped placeholder, silent, instead of
    /// stopping the whole preview. Exports leave it off and fail instead.
    bool missingFootageAsPlaceholder = false;
    /// Only mixAudio() will be called: open the sound of every source and the
    /// music, but no picture, and never touch the GPU. Such a renderer may
    /// live on any thread (the preview mixes its sound on one of its own).
    bool soundOnly = false;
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
    bool loudnessMeasured = false;     ///< False when the sound track is silent.
    double loudnessLufs = 0.0;         ///< Integrated loudness of the finished sound track.
    double truePeakDb = 0.0;           ///< Its highest inter-sample peak, in dBTP.
    std::vector<std::string> warnings;  ///< Missing logos, characters a font lacks, and the like.
};

/// Draws frames and mixes sound of one cut on demand, in any order. This is
/// what the interface's preview uses; renderCut and renderStill are built on
/// it. It keeps its own copy of the project, so the caller may go on editing.
/// Requires an initialized GpuDevice on the calling thread, unless
/// RenderOptions::soundOnly is set.
class CutRenderer {
public:
    CutRenderer(const Project& project, const BrandConfig& brand, const RenderOptions& options);
    ~CutRenderer();
    CutRenderer(const CutRenderer&) = delete;
    CutRenderer& operator=(const CutRenderer&) = delete;

    /// Opens the sources. Returns an empty string on success.
    [[nodiscard]] std::string prepare();
    /// After prepare(): shows this project and brand instead, keeping every
    /// capture, the music and the color grade open. Returns false, changing
    /// nothing, when they differ in what has to be opened; make a new renderer then.
    [[nodiscard]] bool update(const Project& project, const BrandConfig& brand);
    [[nodiscard]] std::int64_t totalFrames() const;
    [[nodiscard]] std::string drawFrame(std::int64_t frame, media::Image& out);
    /// Draws a frame for showing in the interface in the current GPU frame,
    /// without reading it back. `flipped`: see Compositor::endLive.
    [[nodiscard]] std::string drawFrameLive(std::int64_t frame, bgfx::TextureHandle& texture, bool& flipped);
    /// A text of the user's on the last frame drawn, and where: 0 to 1 across and down.
    struct ShownText {
        std::string id;
        float left = 0, top = 0, right = 0, bottom = 0;
    };
    [[nodiscard]] const std::vector<ShownText>& shownTexts() const;
    /// Interleaved 48 kHz stereo for one frame's worth of time. Frames may be
    /// asked for in any order; consecutive frames continue seamlessly.
    [[nodiscard]] std::string mixAudio(std::int64_t frame, std::vector<float>& out);
    [[nodiscard]] const RenderReport& report() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/// Requires an initialized GpuDevice on the calling thread. Returns an empty
/// string on success. On failure or cancellation no output file remains.
[[nodiscard]] std::string renderCut(const Project& project, const BrandConfig& brand,
                                    const std::filesystem::path& output, const RenderOptions& options,
                                    RenderReport& report);

/// Renders a single frame of a cut to a picture (for posters and previews).
[[nodiscard]] std::string renderStill(const Project& project, const BrandConfig& brand, const RenderOptions& options,
                                      std::int64_t frame, media::Image& out, RenderReport& report);

}  // namespace tbr
