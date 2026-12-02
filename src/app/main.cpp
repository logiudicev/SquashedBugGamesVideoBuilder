// TBR Trailer Studio entry point: one program, interface or command line.

#include "app/Doctor.hpp"
#include "app/StudioApp.hpp"
#include "core/OutputPreset.hpp"
#include "core/PathText.hpp"
#include "media/FFmpeg.hpp"
#include "media/MediaInfo.hpp"
#include "media/TestPattern.hpp"
#include "media/Transcode.hpp"
#include "platform/Resources.hpp"
#include "core/BrandConfig.hpp"
#include "core/Project.hpp"
#include "media/ImageFile.hpp"
#include "render/GpuDevice.hpp"
#include "render/ProjectRenderer.hpp"
#include "version.hpp"

#include <CLI/CLI.hpp>
#include <SDL3/SDL_main.h>

#include <cstdio>
#include <string>

int main(int argc, char** argv) {
    CLI::App cli{"TBR Trailer Studio: automated promo and trailer builder for Titans: Blood Rage."};
    // Options such as --backend and --brand may follow a subcommand too.
    cli.fallthrough();
    cli.set_version_flag("--version", std::string("tbr_studio ") + tbr::kVersionString);

    std::string rootText, brandText, screenshotText;
    std::string backend = "auto";
    bool doctor = false, gpu = false, listPresets = false;
    cli.add_flag("--doctor", doctor, "Check libraries, encoders, bundled assets and the brand profile, then exit");
    cli.add_flag("--gpu", gpu, "With --doctor: also start the GPU backend and render a 4K frame offscreen");
    cli.add_flag("--list-presets", listPresets, "Print the output formats and exit");
    cli.add_option("--root", rootText, "Folder that contains assets/ and config/ (default: found automatically)");
    cli.add_option("--brand", brandText, "Brand profile to load (default: <root>/config/brand_config.json)");
    cli.add_option("--backend", backend, std::string("GPU backend: ") + tbr::GpuDevice::backendNames());
    std::string projectText;
    cli.add_option("project-file", projectText, "A .tbrproj file to open in the editor");
    int screenshotFrame = 8;
    bool autoPlay = false;
    cli.add_option("--screenshot-frame", screenshotFrame, "With --screenshot: which interface frame to capture")
        ->group("Diagnostics");
    cli.add_flag("--play", autoPlay, "Start playing as soon as the project is open")->group("Diagnostics");
    cli.add_option("--screenshot", screenshotText, "Open the interface, save a PNG of it to this file and exit")
        ->group("Diagnostics");

    // tbr_studio probe <file>
    std::string probeFile;
    CLI::App* probeCommand = cli.add_subcommand("probe", "Describe a video or audio file");
    probeCommand->add_option("file", probeFile, "The file to describe")->required();

    // tbr_studio transcode <input> <output> ...
    std::string transcodeInput, transcodeOutput, transcodePreset = "16x9-1080p", transcodeEncoder;
    int transcodeFps = 60, transcodeQuality = 0;
    bool transcodeProRes = false, transcodeDraft = false, transcodePixelSharp = false;
    CLI::App* transcodeCommand = cli.add_subcommand(
        "transcode", "Convert one capture to an output format: conform the frame rate, fit the picture, keep sync");
    transcodeCommand->add_option("input", transcodeInput, "Source file")->required();
    transcodeCommand->add_option("output", transcodeOutput, "File to write (.mp4, or .mov with --prores)")->required();
    transcodeCommand->add_option("--preset", transcodePreset, "Output format id; see --list-presets")
        ->capture_default_str();
    transcodeCommand->add_option("--fps", transcodeFps, "Output frame rate: 24, 25, 30, 50 or 60")
        ->capture_default_str();
    transcodeCommand->add_flag("--prores", transcodeProRes, "Write ProRes 422 HQ with PCM sound instead of H.264");
    transcodeCommand->add_flag("--draft", transcodeDraft, "Encode fast instead of at master quality");
    transcodeCommand->add_flag("--pixel-sharp", transcodePixelSharp, "Scale with nearest neighbour, for pixel art");
    transcodeCommand->add_option("--quality", transcodeQuality, "H.264 quality level, lower is better (default 15)");
    transcodeCommand->add_option("--encoder", transcodeEncoder, "Force an H.264 encoder, e.g. h264_nvenc");

    // tbr_studio testpattern <output> ...
    std::string patternOutput, patternPreset = "16x9-1080p";
    int patternSeconds = 10, patternFps = 60;
    bool patternDraft = false;
    CLI::App* patternCommand = cli.add_subcommand(
        "testpattern", "Write a reference movie (colour bars, grey ramp, moving marker, beep and flash each second)");
    patternCommand->add_option("output", patternOutput, "File to write (.mp4)")->required();
    patternCommand->add_option("--preset", patternPreset, "Output format id; see --list-presets")->capture_default_str();
    patternCommand->add_option("--seconds", patternSeconds, "Length")->capture_default_str();
    patternCommand->add_option("--fps", patternFps, "Frame rate: 24, 25, 30, 50 or 60")->capture_default_str();
    patternCommand->add_flag("--draft", patternDraft, "Encode fast instead of at master quality");

    // tbr_studio render <project> <output> ...
    std::string renderProject, renderOutput, renderPreset = "16x9-1080p", renderCutId, renderEncoder;
    long long renderStill = -1, renderFirst = 0, renderCount = 0;
    int renderQuality = 0;
    bool renderDraft = false, renderProRes = false;
    CLI::App* renderCommand = cli.add_subcommand("render", "Render a cut of a project to a movie, or one frame to a PNG");
    renderCommand->add_option("project", renderProject, "The .tbrproj file")->required();
    renderCommand->add_option("output", renderOutput, "File to write: .mp4, .mov with --prores, or .png with --still")
        ->required();
    renderCommand->add_option("--cut", renderCutId, "Which cut to render (default: the first)");
    renderCommand->add_option("--preset", renderPreset, "Output format id; see --list-presets")->capture_default_str();
    renderCommand->add_option("--still", renderStill, "Render only this frame number, as a PNG");
    renderCommand->add_option("--first-frame", renderFirst, "Start at this frame instead of the beginning");
    renderCommand->add_option("--frame-count", renderCount, "Render this many frames instead of to the end");
    renderCommand->add_flag("--prores", renderProRes, "Write ProRes 422 HQ with PCM sound instead of H.264");
    renderCommand->add_flag("--draft", renderDraft, "Encode fast instead of at master quality");
    renderCommand->add_option("--quality", renderQuality, "H.264 quality level, lower is better (default 15)");
    bool renderProgressLines = false;
    renderCommand->add_flag("--progress-lines", renderProgressLines,
                            "Print progress as lines (\"progress 0.42\") on standard output, for other programs to read");
    renderCommand->add_option("--encoder", renderEncoder, "Force an H.264 encoder, e.g. h264_nvenc");

    CLI11_PARSE(cli, argc, argv);
    tbr::media::routeLogging();

    if (*renderCommand) {
        const auto preset = tbr::findOutputPreset(renderPreset);
        if (!preset) {
            std::fprintf(stderr, "Unknown preset \"%s\". Run tbr_studio --list-presets.\n", renderPreset.c_str());
            return 2;
        }
        const tbr::ProjectLoadResult loaded = tbr::loadProject(tbr::pathFromUtf8(renderProject));
        if (!loaded.ok()) {
            std::fprintf(stderr, "%s\n", loaded.error.c_str());
            return 1;
        }
        const auto resourceRoot = tbr::findResourceRoot(tbr::pathFromUtf8(rootText));
        const std::filesystem::path brandPath =
            !brandText.empty() ? tbr::pathFromUtf8(brandText)
                               : resourceRoot.value_or(std::filesystem::path{}) / "config" / "brand_config.json";
        const tbr::BrandLoadResult brand = tbr::loadBrandConfig(brandPath);
        if (!brand.ok()) {
            std::fprintf(stderr, "%s\n", brand.error.c_str());
            return 1;
        }
        tbr::HeadlessGpu headless;
        if (const std::string error = headless.start(backend); !error.empty()) {
            std::fprintf(stderr, "%s\n", error.c_str());
            return 1;
        }
        tbr::RenderOptions options;
        options.cutId = renderCutId;
        options.preset = *preset;
        options.format = renderProRes ? tbr::media::MovieFormat::ProResMov : tbr::media::MovieFormat::H264Mp4;
        options.speed = renderDraft ? tbr::media::EncodeSpeed::Draft : tbr::media::EncodeSpeed::Master;
        options.quality = renderQuality;
        options.encoderName = renderEncoder;
        options.firstFrame = renderFirst;
        options.frameCount = renderCount;
        int lastPercent = -1;
        options.progress = [&](double progress) {
            const int percent = static_cast<int>(progress * 100.0);
            if (percent != lastPercent) {
                if (renderProgressLines) {
                    std::printf("progress %.2f\n", progress);
                    std::fflush(stdout);
                } else {
                    std::fprintf(stderr, "\r%3d %%", percent);
                    std::fflush(stderr);
                }
                lastPercent = percent;
            }
            return true;
        };
        tbr::RenderReport report;
        std::string error;
        if (renderStill >= 0) {
            tbr::media::Image picture;
            error = tbr::renderStill(*loaded.project, *brand.config, options, renderStill, picture, report);
            if (error.empty()) error = tbr::media::savePng(picture, tbr::pathFromUtf8(renderOutput));
        } else {
            error = tbr::renderCut(*loaded.project, *brand.config, tbr::pathFromUtf8(renderOutput), options, report);
            if (!renderProgressLines) std::fputc('\n', stderr);
        }
        for (const std::string& warning : report.warnings) std::fprintf(stderr, "warning: %s\n", warning.c_str());
        if (!error.empty()) {
            std::fprintf(stderr, "%s\n", error.c_str());
            return 1;
        }
        if (renderStill >= 0) {
            std::printf("Wrote %s (%s, %s)\n", renderOutput.c_str(), renderPreset.c_str(), headless.device().rendererName());
        } else {
            std::printf("Wrote %s\n  %lld frames, %lld audio samples, %s, encoder %s, GPU %s\n", renderOutput.c_str(),
                        static_cast<long long>(report.framesWritten), static_cast<long long>(report.audioFramesWritten),
                        renderPreset.c_str(), report.videoEncoder.c_str(), headless.device().rendererName());
        }
        return 0;
    }

    if (*patternCommand) {
        const auto preset = tbr::findOutputPreset(patternPreset);
        if (!preset || (patternFps != 24 && patternFps != 25 && patternFps != 30 && patternFps != 50 && patternFps != 60)) {
            std::fprintf(stderr, "Unknown preset or frame rate. Run tbr_studio --list-presets.\n");
            return 2;
        }
        tbr::media::MovieSettings settings;
        settings.width = preset->width;
        settings.height = preset->height;
        settings.frameRate = tbr::Rate{patternFps, 1};
        settings.speed = patternDraft ? tbr::media::EncodeSpeed::Draft : tbr::media::EncodeSpeed::Master;
        const std::string error = tbr::media::writeTestPattern(tbr::pathFromUtf8(patternOutput), settings, patternSeconds);
        if (!error.empty()) {
            std::fprintf(stderr, "%s\n", error.c_str());
            return 1;
        }
        std::printf("Wrote %s\n", patternOutput.c_str());
        return 0;
    }

    if (*probeCommand) {
        const tbr::media::ProbeResult probed = tbr::media::probe(tbr::pathFromUtf8(probeFile));
        if (!probed.ok()) {
            std::fprintf(stderr, "%s\n", probed.error.c_str());
            return 1;
        }
        std::fputs(probed.info->describe().c_str(), stdout);
        return 0;
    }

    if (*transcodeCommand) {
        const auto preset = tbr::findOutputPreset(transcodePreset);
        if (!preset) {
            std::fprintf(stderr, "Unknown preset \"%s\". Run tbr_studio --list-presets.\n", transcodePreset.c_str());
            return 2;
        }
        tbr::Rate rate{transcodeFps, 1};
        if (transcodeFps != 24 && transcodeFps != 25 && transcodeFps != 30 && transcodeFps != 50 &&
            transcodeFps != 60) {
            std::fprintf(stderr, "--fps must be 24, 25, 30, 50 or 60\n");
            return 2;
        }
        tbr::media::TranscodeOptions options;
        options.input = tbr::pathFromUtf8(transcodeInput);
        options.output = tbr::pathFromUtf8(transcodeOutput);
        options.movie.format = transcodeProRes ? tbr::media::MovieFormat::ProResMov : tbr::media::MovieFormat::H264Mp4;
        options.movie.speed = transcodeDraft ? tbr::media::EncodeSpeed::Draft : tbr::media::EncodeSpeed::Master;
        options.movie.width = preset->width;
        options.movie.height = preset->height;
        options.movie.frameRate = rate;
        options.movie.quality = transcodeQuality;
        options.movie.encoderName = transcodeEncoder;
        options.filter = transcodePixelSharp ? tbr::media::ScaleFilter::PixelSharp : tbr::media::ScaleFilter::Smooth;
        int lastPercent = -1;
        options.progress = [&](double progress) {
            const int percent = static_cast<int>(progress * 100.0);
            if (percent != lastPercent) {
                std::fprintf(stderr, "\r%3d %%", percent);
                std::fflush(stderr);
                lastPercent = percent;
            }
            return true;
        };
        tbr::media::TranscodeReport report;
        const std::string error = tbr::media::transcode(options, report);
        std::fputc('\n', stderr);
        if (!error.empty()) {
            std::fprintf(stderr, "%s\n", error.c_str());
            return 1;
        }
        std::printf("Wrote %s\n  %lld frames (%lld distinct source frames), %lld audio samples%s, encoder %s\n",
                    transcodeOutput.c_str(), static_cast<long long>(report.framesWritten),
                    static_cast<long long>(report.sourceFramesUsed),
                    static_cast<long long>(report.audioFramesWritten),
                    report.sourceHadAudio ? "" : " (silent: the source has no sound)", report.videoEncoder.c_str());
        return 0;
    }

    if (gpu && !doctor) {
        std::fprintf(stderr, "--gpu only has an effect together with --doctor\n");
        return 2;
    }

    if (listPresets) {
        for (const tbr::OutputPreset& preset : tbr::outputPresets()) {
            std::printf("%-12s %4d x %-4d  %-22.*s %.*s\n", std::string(preset.id).c_str(), preset.width,
                        preset.height, static_cast<int>(preset.label.size()), preset.label.data(),
                        static_cast<int>(preset.platforms.size()), preset.platforms.data());
        }
        return 0;
    }

    const auto root = tbr::findResourceRoot(tbr::pathFromUtf8(rootText));
    if (!root && !rootText.empty()) {
        std::fprintf(stderr, "--root %s does not contain assets/fonts\n", rootText.c_str());
        return 2;
    }
    const std::filesystem::path rootDir = root.value_or(std::filesystem::path{});
    const std::filesystem::path brandFile =
        brandText.empty() ? rootDir / "config" / "brand_config.json" : tbr::pathFromUtf8(brandText);

    if (doctor) {
        std::printf("tbr_studio %s system check\n", tbr::kVersionString);
        std::vector<tbr::Check> checks = tbr::runSystemChecks({rootDir, brandFile});
        if (gpu) {
            const std::vector<tbr::Check> gpuChecks = tbr::runGpuChecks(backend);
            checks.insert(checks.end(), gpuChecks.begin(), gpuChecks.end());
        }
        return tbr::printChecks(checks) == 0 ? 0 : 1;
    }

    if (!root) {
        std::fprintf(stderr,
                     "Cannot find the assets folder. Run from the repository, pass --root <folder>,\n"
                     "or set TBR_STUDIO_ROOT to the folder that contains assets/ and config/.\n");
        return 1;
    }
    tbr::StudioOptions options;
    options.root = rootDir;
    options.brandFile = brandFile;
    options.backend = backend;
    options.screenshot = tbr::pathFromUtf8(screenshotText);
    options.project = tbr::pathFromUtf8(projectText);
    options.screenshotFrame = screenshotFrame;
    options.autoPlay = autoPlay;
    return tbr::runStudio(options);
}
