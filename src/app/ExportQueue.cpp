#include "app/ExportQueue.hpp"

#include "core/BrandConfig.hpp"

#include "core/Log.hpp"
#include "core/PathText.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <format>
#include <string_view>
#include <system_error>

namespace tbr {
namespace {

namespace fs = std::filesystem;

/// Why `cut` cannot be exported because a file it needs is gone; empty when
/// everything is there. Said before the export starts rather than as a
/// decoder error from the middle of it.
std::string missingForCut(const Project& project, const std::string& cutId) {
    std::vector<std::string> names;
    std::error_code ec;
    const auto note = [&](const fs::path& file) {
        const std::string name = pathToUtf8(file.filename());
        if (!fs::exists(file, ec) && std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);
    };
    if (const Cut* cut = project.findCut(cutId)) {
        for (const Clip& clip : cut->clips) {
            if (const ProjectSource* source = project.findSource(clip.source)) note(source->file);
        }
        // A voice-over or a picture left out would still give a file that
        // says "done": the video without it is not the video that was made.
        for (const AudioClip& clip : cut->audioClips) note(clip.file);
        for (const Overlay& overlay : cut->overlays) {
            if (!overlay.file.empty()) note(overlay.file);
        }
    }
    if (!project.music.empty()) note(project.music);
    for (const fs::path& song : project.moreMusic) note(song);
    for (const ProjectSound& sound : project.sounds) {
        if (!sound.file.empty()) note(sound.file);
    }
    if (names.empty()) return {};
    std::string list;
    for (std::size_t i = 0; i < names.size() && i < 3; ++i) list += (i ? ", " : "") + names[i];
    if (names.size() > 3) list += ", ...";
    return "Cannot export: " + list + (names.size() == 1 ? " is" : " are") +
           " missing. Use Footage > Find missing files and choose the folder they are in.";
}

std::string safeName(const std::string& text) {
    std::string out;
    for (const char c : text) {
        const bool keep = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
        if (keep) {
            out += c;
        } else if (!out.empty() && out.back() != '-') {
            out += '-';
        }
    }
    while (!out.empty() && out.back() == '-') out.pop_back();
    return out.empty() ? "untitled" : out;
}

/// Lines that say nothing about how the export went: what the graphics
/// driver and bgfx print on some systems ("libEGL warning: DRI3 error", "BX
/// WARN dlopen failed: librenderdoc.so"), the export's own progress notes, and
/// FFmpeg's remarks about the files it reads ("UDTA parsing failed retrying
/// raw": metadata it skipped). All of it is in the export's log file; kept out
/// of a job's note so that a real warning or the reason for a failure shows.
bool isChatter(const std::string& line) {
    return line.rfind("libEGL ", 0) == 0 || line.rfind("MESA", 0) == 0 || line.find(": BX ") != std::string::npos ||
           line.find("] info ") != std::string::npos || line.find(" ffmpeg: ") != std::string::npos;
}

}  // namespace

std::string exportWarning(const std::string& line) {
    constexpr std::string_view kMark = "warning: ";
    return line.rfind(kMark, 0) == 0 ? line.substr(kMark.size()) : std::string{};
}

fs::path exportFileName(const fs::path& folder, const Project& project, const std::string& cutId,
                        const OutputPreset& preset, const std::string& prefix, const std::vector<fs::path>& promised) {
    const int fps = static_cast<int>(std::lround(project.frameRate.perSecond()));
    const std::string stem = prefix + "_" + safeName(project.name) + "_" + safeName(cutId) + "_" + std::string(preset.id) +
                             "_" + std::to_string(fps) + "fps_v";
    std::error_code ec;
    for (int version = 1;; ++version) {
        fs::path candidate = folder / pathFromUtf8(stem + std::format("{:02}", version) + ".mp4");
        fs::path part = candidate;
        part += ".part";
        const bool taken = std::find(promised.begin(), promised.end(), candidate) != promised.end();
        if (!taken && !fs::exists(candidate, ec) && !fs::exists(part, ec)) return candidate;
    }
}

fs::path thumbnailFileName(const fs::path& folder, const Project& project, const std::string& prefix) {
    const std::string stem = prefix + "_" + safeName(project.name) + "_thumbnail_v";
    std::error_code ec;
    for (int version = 1;; ++version) {
        fs::path candidate = folder / pathFromUtf8(stem + std::format("{:02}", version) + ".png");
        if (!fs::exists(candidate, ec)) return candidate;
    }
}

std::string thumbnailFolderStem(const Project& project, const std::string& prefix) { return prefix + "_" + safeName(project.name) + "_thumbnails_v"; }

std::vector<fs::path> thumbnailFolders(const fs::path& folder, const std::string& stem) {
    std::vector<std::pair<long, fs::path>> found;
    std::error_code ec;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = pathToUtf8(it->path().filename());
        if (name.rfind(stem, 0) != 0 || name.size() == stem.size() || name.size() > stem.size() + 9) continue;
        const std::string number = name.substr(stem.size());
        std::error_code missing;
        if (number.find_first_not_of("0123456789") != std::string::npos || !fs::exists(it->path() / "thumbnails.json", missing)) continue;
        found.emplace_back(std::strtol(number.c_str(), nullptr, 10), it->path());
    }
    std::sort(found.begin(), found.end());
    std::vector<fs::path> out;
    for (auto& [number, path] : found) out.push_back(std::move(path));
    return out;
}

