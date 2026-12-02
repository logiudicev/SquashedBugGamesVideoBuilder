// TBR Trailer Studio entry point: one program, interface or command line.

#include "app/Doctor.hpp"
#include "app/StudioApp.hpp"
#include "core/OutputPreset.hpp"
#include "core/PathText.hpp"
#include "platform/Resources.hpp"
#include "render/GpuDevice.hpp"
#include "version.hpp"

#include <CLI/CLI.hpp>
#include <SDL3/SDL_main.h>
#include <spdlog/spdlog.h>

#include <cstdio>
#include <string>

int main(int argc, char** argv) {
    CLI::App cli{"TBR Trailer Studio: automated promo and trailer builder for Titans: Blood Rage."};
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
    cli.add_option("--screenshot", screenshotText, "Open the interface, save a PNG of it to this file and exit")
        ->group("Diagnostics");
    CLI11_PARSE(cli, argc, argv);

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
    return tbr::runStudio(options);
}
