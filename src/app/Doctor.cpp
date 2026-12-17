#include "app/Doctor.hpp"

#include "core/BrandConfig.hpp"
#include "core/PathText.hpp"
#include "platform/Resources.hpp"
#include "core/Log.hpp"
#include "core/Time.hpp"
#include "render/GpuDevice.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

#include <CLI/Version.hpp>
#include <SDL3/SDL.h>
#include <bgfx/bgfx.h>
#include <ebur128.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include <hb.h>
#include <imgui.h>
#include <implot.h>
#include <kiss_fft.h>
#include <miniaudio.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <system_error>

namespace tbr {
namespace {

namespace fs = std::filesystem;

void add(std::vector<Check>& out, const char* group, std::string name, CheckStatus status, std::string detail) {
    out.push_back({group, std::move(name), status, std::move(detail)});
}

std::string avVersion(unsigned v) {
    return std::to_string(AV_VERSION_MAJOR(v)) + "." + std::to_string(AV_VERSION_MINOR(v)) + "." +
           std::to_string(AV_VERSION_MICRO(v));
}

void libraryChecks(std::vector<Check>& out) {
    const char* group = "Libraries";
    add(out, group, "FFmpeg", CheckStatus::Ok,
        std::string(av_version_info()) + " (avcodec " + avVersion(avcodec_version()) + ", avformat " +
            avVersion(avformat_version()) + ", swscale " + avVersion(swscale_version()) + ", swresample " +
            avVersion(swresample_version()) + ")");

    const int sdl = SDL_GetVersion();
    add(out, group, "SDL", CheckStatus::Ok,
        std::to_string(SDL_VERSIONNUM_MAJOR(sdl)) + "." + std::to_string(SDL_VERSIONNUM_MINOR(sdl)) + "." +
            std::to_string(SDL_VERSIONNUM_MICRO(sdl)));
    add(out, group, "bgfx", CheckStatus::Ok, "API " + std::to_string(BGFX_API_VERSION));
    add(out, group, "Dear ImGui", CheckStatus::Ok, std::string(IMGUI_VERSION) + " (docking)");
    add(out, group, "ImPlot", CheckStatus::Ok, IMPLOT_VERSION);

    FT_Library freetype = nullptr;
    if (FT_Init_FreeType(&freetype) == 0) {
        FT_Int major = 0, minor = 0, patch = 0;
        FT_Library_Version(freetype, &major, &minor, &patch);
        add(out, group, "FreeType", CheckStatus::Ok,
            std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(patch));
        FT_Done_FreeType(freetype);
    } else {
        add(out, group, "FreeType", CheckStatus::Failed, "FT_Init_FreeType failed");
    }
    add(out, group, "HarfBuzz", CheckStatus::Ok, hb_version_string());

    int ebuMajor = 0, ebuMinor = 0, ebuPatch = 0;
    ebur128_get_version(&ebuMajor, &ebuMinor, &ebuPatch);
    add(out, group, "libebur128", CheckStatus::Ok,
        std::to_string(ebuMajor) + "." + std::to_string(ebuMinor) + "." + std::to_string(ebuPatch));

    // A 1 kHz tone at 48 kHz must land in bin 64 of a 3072-point FFT.
    {
        constexpr int kSize = 3072, kBin = 64;
        std::vector<kiss_fft_cpx> in(kSize), spectrum(kSize);
        for (int i = 0; i < kSize; ++i) {
            in[i].r = static_cast<kiss_fft_scalar>(std::sin(2.0 * std::numbers::pi * kBin * i / kSize));
            in[i].i = 0;
        }
        kiss_fft_cfg cfg = kiss_fft_alloc(kSize, 0, nullptr, nullptr);
        int peak = -1;
        if (cfg) {
            kiss_fft(cfg, in.data(), spectrum.data());
            double best = 0;
            for (int i = 0; i < kSize / 2; ++i) {
                const double magnitude = std::hypot(spectrum[i].r, spectrum[i].i);
                if (magnitude > best) { best = magnitude; peak = i; }
            }
            kiss_fft_free(cfg);
        }
        add(out, group, "KissFFT", peak == kBin ? CheckStatus::Ok : CheckStatus::Failed,
            peak == kBin ? "1 kHz test tone found in the expected bin" : "FFT self-test failed");
    }

    add(out, group, "miniaudio", CheckStatus::Ok, ma_version_string());
    add(out, group, "nlohmann-json", CheckStatus::Ok,
        std::to_string(NLOHMANN_JSON_VERSION_MAJOR) + "." + std::to_string(NLOHMANN_JSON_VERSION_MINOR) + "." +
            std::to_string(NLOHMANN_JSON_VERSION_PATCH));
    add(out, group, "CLI11", CheckStatus::Ok, CLI11_VERSION);
}

struct CodecProbe {
    const char* codec;
    const char* label;
    bool required;
};

void codecChecks(std::vector<Check>& out) {
    // Software encoders decide final quality; hardware encoders are optional speed.
    constexpr CodecProbe kEncoders[] = {
        {"libx264", "H.264 software (libx264), the default for masters", false},
        {"aac", "AAC audio", true},
        {"prores_ks", "ProRes 422 HQ / 4444 mezzanine", true},
        {"png", "PNG stills and thumbnails", true},
        {"h264_videotoolbox", "H.264 hardware, Apple VideoToolbox", false},
        {"hevc_videotoolbox", "HEVC hardware, Apple VideoToolbox", false},
        {"h264_nvenc", "H.264 hardware, NVIDIA", false},
        {"hevc_nvenc", "HEVC hardware, NVIDIA", false},
        {"h264_amf", "H.264 hardware, AMD", false},
        {"h264_vaapi", "H.264 hardware, VAAPI", false},
    };
    bool anyH264 = false;
    for (const CodecProbe& probe : kEncoders) {
        const bool present = avcodec_find_encoder_by_name(probe.codec) != nullptr;
        if (present && std::string(probe.codec).find("264") != std::string::npos) anyH264 = true;
        if (present) {
            add(out, "Encoders", probe.codec, CheckStatus::Ok, probe.label);
        } else if (probe.required) {
            add(out, "Encoders", probe.codec, CheckStatus::Failed, std::string(probe.label) + ": not in this build");
        }
    }
    if (!anyH264) {
        add(out, "Encoders", "H.264", CheckStatus::Failed,
            "no H.264 encoder in this build; enable the x264 vcpkg feature or a hardware encoder");
    } else if (!avcodec_find_encoder_by_name("libx264")) {
        add(out, "Encoders", "libx264", CheckStatus::Warning,
            "not in this build; exports will use the hardware encoder, at lower quality per bit");
    }

    constexpr CodecProbe kDecoders[] = {
        {"h264", "H.264 (OBS, ShadowPlay, ReLive default)", true},
        {"hevc", "HEVC", true},
        {"prores", "ProRes", true},
        {"vp9", "VP9 (WebM with alpha for animated logos)", true},
        {"png", "PNG logos", true},
        {"vp8", "VP8 (WebM with alpha, older animated logos)", false},
        {"gif", "GIF (animated logos and stickers)", false},
        {"apng", "APNG (animated logos)", false},
        {"qtrle", "QuickTime Animation (animated logos)", false},
        {"aac", "AAC audio", true},
        {"mp3float", "MP3 audio", true},
        {"flac", "FLAC audio", true},
        {"vorbis", "Ogg Vorbis audio", true},
        {"opus", "Opus audio", true},
        {"pcm_s16le", "WAV audio", true},
        {"libdav1d", "AV1 (newer OBS and GPU recorders)", false},
    };
    for (const CodecProbe& probe : kDecoders) {
        const bool present = avcodec_find_decoder_by_name(probe.codec) != nullptr;
        if (present) {
            add(out, "Decoders", probe.codec, CheckStatus::Ok, probe.label);
        } else {
            add(out, "Decoders", probe.codec, probe.required ? CheckStatus::Failed : CheckStatus::Warning,
                std::string(probe.label) + ": not in this build");
        }
    }
}

void fontChecks(std::vector<Check>& out, const fs::path& root) {
    std::error_code ec;
    const fs::path fontDir = root / "assets" / "fonts";
    FT_Library freetype = nullptr;
    if (FT_Init_FreeType(&freetype) != 0) return;

    std::vector<fs::path> files;
    for (fs::recursive_directory_iterator it(fontDir, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->path().extension() == ".ttf" || it->path().extension() == ".otf") files.push_back(it->path());
    }
    std::sort(files.begin(), files.end());

    for (const fs::path& file : files) {
        const std::string name = pathToUtf8(fs::relative(file, root, ec));
        FT_Face face = nullptr;
        if (FT_New_Face(freetype, pathToUtf8(file).c_str(), 0, &face) != 0) {
            add(out, "Assets", name, CheckStatus::Failed, "FreeType cannot open this font");
            continue;
        }
        std::string detail = std::string(face->family_name ? face->family_name : "?") + " " +
                             (face->style_name ? face->style_name : "") + ", " +
                             std::to_string(face->num_glyphs) + " glyphs";
        // Shape a word to prove HarfBuzz can read the font's tables.
        hb_blob_t* blob = hb_blob_create_from_file(pathToUtf8(file).c_str());
        hb_face_t* hbFace = hb_face_create(blob, 0);
        hb_font_t* hbFont = hb_font_create(hbFace);
        hb_buffer_t* buffer = hb_buffer_create();
        hb_buffer_add_utf8(buffer, "SAMPLE", -1, 0, -1);
        hb_buffer_guess_segment_properties(buffer);
        hb_shape(hbFont, buffer, nullptr, 0);
        const bool shaped = hb_buffer_get_length(buffer) == 6;
        hb_buffer_destroy(buffer);
        hb_font_destroy(hbFont);
        hb_face_destroy(hbFace);
        hb_blob_destroy(blob);
        FT_Done_Face(face);
        add(out, "Assets", name, shaped ? CheckStatus::Ok : CheckStatus::Failed,
            shaped ? detail : detail + "; HarfBuzz could not shape text with it");
    }
    FT_Done_FreeType(freetype);
    if (files.empty()) add(out, "Assets", "assets/fonts", CheckStatus::Failed, "no fonts found");
}

const char* statusText(CheckStatus status) {
    switch (status) {
        case CheckStatus::Ok: return "ok";
        case CheckStatus::Warning: return "WARN";
        case CheckStatus::Failed: return "FAIL";
    }
    return "?";
}

}  // namespace

std::vector<Check> runSystemChecks(const DoctorOptions& options) {
    std::vector<Check> out;
    libraryChecks(out);
    codecChecks(out);

    // Where this run and every earlier one wrote its log: the file to send
    // along when something went wrong.
    if (const std::filesystem::path file = log::currentFile(); !file.empty()) {
        add(out, "Logs", "this run's log", CheckStatus::Ok, pathToUtf8(file));
    } else {
        add(out, "Logs", "this run's log", CheckStatus::Warning,
            logFolder().empty() ? "the system has no settings folder, so no log file is kept"
                                : "could not write a log file in " + pathToUtf8(logFolder()));
    }

    if (options.root.empty()) {
        add(out, "Assets", "resource folder", CheckStatus::Failed,
            "cannot find assets/fonts; run from the repository, or pass --root or set TBR_STUDIO_ROOT");
        return out;
    }
    add(out, "Assets", "resource folder", CheckStatus::Ok, pathToUtf8(options.root));
    fontChecks(out, options.root);

    const BrandLoadResult brand = loadBrandConfig(options.brandFile);
    if (!brand.ok()) {
        add(out, "Brand", "brand profile", CheckStatus::Failed, brand.error);
    } else {
        add(out, "Brand", "brand profile", CheckStatus::Ok,
            brand.config->studioName + " / " + brand.config->gameTitle + " (" + pathToUtf8(options.brandFile) + ")");
        for (const std::string& warning : brand.warnings) {
            add(out, "Brand", "brand profile", CheckStatus::Warning, warning);
        }
    }
    return out;
}

std::vector<Check> runGpuChecks(const std::string& backend) {
    std::vector<Check> out;
    chooseDisplayBackend();
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
        add(out, "GPU", "display", CheckStatus::Failed, std::string("SDL could not open a display: ") + SDL_GetError());
        return out;
    }
    SDL_Window* window = SDL_CreateWindow("TBR Trailer Studio system check", 320, 180, SDL_WINDOW_HIDDEN);
    if (!window) {
        add(out, "GPU", "window", CheckStatus::Failed, std::string("SDL could not create a window: ") + SDL_GetError());
    } else {
        GpuDevice device;
        if (const std::string error = device.init(window, backend, false); !error.empty()) {
            add(out, "GPU", "backend", CheckStatus::Failed, error);
        } else {
            const bgfx::Caps* caps = bgfx::getCaps();
            char ids[64];
            std::snprintf(ids, sizeof ids, " (vendor 0x%04x, device 0x%04x)", caps->vendorId, caps->deviceId);
            add(out, "GPU", "backend", CheckStatus::Ok,
                std::string(device.rendererName()) + ids + ", video driver " + SDL_GetCurrentVideoDriver());
            add(out, "GPU", "largest texture",
                caps->limits.maxTextureSize >= 3840 ? CheckStatus::Ok : CheckStatus::Failed,
                std::to_string(caps->limits.maxTextureSize) + " px");
            const OffscreenProbe probe = probeOffscreen4k();
            add(out, "GPU", "4K offscreen render", probe.ok ? CheckStatus::Ok : CheckStatus::Failed, probe.detail);
            device.shutdown();
        }
        SDL_DestroyWindow(window);
    }
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    return out;
}

int printChecks(const std::vector<Check>& checks) {
    int failed = 0, warned = 0;
    std::string group;
    for (const Check& check : checks) {
        if (check.group != group) {
            group = check.group;
            std::printf("\n%s\n", group.c_str());
        }
        std::printf("  [%-4s] %-44s %s\n", statusText(check.status), check.name.c_str(), check.detail.c_str());
        failed += check.status == CheckStatus::Failed;
        warned += check.status == CheckStatus::Warning;
    }
    std::printf("\n%zu checks: %d failed, %d warnings\n", checks.size(), failed, warned);
    return failed;
}

}  // namespace tbr