fs::path thumbnailFolderName(const fs::path& folder, const Project& project, const std::string& prefix, const std::vector<fs::path>& promised) {
    const std::string stem = thumbnailFolderStem(project, prefix);
    std::error_code ec;
    for (int version = 1;; ++version) {
        fs::path candidate = folder / pathFromUtf8(stem + std::format("{:02}", version));
        if (std::find(promised.begin(), promised.end(), candidate) == promised.end() && !fs::exists(candidate, ec)) return candidate;
    }
}

std::string ExportQueue::addThumbnails(const Project& project, const std::string& cutId, const fs::path& folder, int set, long long frame) {
    if (std::string missing = missingForCut(project, cutId); !missing.empty()) return missing;
    std::error_code ec;
    fs::create_directories(folder, ec);
    if (ec) return "cannot create the folder " + pathToUtf8(folder) + ": " + ec.message();
    ExportJob job;
    job.snapshot = folder / pathFromUtf8(".tbr_export_" + std::to_string(++snapshotCounter_) + "_" + std::to_string(SDL_GetTicks()) + ".tbrproj");
    if (auto error = saveProject(project, job.snapshot)) return *error;
    job.label = "Thumbnails";
    if (const Cut* cut = project.findCut(cutId); cut && project.cuts.size() > 1) job.label = cut->name + ": thumbnails";
    job.thumbnails = true;
    job.thumbnailSet = set;
    job.thumbnailFrame = frame;
    job.cutId = cutId;
    job.output = thumbnailFolderName(folder, project, filePrefix(project), promisedFiles());
    jobs_.push_back(std::move(job));
    return {};
}

std::string ExportQueue::addStill(const Project& project, const std::string& cutId, const OutputPreset& preset,
                                  long long frame, const fs::path& folder) {
    if (std::string missing = missingForCut(project, cutId); !missing.empty()) return missing;
    std::error_code ec;
    fs::create_directories(folder, ec);
    if (ec) return "cannot create the folder " + pathToUtf8(folder) + ": " + ec.message();
    const fs::path snapshot = folder / pathFromUtf8(".tbr_export_" + std::to_string(++snapshotCounter_) + "_" +
                                                    std::to_string(SDL_GetTicks()) + ".tbrproj");
    if (auto error = saveProject(project, snapshot)) return *error;
    ExportJob job;
    job.label = "Frame " + std::to_string(frame) + ", " + std::string(preset.label);
    job.presetId = std::string(preset.id);
    job.snapshot = snapshot;
    job.stillFrame = frame;
    const std::string stem = filePrefix(project) + "_" + safeName(project.name) + "_" + safeName(cutId) + "_" + std::string(preset.id) + "_frame" +
                             std::format("{:05}", frame);
    job.output = folder / pathFromUtf8(stem + ".png");
    const std::vector<fs::path> promised = promisedFiles();
    for (int version = 2; fs::exists(job.output, ec) || std::find(promised.begin(), promised.end(), job.output) != promised.end(); ++version) {
        job.output = folder / pathFromUtf8(stem + "_v" + std::format("{:02}", version) + ".png");
    }
    job.cutId = cutId;
    jobs_.push_back(std::move(job));
    return {};
}

ExportQueue::~ExportQueue() { cancelAll(); }

void ExportQueue::configure(fs::path root, fs::path brandFile, std::string backend) {
    root_ = std::move(root);
    brandFile_ = std::move(brandFile);
    backend_ = std::move(backend);
}

