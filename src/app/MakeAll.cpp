#include "app/MakeAll.hpp"

#include "app/ExportQueue.hpp"
#include "core/OutputPreset.hpp"
#include "core/PathText.hpp"
#include "core/Project.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstdio>
#include <optional>

namespace tbr {
namespace fs = std::filesystem;
namespace {

/// Runs this program with the given arguments, its output going straight to
/// the terminal, and waits. Returns the exit code, or -1 if it could not start.
int runSelf(const std::vector<std::string>& arguments) {
    const char* base = SDL_GetBasePath();
#ifdef _WIN32
    const fs::path program = pathFromUtf8(base ? base : "") / "tbr_studio.exe";
#else
    const fs::path program = pathFromUtf8(base ? base : "") / "tbr_studio";
#endif
    const std::string programText = pathToUtf8(program);
    std::vector<const char*> argv{programText.c_str()};
    for (const std::string& argument : arguments) argv.push_back(argument.c_str());
    argv.push_back(nullptr);

    const SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, argv.data());
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_NULL);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_INHERITED);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER, SDL_PROCESS_STDIO_INHERITED);
    SDL_Process* process = SDL_CreateProcessWithProperties(props);
    SDL_DestroyProperties(props);
    if (!process) {
        std::fprintf(stderr, "could not start %s: %s\n", programText.c_str(), SDL_GetError());
        return -1;
    }
    int exitCode = -1;
    SDL_WaitProcess(process, true, &exitCode);
    SDL_DestroyProcess(process);
    return exitCode;
}

void append(std::vector<std::string>& to, const std::vector<std::string>& from) { to.insert(to.end(), from.begin(), from.end()); }

}  // namespace

int makeAll(const MakeAllOptions& options) {
    // Which formats.
    std::vector<OutputPreset> presets;
    if (options.presetIds.empty()) {
        for (const OutputPreset& preset : outputPresets()) {
            const bool is4k = std::max(preset.width, preset.height) > 1920;
            if (is4k == options.fourK) presets.push_back(preset);
        }
    } else {
        for (const std::string& id : options.presetIds) {
            const auto preset = findOutputPreset(id);
            if (!preset) {
                std::fprintf(stderr, "\"%s\" is not an output format; see --list-presets\n", id.c_str());
                return 2;
            }
            presets.push_back(*preset);
        }
    }

    std::error_code ec;
    fs::create_directories(options.folder, ec);
    if (ec) {
        std::fprintf(stderr, "cannot create the folder %s: %s\n", pathToUtf8(options.folder).c_str(), ec.message().c_str());
        return 1;
    }
    const fs::path folder = fs::absolute(options.folder, ec);
    const std::string name = !options.name.empty() ? options.name : pathToUtf8(folder.filename());
    const fs::path projectFile = folder / pathFromUtf8((name.empty() ? std::string("trailer") : name) + ".tbrproj");
    const int variations = std::clamp(options.variations, 1, 20);
    const int steps = 1 + variations * (1 + static_cast<int>(presets.size())) + (options.thumbnail ? 2 : 0);
    int step = 0;
    const auto announce = [&](const std::string& what) {
        std::printf("\n[%d/%d] %s\n", ++step, steps, what.c_str());
        std::fflush(stdout);
    };

    announce("Creating the project");
    std::vector<std::string> arguments{"new", pathToUtf8(projectFile)};
    append(arguments, options.files);
    arguments.insert(arguments.end(), {"--force", "--name", name});
    append(arguments, options.newArgs);
    append(arguments, options.commonArgs);
    if (const int code = runSelf(arguments); code != 0) return code < 0 ? 1 : code;

    int failures = 0;
    std::vector<fs::path> written, projects;
    std::optional<Project> lastProject;
    for (int variation = 0; variation < variations; ++variation) {
        // Each edit is its own project file, so any of them can be opened and adjusted.
        const fs::path editFile = variation == 0 ? projectFile
                                                 : folder / pathFromUtf8(name + " - edit " + std::to_string(variation + 1) + ".tbrproj");
        const std::string label = variations > 1 ? " (edit " + std::to_string(variation + 1) + " of " + std::to_string(variations) + ")" : "";
        announce("Editing to the music" + label);
        arguments = {"autoedit", pathToUtf8(projectFile), "--profile", options.profile};
        if (variation > 0) arguments.insert(arguments.end(), {"-o", pathToUtf8(editFile)});
        // Different seeds give different edits; with no seed given, count up from the project's own (1).
        if (options.seed != 0 || variation > 0) {
            arguments.insert(arguments.end(), {"--seed", std::to_string((options.seed != 0 ? options.seed : 1) + static_cast<unsigned long long>(variation))});
        }
        append(arguments, options.autoArgs);
        append(arguments, options.commonArgs);
        if (const int code = runSelf(arguments); code != 0) return code < 0 ? 1 : code;

        const ProjectLoadResult loaded = loadProject(editFile);
        if (!loaded.project || loaded.project->cuts.empty()) {
            std::fprintf(stderr, "%s\n", loaded.error.empty() ? "the project has no cut to render" : loaded.error.c_str());
            return 1;
        }
        const Project& project = *loaded.project;
        const std::string cutId = project.cuts.front().id;
        projects.push_back(editFile);
        for (const OutputPreset& preset : presets) {
            announce("Rendering " + std::string(preset.label) + label);
            // The file name's version number tells the edits apart: v01, v02, ...
            const fs::path output = exportFileName(folder, project, cutId, preset, options.filePrefix);
            arguments = {"render", pathToUtf8(editFile), pathToUtf8(output), "--preset", std::string(preset.id), "--cut", cutId};
            if (options.draft) arguments.emplace_back("--draft");
            append(arguments, options.commonArgs);
            if (runSelf(arguments) == 0) {
                written.push_back(output);
            } else {
                ++failures;
                std::fprintf(stderr, "%s failed; carrying on with the rest\n", std::string(preset.label).c_str());
            }
        }
        lastProject = loaded.project;
    }
    const Project& project = *lastProject;
    if (options.thumbnail) {
        announce("Making thumbnails for YouTube, TikTok, Reels, Shorts and Instagram");
        const fs::path set = thumbnailFolderName(folder, project, options.filePrefix);
        arguments = {"thumbnails", pathToUtf8(projectFile), pathToUtf8(set)};
        append(arguments, options.commonArgs);
        if (runSelf(arguments) == 0) {
            written.push_back(set);
        } else {
            ++failures;
        }
        announce("Drawing the box-art thumbnail");
        const fs::path output = thumbnailFileName(folder, project, options.filePrefix);
        arguments = {"thumbnail", pathToUtf8(output)};
        if (!options.headline.empty()) arguments.insert(arguments.end(), {"--headline", options.headline});
        append(arguments, options.commonArgs);
        if (runSelf(arguments) == 0) {
            written.push_back(output);
        } else {
            ++failures;
        }
    }

    std::printf("\nIn %s:\n", pathToUtf8(folder).c_str());
    for (const fs::path& file : written) std::printf("  %s\n", pathToUtf8(file.filename()).c_str());
    for (const fs::path& file : projects) {
        std::printf("  %s  (open it in tbr_studio to adjust the edit)\n", pathToUtf8(file.filename()).c_str());
    }
    if (failures > 0) std::fprintf(stderr, "%d of %d outputs failed.\n", failures, static_cast<int>(presets.size()) * variations + (options.thumbnail ? 2 : 0));
    return failures > 0 ? 1 : 0;
}

}  // namespace tbr