std::string ExportQueue::filePrefix(const Project& project) const {
    // Read each time: the brand profile can be edited while the program runs.
    BrandLoadResult brand = loadBrandConfig(brandFile_);
    if (brand.ok() && !project.brandOverrides.empty()) brand = applyBrandOverrides(*brand.config, project.brandOverrides);
    return brand.ok() ? exportPrefix(*brand.config) : std::string("video");
}

std::vector<fs::path> ExportQueue::promisedFiles() const {
    // A file an export has yet to write is not on the disk, but its name is given away.
    std::vector<fs::path> files;
    for (const ExportJob& job : jobs_) {
        if (job.state == ExportJob::State::Waiting || job.state == ExportJob::State::Running) files.push_back(job.output);
    }
    return files;
}

bool ExportQueue::busy() const {
    return std::any_of(jobs_.begin(), jobs_.end(), [](const ExportJob& job) {
        return job.state == ExportJob::State::Waiting || job.state == ExportJob::State::Running;
    });
}

std::string ExportQueue::add(const Project& project, const std::string& cutId, const std::vector<OutputPreset>& presets,
                             const fs::path& folder, bool draft) {
    if (presets.empty()) return "choose at least one format to export";
    if (std::string missing = missingForCut(project, cutId); !missing.empty()) return missing;
    std::error_code ec;
    fs::create_directories(folder, ec);
    if (ec) return "cannot create the folder " + pathToUtf8(folder) + ": " + ec.message();

    // One snapshot shared by this batch. It lives in the export folder so the
    // relative paths inside it stay short and valid.
    const fs::path snapshot = folder / pathFromUtf8(".tbr_export_" + std::to_string(++snapshotCounter_) + "_" +
                                                    std::to_string(SDL_GetTicks()) + ".tbrproj");
    if (auto error = saveProject(project, snapshot)) return *error;

    for (const OutputPreset& preset : presets) {
        ExportJob job;
        job.label = std::string(preset.label);
        if (const Cut* cut = project.findCut(cutId); cut && project.cuts.size() > 1) job.label = cut->name + ": " + job.label;
        job.presetId = std::string(preset.id);
        job.snapshot = snapshot;
        job.draft = draft;
        job.output = exportFileName(folder, project, cutId, preset, filePrefix(project), promisedFiles());
        job.cutId = cutId;
        jobs_.push_back(std::move(job));
    }
    return {};
}

void ExportQueue::startNext() {
    for (std::size_t i = 0; i < jobs_.size(); ++i) {
        ExportJob& job = jobs_[i];
        if (job.state != ExportJob::State::Waiting) continue;

        const char* base = SDL_GetBasePath();
#ifdef _WIN32
        const fs::path program = pathFromUtf8(base ? base : "") / "tbr_studio.exe";
#else
        const fs::path program = pathFromUtf8(base ? base : "") / "tbr_studio";
#endif
        const std::string& cutId = job.cutId;
        std::vector<std::string> args = {pathToUtf8(program), "render", pathToUtf8(job.snapshot), pathToUtf8(job.output),
                                         "--preset",          job.presetId, "--cut", cutId, "--root", pathToUtf8(root_),
                                         "--brand",           pathToUtf8(brandFile_), "--backend", backend_,
                                         "--progress-lines",  "--background"};
        if (job.draft) args.emplace_back("--draft");
        if (job.stillFrame >= 0) {
            args.insert(args.end(), {"--still", std::to_string(job.stillFrame)});
        }
        if (job.thumbnails) {
            args = {pathToUtf8(program), "thumbnails", pathToUtf8(job.snapshot), pathToUtf8(job.output), "--cut", cutId,
                    "--set", std::to_string(job.thumbnailSet + 1), "--root", pathToUtf8(root_), "--brand", pathToUtf8(brandFile_),
                    "--backend", backend_, "--background"};
            if (job.thumbnailFrame >= 0) args.insert(args.end(), {"--frame", std::to_string(job.thumbnailFrame)});
        }
        std::vector<const char*> argv;
        for (const std::string& arg : args) argv.push_back(arg.c_str());
        argv.push_back(nullptr);

        const SDL_PropertiesID props = SDL_CreateProperties();
        SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, argv.data());
        SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
        SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);
        SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_NULL);
        process_ = SDL_CreateProcessWithProperties(props);
        SDL_DestroyProperties(props);
        if (!process_) {
            finish(job, ExportJob::State::Failed, std::string("could not start the export: ") + SDL_GetError());
            continue;
        }
        job.state = ExportJob::State::Running;
        log::toFile(log::Level::Info, "export " + job.label + " started: " + pathToUtf8(job.output) + (job.draft ? " (draft)" : ""));
        running_ = i;
        pending_.clear();
        return;
    }
}

void ExportQueue::finish(ExportJob& job, ExportJob::State state, const std::string& message) {
    job.state = state;
    if (!message.empty()) job.message = message;
    // The editor's own log says how each export ended; the export's own run
    // has a log file of its own with the details.
    if (state == ExportJob::State::Failed) {
        log::toFile(log::Level::Error, "export " + job.label + " to " + pathToUtf8(job.output) + " failed: " + job.message);
    } else if (state == ExportJob::State::Done) {
        log::toFile(log::Level::Info, "export " + job.label + " written to " + pathToUtf8(job.output) +
                                          (job.message.empty() ? "" : " (last note: " + job.message + ")"));
    } else if (state == ExportJob::State::Canceled) {
        log::toFile(log::Level::Info, "export " + job.label + " canceled");
    }
    if (state == ExportJob::State::Done) job.progress = 1.0;
    // Remove the snapshot once no other job needs it.
    const bool stillNeeded = std::any_of(jobs_.begin(), jobs_.end(), [&](const ExportJob& other) {
        return other.snapshot == job.snapshot &&
               (other.state == ExportJob::State::Waiting || other.state == ExportJob::State::Running);
    });
    if (!stillNeeded && !job.snapshot.empty()) {
        std::error_code ec;
        fs::remove(job.snapshot, ec);
    }
}

void ExportQueue::update() {
    if (!process_) {
        startNext();
        return;
    }
    ExportJob& job = jobs_[running_];
    if (SDL_IOStream* output = SDL_GetProcessOutput(process_)) {
        char buffer[4096];
        for (;;) {
            const std::size_t got = SDL_ReadIO(output, buffer, sizeof buffer);
            if (got == 0) break;
            pending_.append(buffer, got);
        }
    }
    for (std::size_t end; (end = pending_.find_first_of("\r\n")) != std::string::npos;) {
        const std::string line = pending_.substr(0, end);
        pending_.erase(0, end + 1);
        if (line.rfind("progress ", 0) == 0) {
            job.progress = std::clamp(std::atof(line.c_str() + 9), 0.0, 1.0);
        } else if (line.rfind("Wrote ", 0) != 0 && line.find_first_not_of(" \t") != std::string::npos &&
                   (!exportWarning(line).empty() || line.find('%') == std::string::npos) && line.rfind("  ", 0) != 0 && !isChatter(line)) {
            job.message = line;  // a warning, or the reason for a failure
            // What a finished export left out is said with it, not only in its log.
            if (const std::string warning = exportWarning(line); !warning.empty()) {
                if (job.warning.empty()) job.warning = warning;
                else if (job.warning.find(warning) == std::string::npos && job.warning.size() < 600) job.warning += "\n" + warning;
            }
        }
    }
    int exitCode = 0;
    if (SDL_WaitProcess(process_, false, &exitCode)) {
        SDL_DestroyProcess(process_);
        process_ = nullptr;
        if (exitCode == 0) {
            finish(job, ExportJob::State::Done, {});
        } else {
            finish(job, ExportJob::State::Failed, job.message.empty() ? "the export stopped unexpectedly" : job.message);
        }
    }
}

void ExportQueue::cancelAll() {
    if (process_) {
        SDL_KillProcess(process_, true);
        SDL_WaitProcess(process_, true, nullptr);
        SDL_DestroyProcess(process_);
        process_ = nullptr;
        ExportJob& job = jobs_[running_];
        finish(job, ExportJob::State::Canceled, "canceled");
        // The killed process could not tidy up after itself.
        std::error_code ec;
        fs::path part = job.output;
        part += ".part";
        fs::remove(part, ec);
    }
    for (ExportJob& job : jobs_) {
        if (job.state == ExportJob::State::Waiting) finish(job, ExportJob::State::Canceled, "canceled");
    }
}

void ExportQueue::clearFinished() {
    if (process_) {
        // Keep indices stable while a job runs: only drop jobs after it.
        return;
    }
    std::erase_if(jobs_, [](const ExportJob& job) {
        return job.state != ExportJob::State::Waiting && job.state != ExportJob::State::Running;
    });
}

}  // namespace tbr
