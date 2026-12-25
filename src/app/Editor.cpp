#include "app/Editor.hpp"
#include "app/PrefilledText.hpp"

#include "core/CubeLut.hpp"
#include "core/FolderListing.hpp"

#include "analysis/BeatTracker.hpp"
#include "analysis/HudDetect.hpp"
#include "editor/MusicPlan.hpp"

#include "core/Log.hpp"
#include "platform/Resources.hpp"
#include "core/PathText.hpp"
#include "core/SpeedRamp.hpp"
#include "media/AudioReader.hpp"
#include "ui/ImGuiBgfx.hpp"
#include "version.hpp"

#include <cctype>
#include <SDL3/SDL.h>
#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <format>
#include <numeric>

namespace tbr {
namespace {

namespace fs = std::filesystem;

constexpr int kPreviewLongSide = 960;
constexpr ImVec4 kErrorColor{1.0f, 0.45f, 0.40f, 1.0f};
constexpr ImVec4 kWarnColor{1.0f, 0.78f, 0.35f, 1.0f};
constexpr ImVec4 kOkColor{0.45f, 0.85f, 0.50f, 1.0f};

const SDL_DialogFileFilter kProjectFilter[] = {{"TBR Trailer Studio project", "tbrproj"}};
const SDL_DialogFileFilter kVideoFilter[] = {{"Video", "mp4;mov;mkv;webm;avi;m4v;ts;flv;mts;m2ts;mpg;mpeg;wmv;3gp"}, {"All files", "*"}};
const SDL_DialogFileFilter kAudioFilter[] = {{"Audio", "wav;flac;mp3;ogg;opus;m4a;aac;aif;aiff;wma;caf"}, {"All files", "*"}};

const SDL_DialogFileFilter kPictureFilter[] = {{"Pictures and moving logos", "png;jpg;jpeg;bmp;tga;webp;gif;apng;webm;mov;mp4;m4v;mkv;avi"}, {"All files", "*"}};
const SDL_DialogFileFilter kFontFilter[] = {{"Fonts", "ttf;otf;ttc"}, {"All files", "*"}};
const SDL_DialogFileFilter kGradeFilter[] = {{"Color grades (.cube)", "cube"}, {"All files", "*"}};
const SDL_DialogFileFilter kSpeechModelFilter[] = {{"Speech models (ggml .bin)", "bin"}, {"All files", "*"}};
const SDL_DialogFileFilter kSubtitleFilter[] = {{"Subtitles (.srt, .vtt)", "srt;vtt"}, {"All files", "*"}};

/// Minutes, seconds and hundredths ("01:03.50" is a minute and three and a
/// half seconds); the frame number is shown beside it.
std::string timecode(std::int64_t frame, Rate rate) {
    const double fps = rate.perSecond();
    const std::int64_t hundredths = fps > 0.0 ? static_cast<std::int64_t>(static_cast<double>(frame) * 100.0 / fps + 1e-6) : 0;
    const std::int64_t seconds = hundredths / 100;
    return std::format("{:02}:{:02}.{:02}", seconds / 60, seconds % 60, hundredths % 100);
}

std::string fileLabel(const fs::path& file) { return pathToUtf8(file.filename()); }

/// What an overlay is, in a word or two, for its inspector heading.
const char* overlayKindName(OverlayKind kind) {
    switch (kind) {
        case OverlayKind::Text: return "Text";
        case OverlayKind::GameLogo: return "Game logo";
        case OverlayKind::StudioLogo: return "Studio logo";
        case OverlayKind::StudioCard: return "Studio card";
        case OverlayKind::Picture: return "Picture";
        case OverlayKind::TitleCard: return "Title card";
        case OverlayKind::CharacterCard: return "Character reveal";
        case OverlayKind::MoveName: return "Move name";
        case OverlayKind::ChapterCard: return "Chapter card";
        case OverlayKind::ProgressBar: return "Progress bar";
        case OverlayKind::Captions: return "Captions";
        case OverlayKind::Notice: return "Content notice";
    }
    return "Overlay";
}

/// The words shown on an overlay's bar in the timeline.
std::string overlayLabel(const Overlay& overlay) {
    switch (overlay.kind) {
        case OverlayKind::Text:
        case OverlayKind::MoveName: return overlay.text;
        case OverlayKind::Picture: return fileLabel(overlay.file);
        case OverlayKind::CharacterCard: return overlay.text.empty() ? "Character reveal" : overlay.text;
        case OverlayKind::ChapterCard: return overlay.text.empty() ? "Chapter card" : overlay.text;
        default: return overlayKindName(overlay.kind);
    }
}

bool isVideoFile(const fs::path& file) {
    std::string ext = pathToUtf8(file.extension());
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    for (const char* known : {".mp4", ".mov", ".mkv", ".webm", ".avi", ".m4v", ".ts", ".flv", ".mts", ".m2ts", ".mpg", ".mpeg", ".wmv", ".3gp"}) {
        if (ext == known) return true;
    }
    return false;
}

/// Whether a file has sound and no picture, by looking inside it.
bool isSoundOnly(const fs::path& file) {
    const media::ProbeResult probed = media::probe(file);
    return probed.ok() && probed.info->audio && !probed.info->video;
}

bool isAudioFile(const fs::path& file) {
    std::string ext = pathToUtf8(file.extension());
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    for (const char* known : {".wav", ".flac", ".mp3", ".ogg", ".opus", ".m4a", ".aac", ".aif", ".aiff", ".wma", ".caf"}) {
        if (ext == known) return true;
    }
    return false;
}

}  // namespace

Editor::Editor(const StudioOptions& options, SDL_Window* window) : options_(options), window_(window) {
    // Automated checks can start zoomed in, to capture those states.
    if (options.screenshotTimelineZoom > 1.0) timelineView_.zoom = options.screenshotTimelineZoom, timelineView_.scroll = 1e9;
    if (options.screenshotPictureZoom > 1.0f) previewZoom_ = options.screenshotPictureZoom;
    if (options.screenshotTextSize > 0.0f) setInterfaceZoom(options.screenshotTextSize);
    reloadBrandProfile();
    if (!brand_.ok()) log::error("brand profile: {}", brand_.error);
    checks_ = runSystemChecks({options_.root, options_.brandFile});
    exports_.configure(options_.root, options_.brandFile, options_.backend);

    const auto presets = outputPresets();
    exportPresets_.assign(presets.size(), false);
    // The preview starts on 1080p landscape if the formats list has it, and
    // otherwise on the first format: the list is the user's and may be short.
    presetIndex_ = 0;
    for (std::size_t i = 0; i < presets.size(); ++i) {
        if (presets[i].id == "16x9-1080p") presetIndex_ = static_cast<int>(i);
    }
    for (std::size_t i = 0; i < presets.size(); ++i) {
        // A sensible first choice: landscape, vertical and square at 1080p,
        // the size their platforms show. 4K is there to tick when it is wanted;
        // it takes several times the time and the disk space.
        const std::string_view id = presets[i].id;
        exportPresets_[i] = id == "16x9-1080p" || id == "9x16-1080p" || id == "1x1-1080p";
    }
    // With a formats list of the user's own, none of those may exist.
    if (!exportPresets_.empty() && std::find(exportPresets_.begin(), exportPresets_.end(), true) == exportPresets_.end()) exportPresets_[0] = true;
    // Choices remembered from last time. Automated screenshots start from
    // the defaults so that they always look the same.
    if (options_.screenshot.empty()) {
        if (char* folder = SDL_GetPrefPath("Squashed Bug Games", "TBR Trailer Studio")) {
            preferencesFile_ = pathFromUtf8(folder) / "preferences.json";
            unsavedBackup_ = pathFromUtf8(folder) / "unsaved project.tbrproj";
            SDL_free(folder);
        }
    }
    if (!preferencesFile_.empty()) {
        const Preferences remembered = loadPreferences(preferencesFile_);
        setInterfaceZoom(static_cast<float>(remembered.interfaceZoom));
        exportDraft_ = remembered.exportDraft;
        exportThumbnail_ = remembered.exportThumbnail;
        fullEditor_ = remembered.fullEditor;
        builtInFiles_ = remembered.builtInFileWindow;
        speechModel_ = remembered.speechModel;
        savedAreas_ = remembered.savedAreas;
        recentProjects_ = remembered.recentProjects;
        if (remembered.exportPresets) {
            for (std::size_t i = 0; i < presets.size(); ++i) {
                exportPresets_[i] = std::find(remembered.exportPresets->begin(), remembered.exportPresets->end(), presets[i].id) != remembered.exportPresets->end();
            }
        }
        savedPreferences_ = currentPreferences();
    }
    audioProblem_ = audio_.start();
    if (!audioProblem_.empty()) log::warn("{}", audioProblem_);
    std::error_code ec;
    if (!options_.project.empty()) {
        openProject(options_.project, true);
    } else if (!unsavedBackup_.empty() && fs::is_regular_file(unsavedBackup_, ec)) {
        offerUnsaved_ = true;  // the last session ended with work never saved: ask about it first
    } else if (options_.screenshot.empty()) {
        reopenLastProject();
    }
}

void Editor::reopenLastProject() {
    // Carry on where the last session ended: the project worked on last, if it is still there.
    std::error_code ec;
    for (const fs::path& file : recentProjects_) {
        if (fs::is_regular_file(file, ec)) {
            openProject(file, true);
            break;
        }
    }
}

void Editor::dropUnsavedBackup() {
    if (unsavedBackup_.empty()) return;
    std::error_code ec;
    fs::remove(unsavedBackup_, ec);
}

Preferences Editor::currentPreferences() const {
    Preferences preferences;
    preferences.interfaceZoom = static_cast<double>(std::round(interfaceZoom_ * 10.0f)) / 10.0;
    preferences.exportDraft = exportDraft_;
    preferences.exportThumbnail = exportThumbnail_;
    preferences.fullEditor = fullEditor_;
    preferences.builtInFileWindow = builtInFiles_;
    preferences.speechModel = speechModel_;
    preferences.savedAreas = savedAreas_;
    preferences.recentProjects = recentProjects_;
    std::vector<std::string> ids;
    const auto presets = outputPresets();
    for (std::size_t i = 0; i < presets.size() && i < exportPresets_.size(); ++i) {
        if (exportPresets_[i]) ids.emplace_back(presets[i].id);
    }
    preferences.exportPresets = std::move(ids);
    return preferences;
}

void Editor::rememberPreferences() {
    if (preferencesFile_.empty()) return;
    const Preferences now = currentPreferences();
    if (now == savedPreferences_) return;
    savedPreferences_ = now;
    if (const auto error = savePreferences(now, preferencesFile_)) log::warn("{}", *error);
}

Editor::~Editor() {
    hearing_.reset();
    download_.reset();
    autoEdit_.cancel = true;
    if (autoEdit_.worker.joinable()) autoEdit_.worker.join();
    exports_.cancelAll();
    rememberPreferences();
    sound_.unload();
    audio_.stop();
}

void Editor::releaseGpu() {
    pause();
    openThumbnails({});  // writes what is still to be written, and lets go of the textures
    renderer_.reset();
    markerRenderer_.reset();
}

std::string Editor::windowTitle() const {
    std::string title = session_.project().name;
    if (!session_.file().empty()) title += " (" + fileLabel(session_.file()) + ")";
    if (session_.modified()) title += " *";
    return title + " - TBR Trailer Studio";
}

const OutputPreset& Editor::preset() const { return outputPresets()[static_cast<std::size_t>(presetIndex_)]; }

fs::path Editor::defaultExportFolder() const {
    if (!session_.file().empty()) return session_.file().parent_path() / "exports";
    if (const char* videos = SDL_GetUserFolder(SDL_FOLDER_VIDEOS)) return pathFromUtf8(videos) / "TBR Trailer Studio";
    return fs::current_path() / "exports";
}

void Editor::status(const std::string& message, bool isError) {
    statusText_ = message;
    statusIsError_ = isError;
    statusTicks_ = SDL_GetTicks();
    if (isError) {
        log::error("{}", message);
    } else {
        log::info("{}", message);
    }
}

const media::MediaInfo* Editor::sourceInfo(const std::string& sourceId) {
    const ProjectSource* source = session_.project().findSource(sourceId);
    if (!source) return nullptr;
    const std::string key = pathToUtf8(source->file);
    auto it = probes_.find(key);
    if (it == probes_.end()) it = probes_.emplace(key, media::probe(source->file)).first;
    return it->second.ok() ? &*it->second.info : nullptr;
}

bool Editor::sourceMissing(const std::string& sourceId) {
    const Uint64 now = SDL_GetTicks();
    if (now - missingCheckedTicks_ > 2000 || missingCheckedRevision_ != session_.revision()) {
        missingCheckedTicks_ = now;
        missingCheckedRevision_ = session_.revision();
        std::set<std::string> nowMissing;
        std::error_code ec;
        for (const ProjectSource& source : session_.project().sources) {
            if (!fs::exists(source.file, ec)) nowMissing.insert(source.id);
        }
        // A file put back where it was is shown again without waiting for an edit.
        if (nowMissing != missingSources_) {
            rendererStale_ = true;
            probes_.clear();
        }
        missingSources_ = std::move(nowMissing);
    }
    return missingSources_.contains(sourceId);
}

// --- files -------------------------------------------------------------------

void Editor::filesCallback(void* userdata, const char* const* files, int) {
    // May be called from another thread: only queue the answer here.
    auto* request = static_cast<std::pair<Editor*, int>*>(userdata);
    FileAnswer answer;
    answer.id = request->second;
    if (!files) {
        // Not a cancel: the desktop could not show its file window at all.
        answer.failed = true;
        answer.why = SDL_GetError();
    }
    for (const char* const* file = files; file && *file; ++file) answer.paths.emplace_back(*file);
    {
        const std::lock_guard lock(request->first->dialogMutex_);
        request->first->fileAnswers_.push_back(std::move(answer));
    }
    delete request;
}

void Editor::askInApp(const FileAsk& ask) {
    FileBrowser::Request request;
    request.mode = ask.mode;
    request.title = ask.title;
    request.defaultName = ask.defaultName;
    if (ask.filters && ask.filterCount > 0) {
        request.kindLabel = ask.filters[0].name;
        request.extensions = extensionsOf(ask.filters[0].pattern);
    }
    if (!session_.file().empty()) {
        request.places.push_back({"This project", session_.file().parent_path()});
        if (!fileBrowser_.hasLastFolder()) request.startFolder = session_.file().parent_path();
    }
    fileBrowser_.open(std::move(request), ask.then);
}

fs::path Editor::dialogFolder() const {
    std::error_code ec;
    const auto usable = [&](const fs::path& folder) { return !folder.empty() && fs::is_directory(folder, ec); };
    if (usable(lastDialogFolder_)) return lastDialogFolder_;
    if (!session_.file().empty() && usable(session_.file().parent_path())) return session_.file().parent_path();
    // A new project: beside its footage or music, where people keep a game's captures.
    for (const ProjectSource& source : session_.project().sources) {
        if (usable(source.file.parent_path())) return source.file.parent_path();
    }
    if (!session_.project().music.empty() && usable(session_.project().music.parent_path())) return session_.project().music.parent_path();
    if (const char* home = SDL_GetUserFolder(SDL_FOLDER_HOME); home && usable(pathFromUtf8(home))) return pathFromUtf8(home);
    return {};
}

void Editor::askForFiles(FileAsk ask) {
    if (builtInFiles_) {
        askInApp(ask);
        return;
    }
    const int id = nextAskId_++;
    auto* request = new std::pair<Editor*, int>(this, id);
    // Desktop file windows take a bare name as nothing at all (and then open
    // wherever the program was started from), so always give a whole path.
    const fs::path folder = dialogFolder();
    std::string start;
    if (ask.mode == FileBrowser::Mode::SaveFile && !ask.defaultName.empty()) {
        start = pathToUtf8(folder / pathFromUtf8(ask.defaultName));
    } else if (!folder.empty()) {
        // A trailing separator opens the folder itself rather than selecting it in its parent.
        start = pathToUtf8(folder / "");
    }
    const char* where = start.empty() ? nullptr : start.c_str();
    const FileAsk& kept = asks_[id] = std::move(ask);
    switch (kept.mode) {
        case FileBrowser::Mode::OpenFile:
        case FileBrowser::Mode::OpenFiles:
            SDL_ShowOpenFileDialog(filesCallback, request, window_, kept.filters, kept.filterCount, where, kept.mode == FileBrowser::Mode::OpenFiles);
            break;
        case FileBrowser::Mode::SaveFile: SDL_ShowSaveFileDialog(filesCallback, request, window_, kept.filters, kept.filterCount, where); break;
        case FileBrowser::Mode::Folder: SDL_ShowOpenFolderDialog(filesCallback, request, window_, where, false); break;
    }
}

void Editor::pickFiles(PickKind kind, bool many, PickHandler then) {
    FileAsk ask;
    ask.mode = many ? FileBrowser::Mode::OpenFiles : FileBrowser::Mode::OpenFile;
    ask.filterCount = 2;
    switch (kind) {
        case PickKind::Audio: ask.filters = kAudioFilter; ask.title = many ? "Choose sounds" : "Choose a sound"; break;
        case PickKind::Picture: ask.filters = kPictureFilter; ask.title = "Choose a picture"; break;
        case PickKind::Font: ask.filters = kFontFilter; ask.title = "Choose a font"; break;
        case PickKind::ColorGrade: ask.filters = kGradeFilter; ask.title = "Choose a color grade"; break;
        case PickKind::SpeechModel: ask.filters = kSpeechModelFilter; ask.title = "Choose a speech model"; break;
        case PickKind::Subtitles: ask.filters = kSubtitleFilter; ask.title = "Choose subtitles"; break;
    }
    ask.then = std::move(then);
    askForFiles(std::move(ask));
}

void Editor::showDialog(DialogKind kind) {
    FileAsk ask;
    switch (kind) {
        case DialogKind::OpenProject:
            ask.title = "Open a project";
            ask.filters = kProjectFilter;
            ask.filterCount = 1;
            ask.then = [this](const std::vector<fs::path>& files) {
                const fs::path file = files.front();
                unlessUnsaved("open " + fileLabel(file), [this, file] { openProject(file, true); });
            };
            break;
        case DialogKind::SaveProject:
            ask.mode = FileBrowser::Mode::SaveFile;
            ask.title = "Save the project";
            ask.filters = kProjectFilter;
            ask.filterCount = 1;
            ask.defaultName = session_.file().empty() ? "trailer.tbrproj" : pathToUtf8(session_.file().filename());
            ask.then = [this, after = std::exchange(afterSave_, {})](const std::vector<fs::path>& files) {
                fs::path file = files.front();
                if (file.extension() != ".tbrproj") file += ".tbrproj";
                if (auto error = session_.saveAs(file)) {
                    status(*error, true);
                } else {
                    rememberRecent(file);
                    dropUnsavedBackup();  // it has a file of its own now
                    status("Saved " + fileLabel(file));
                    if (after) after();  // what was waiting for the project to be saved
                }
            };
            break;
        case DialogKind::AddFootage:
            ask.mode = FileBrowser::Mode::OpenFiles;
            ask.title = "Add footage";
            ask.filters = kVideoFilter;
            ask.filterCount = 2;
            ask.then = [this](const std::vector<fs::path>& files) {
                for (const fs::path& file : files) addFootage(pathToUtf8(file), true);
            };
            break;
        case DialogKind::ChooseMusic:
            ask.title = "Choose the music";
            ask.filters = kAudioFilter;
            ask.filterCount = 2;
            ask.then = [this](const std::vector<fs::path>& files) { setMusicFile(files.front()); };
            break;
        case DialogKind::ExportFolder:
            ask.mode = FileBrowser::Mode::Folder;
            ask.title = "Where exports go";
            ask.then = [this](const std::vector<fs::path>& files) { exportFolder_ = files.front(); };
            break;
        case DialogKind::RelinkFolder:
            ask.mode = FileBrowser::Mode::Folder;
            ask.title = "The folder with the missing files";
            ask.then = [this](const std::vector<fs::path>& files) { findMissingFiles({files.front()}, false); };
            break;
    }
    askForFiles(std::move(ask));
}

void Editor::handleDialogResults() {
    std::vector<FileAnswer> answers;
    {
        const std::lock_guard lock(dialogMutex_);
        answers.swap(fileAnswers_);
    }
    for (const FileAnswer& answer : answers) {
        const auto asked = asks_.find(answer.id);
        if (asked == asks_.end()) continue;
        const FileAsk ask = std::move(asked->second);
        asks_.erase(asked);
        if (answer.failed) {
            // No file window on this desktop: ours does the same job.
            log::warn("The desktop's file window did not open ({}); using the built-in one.", answer.why.empty() ? "no reason given" : answer.why);
            askInApp(ask);
            continue;
        }
        if (answer.paths.empty()) continue;  // canceled
        std::vector<fs::path> files;
        for (const std::string& path : answer.paths) files.push_back(pathFromUtf8(path));
        // The next file window opens where this one left off.
        lastDialogFolder_ = ask.mode == FileBrowser::Mode::Folder ? files.front() : files.front().parent_path();
        ask.then(files);
    }
}

void Editor::openProject(const fs::path& file, bool checkAutosave) {
    if (checkAutosave) {
        if (const auto autosave = EditSession::newerAutosave(file)) {
            recoverFile_ = file;
            recoverAutosave_ = *autosave;
            return;  // the recovery popup decides which one to open
        }
    }
    pause();
    if (auto error = session_.open(file)) {
        status(*error, true);
        return;
    }
    forgetProjectState();
    rememberRecent(file);
    dropUnsavedBackup();  // that work was saved or let go before this
    status("Opened " + fileLabel(file));
    // A project with footage and nothing on the timeline yet: build the edit.
    if (!session_.project().sources.empty() && session_.cut().clips.empty()) autoEditWanted_ = true;
    // Footage that was moved along with the project, or into a folder beside it, is found without asking.
    findMissingFiles({file.parent_path()}, true);
}

void Editor::undoOrRedo(bool redo) {
    const std::string cutBefore = session_.cut().id;
    if (redo) session_.redo();
    else session_.undo();
    // The step may belong to another cut, which is then shown: what was
    // selected is not in it (ids repeat from cut to cut, so Delete would
    // remove something the user never pointed at).
    if (session_.cut().id != cutBefore) {
        pause();
        clearSelection();
        frame_ = 0;
    }
}

void Editor::clearSelection() {
    selectedClip_.clear();
    selectedOverlay_.clear();
    selectedEffect_.clear();
    selectedSound_.clear();
    selectedEndCard_ = false;
}

std::string Editor::heldMessage() const {
    const auto& clips = session_.cut().clips;
    const char* button = fullEditor_ ? "Generate again" : "Make it again";
    if (std::any_of(clips.begin(), clips.end(), [](const Clip& clip) { return clip.locked; })) {
        return std::format("Shots you changed by hand are kept, so the edit was not made again. Press {} to apply the setting around them.", button);
    }
    return std::format("Shots were changed, removed or moved by hand, so the edit was not made again. {} makes the whole edit anew.", button);
}

void Editor::forgetProjectState() {
    // An edit still being made belongs to the project that is going away.
    autoEdit_.cancel = true;
    if (autoEdit_.worker.joinable()) autoEdit_.worker.join();
    autoEdit_.running = false;
    autoEdit_.done = false;
    autoEditWanted_ = false;
    cardsRemake_ = false;
    choicesRemake_ = false;
    spotlightRemake_ = false;
    openingsQueued_.clear();  // the openings still to be made were this project's
    openingsMaking_ = false;
    showMarker_ = markerPlaying_ = false;
    markerMove_.clear();
    skipped_.clear();
    markerSource_.clear();
    markIn_.reset();
    markOut_.reset();
    markerRenderer_.reset();
    markerRendererSource_.clear();
    autoNotes_.clear();
    hudNote_.clear();
    hudLookedIn_.clear();
    autoFoundBpm_ = 0.0;
    autoDropFrame_ = -1;
    tempoTaps_.clear();
    clearSelection();
    previewError_.clear();
    exportFolder_.clear();
    brandScopeKnown_ = false;
    frame_ = 0;
}

void Editor::startNewProject() {
    pause();
    forgetProjectState();
    session_.newProject();
    dropUnsavedBackup();
    status("New project. Drop footage and music on the window.");
}

void Editor::findMissingFiles(const std::vector<fs::path>& folders, bool quietWhenNothingMissing) {
    if (missingFiles(session_.project()).empty()) {
        if (!quietWhenNothingMissing) status("No files are missing.");
        return;
    }
    const RelinkResult result = session_.relink(folders);
    if (result.stillMissing.empty()) {
        status(std::format("Found {} in {} new place. Save the project to keep {}.",
                           result.found == 1 ? "1 moved file" : std::to_string(result.found) + " moved files",
                           result.found == 1 ? "its" : "their", result.found == 1 ? "it" : "them"));
        return;
    }
    std::string names;
    for (std::size_t i = 0; i < result.stillMissing.size() && i < 3; ++i) names += (i ? ", " : "") + result.stillMissing[i];
    if (result.stillMissing.size() > 3) names += ", ...";
    status("Cannot find " + names + ". Use Footage > Find missing files and choose the folder they are in.", true);
}

void Editor::saveOrAsk() {
    if (session_.file().empty()) {
        showDialog(DialogKind::SaveProject);
    } else if (auto error = session_.save()) {
        status(*error, true);
    } else {
        status("Saved " + fileLabel(session_.file()));
    }
}

void Editor::saveThen(std::function<void()> action) {
    if (session_.file().empty()) {
        afterSave_ = std::move(action);
        showDialog(DialogKind::SaveProject);  // runs the action once saved; nothing if canceled
    } else if (auto error = session_.save()) {
        status(*error, true);
    } else {
        status("Saved " + fileLabel(session_.file()));
        action();
    }
}

void Editor::unlessUnsaved(std::string what, std::function<void()> action) {
    if (!session_.modified()) {
        action();
        return;
    }
    discardWhat_ = std::move(what);
    afterDiscard_ = std::move(action);
}

void Editor::rememberRecent(const fs::path& file) {
    std::error_code ec;
    fs::path absolute = fs::absolute(file, ec);
    if (ec) absolute = file;
    absolute = absolute.lexically_normal();
    std::erase(recentProjects_, absolute);
    recentProjects_.insert(recentProjects_.begin(), absolute);
    if (recentProjects_.size() > kMaxRecentProjects) recentProjects_.resize(kMaxRecentProjects);
}

void Editor::addFootage(const std::string& path, bool appendClip) {
    const fs::path file = pathFromUtf8(path);
    const media::ProbeResult probed = media::probe(file);
    if (!probed.ok()) {
        status(probed.error, true);
        return;
    }
    if (!probed.info->video) {
        status(fileLabel(file) + " has no picture; to use it as music, choose it with Footage > Choose music", true);
        return;
    }
    if (probed.info->video->hdr) {
        status(fileLabel(file) + " is HDR, which is not supported; record in SDR", true);
        return;
    }
    const std::string id = session_.addSource(file);
    if (id.empty()) return;
    if (appendClip && cutIsAutomatic()) {
        // The editor's job: find the action in the footage and cut it to the
        // music. It starts by itself as soon as this batch of files is in.
        autoEditWanted_ = true;
    } else if (appendClip) {
        // An edit made by hand is left alone: the capture's first four
        // seconds go on the end, to trim in the inspector.
        const Rate rate = session_.project().frameRate;
        const std::int64_t available = std::max<std::int64_t>(1, rate.indexAt(probed.info->video->duration));
        const std::int64_t length = std::min<std::int64_t>(available, rate.indexAt(Time::fromSeconds(4)));
        selectedClip_ = session_.appendClip(id, Time{}, length);
        selectedOverlay_.clear();
        selectedEndCard_ = false;
    }
    status("Added " + fileLabel(file));
}

void Editor::setMusicFile(const fs::path& file) {
    session_.setMusic(file, session_.project().musicGainDb, Time{});
    // A new track gets its title from its file name; artist and album are kept.
    MusicCredit credit = session_.project().musicCredit;
    credit.title = songTitleFromFile(file);
    session_.setMusicCredit(credit);
    // New music means new cut points: redo an automatic edit to fit it.
    if (!session_.project().sources.empty() && cutIsAutomatic()) autoEditWanted_ = true;
    if (session_.project().cuts.size() > 1) status("The other cuts still follow the old song's beats. Show each one and press Generate again.");
}

bool Editor::cutIsAutomatic() const {
    const auto& clips = session_.cut().clips;
    if (session_.cut().handEdited) return false;
    return std::all_of(clips.begin(), clips.end(), [](const Clip& clip) { return !clip.locked && clip.id.starts_with("auto"); });
}

void Editor::fileDropped(const std::string& path) {
    const fs::path file = pathFromUtf8(path);
    if (file.extension() == ".tbrproj") {
        unlessUnsaved("open " + fileLabel(file), [this, file] { openProject(file, true); });
    } else if (isAudioFile(file) || (!isVideoFile(file) && isSoundOnly(file))) {
        // A file named like neither is judged by what is in it.
        setMusicFile(file);
        if (session_.project().cuts.size() == 1) status("Music set to " + fileLabel(file));
    } else {
        addFootage(path, true);
    }
}

// --- preview and playback ------------------------------------------------------

void Editor::ensureRenderer() {
    if (renderer_ && !rendererStale_ && rendererRevision_ == session_.revision() && rendererPreset_ == presetIndex_ && rendererCut_ == session_.cut().id) return;
    if (!brand_.ok()) {
        previewError_ = "The brand profile could not be loaded: " + brand_.error;
        renderer_.reset();
        return;
    }
    // A change that opens no new file (text, timing, levels, colors) is shown
    // by the renderer that is already running: typing must not stall or stop playback.
    if (renderer_ && rendererPreset_ == presetIndex_ && rendererCut_ == session_.cut().id && !session_.cut().clips.empty() &&
        renderer_->update(session_.project(), *brand_.config)) {
        // The sound follows the same edit; it only stops if it has to open something.
        if (!soundReady_ || !sound_.update(session_.project(), *brand_.config)) loadSound(previewOptions(preset(), kPreviewLongSide));
        rendererRevision_ = session_.revision();
        rendererStale_ = false;
        previewError_.clear();
        totalFrames_ = renderer_->totalFrames();
        if (frame_ >= totalFrames_) seek(totalFrames_ - 1);
        return;
    }
    pause();
    rendererStale_ = false;
    rendererRevision_ = session_.revision();
    rendererPreset_ = presetIndex_;
    rendererCut_ = session_.cut().id;
    renderer_.reset();
    sound_.unload();
    soundReady_ = false;
    previewError_.clear();
    totalFrames_ = session_.cut().totalFrames();
    if (session_.cut().clips.empty()) return;

    const RenderOptions options = previewOptions(preset(), kPreviewLongSide);
    const Uint64 rebuildStart = SDL_GetTicksNS();
    auto renderer = std::make_unique<CutRenderer>(session_.project(), *brand_.config, options);
    if (std::string error = renderer->prepare(); !error.empty()) {
        previewError_ = error;
        return;
    }
    if (std::getenv("TBR_FRAME_TIMES")) {
        std::fprintf(stderr, "preview rebuilt in %.1f ms\n", static_cast<double>(SDL_GetTicksNS() - rebuildStart) / 1e6);
    }
    totalFrames_ = renderer->totalFrames();
    frame_ = std::clamp<std::int64_t>(frame_, 0, std::max<std::int64_t>(totalFrames_ - 1, 0));
    renderer_ = std::move(renderer);
    loadSound(options);
}

void Editor::loadSound(const RenderOptions& options) {
    soundReady_ = false;
    if (!audio_.running()) return;  // nothing to play it on: the preview runs silently on the wall clock
    if (std::string error = sound_.load(session_.project(), *brand_.config, options); !error.empty()) {
        log::warn("preview sound: {}", error);
        status("The preview is silent: " + error, true);
        return;
    }
    soundReady_ = true;
}

RenderOptions Editor::previewOptions(const OutputPreset& shape, int longSide) const {
    RenderOptions options;
    options.cutId = session_.cut().id;
    options.preset = shape;
    if (!options_.root.empty()) options.soundFolder = options_.root / "assets" / "sfx";
    // The preview is the same picture at a smaller size.
    const double scale = static_cast<double>(longSide) / std::max(options.preset.width, options.preset.height);
    options.preset.width = std::max(2, static_cast<int>(std::lround(options.preset.width * scale / 2.0)) * 2);
    options.preset.height = std::max(2, static_cast<int>(std::lround(options.preset.height * scale / 2.0)) * 2);
    // Footage is handled at the size it is shown, not the size it was recorded.
    options.sourceHeightLimit = std::max(540, options.preset.height);
    // A moved or deleted capture must not hide the rest of the edit.
    options.missingFootageAsPlaceholder = true;
    return options;
}

void Editor::ensureCompareRenderer() {
    const auto presets = outputPresets();
    if (comparePreset_ < 0 || comparePreset_ >= static_cast<int>(presets.size()) || !renderer_ || !brand_.ok()) {
        compareRenderer_.reset();
        compareFor_ = nullptr;
        compareError_.clear();
        return;
    }
    // Kept in step with the preview: made again when it was, told of edits when it was.
    if (compareRenderer_ && compareFor_ == renderer_.get() && compareRendererPreset_ == comparePreset_) {
        if (compareRevision_ == rendererRevision_) return;
        if (compareRenderer_->update(session_.project(), *brand_.config)) {
            compareRevision_ = rendererRevision_;
            return;
        }
    }
    compareRenderer_.reset();
    compareFor_ = renderer_.get();
    compareRendererPreset_ = comparePreset_;
    compareRevision_ = rendererRevision_;
    compareError_.clear();
    auto renderer = std::make_unique<CutRenderer>(session_.project(), *brand_.config,
                                                  previewOptions(presets[static_cast<std::size_t>(comparePreset_)], kPreviewLongSide * 2 / 3));
    if (std::string error = renderer->prepare(); !error.empty()) {
        compareError_ = error;
        return;
    }
    compareRenderer_ = std::move(renderer);
}

void Editor::play() {
    if (!renderer_ || totalFrames_ <= 0) return;
    stopMarkerPlayback();  // one sound at a time
    if (frame_ >= totalFrames_ - 1) frame_ = 0;
    playing_ = true;
    playStartFrame_ = frame_;
    playStartTicks_ = SDL_GetTicksNS();
    soundClock_ = soundReady_;
    if (soundClock_) sound_.play(frame_);
}

void Editor::pause() {
    if (!playing_) return;
    playing_ = false;
    sound_.stop();
}

void Editor::seek(std::int64_t frame) {
    pause();
    frame_ = std::clamp<std::int64_t>(frame, 0, std::max<std::int64_t>(totalFrames_ - 1, 0));
}

void Editor::updatePlayback() {
    if (!playing_ || !renderer_) return;
    if (std::string error = sound_.takeError(); !error.empty()) {
        status(error, true);
        pause();
        return;
    }
    const Rate rate = session_.project().frameRate;
    // The sound is mixed ahead on its own thread (see PreviewSound), so a slow
    // frame here costs the picture a frame, never the music a gap.
    std::int64_t now;
    if (soundClock_) {
        // The sound card is the clock: the picture shows whichever frame the
        // sample now being played belongs to.
        const Time elapsed = media::kAudioRate.timeOf(audio_.played());
        now = rate.indexAt(rate.timeOf(playStartFrame_) + elapsed);
        if (sound_.finished() && audio_.queued() == 0) now = totalFrames_;
    } else {
        const double seconds = static_cast<double>(SDL_GetTicksNS() - playStartTicks_) / 1e9;
        now = playStartFrame_ + static_cast<std::int64_t>(seconds * rate.perSecond());
    }
    if (now >= totalFrames_) {
        frame_ = totalFrames_ - 1;
        pause();
    } else {
        frame_ = now;
    }
}

void Editor::previewPanel() {
    ImGui::Begin("Preview");
    const auto presets = outputPresets();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 13);
    if (ImGui::BeginCombo("##format", std::string(preset().label).c_str())) {
        for (int i = 0; i < static_cast<int>(presets.size()); ++i) {
            if (ImGui::Selectable(std::string(presets[static_cast<std::size_t>(i)].label).c_str(), i == presetIndex_)) presetIndex_ = i;
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    ImGui::Checkbox("Safe area", &showSafeArea_);
    ImGui::SameLine();
    // Another shape beside this one: one of each shape, at the size of the one shown.
    {
        std::vector<int> others;
        for (int i = 0; i < static_cast<int>(presets.size()); ++i) {
            const OutputPreset& each = presets[static_cast<std::size_t>(i)];
            if (each.aspect == preset().aspect || std::min(each.width, each.height) != std::min(preset().width, preset().height)) continue;
            if (std::none_of(others.begin(), others.end(), [&](int o) { return presets[static_cast<std::size_t>(o)].aspect == each.aspect; })) others.push_back(i);
        }
        if (comparePreset_ >= 0 && presets[static_cast<std::size_t>(comparePreset_)].aspect == preset().aspect) comparePreset_ = -1;
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9);
        const std::string shown = comparePreset_ < 0 ? "Compare: off" : "Beside: " + std::string(aspectLabel(presets[static_cast<std::size_t>(comparePreset_)].aspect));
        if (ImGui::BeginCombo("##compare", shown.c_str())) {
            if (ImGui::Selectable("Nothing beside it", comparePreset_ < 0)) comparePreset_ = -1;
            for (const int i : others) {
                const std::string label = std::string(aspectLabel(presets[static_cast<std::size_t>(i)].aspect)) + " beside it";
                if (ImGui::Selectable(label.c_str(), i == comparePreset_)) comparePreset_ = i;
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Shows the same moment in a second shape next to this one,\nto check framing and text in both at once.");
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%d x %d  -  %s", preset().width, preset().height, std::string(preset().platforms).c_str());

    ensureRenderer();
    ensureCompareRenderer();
    if (autoPlay_ && renderer_) {
        autoPlay_ = false;
        play();
    }
    updatePlayback();

    const float transportHeight = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y;
    ImVec2 area = ImGui::GetContentRegionAvail();
    area.y -= transportHeight;
    if (area.x > 16 && area.y > 16) {
        // With a second shape beside it, both share the width at the same height.
        const bool comparing = comparePreset_ >= 0;
        const OutputPreset& other = comparing ? outputPresets()[static_cast<std::size_t>(comparePreset_)] : preset();
        const float aspectMain = static_cast<float>(preset().width) / static_cast<float>(preset().height);
        const float aspectOther = comparing ? static_cast<float>(other.width) / static_cast<float>(other.height) : 0.0f;
        const float gap = comparing ? ImGui::GetFontSize() : 0.0f;
        const float height = std::min(area.y, (area.x - gap) / (aspectMain + aspectOther));
        const ImVec2 size(height * aspectMain, height);
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const float together = size.x + (comparing ? gap + height * aspectOther : 0.0f);
        const ImVec2 min(std::floor(origin.x + (area.x - together) * 0.5f), std::floor(origin.y + (area.y - size.y) * 0.5f));
        const ImVec2 max(min.x + size.x, min.y + size.y);
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(min, max, IM_COL32(0, 0, 0, 255));
        if (comparing) {
            const ImVec2 otherMin(max.x + gap, min.y), otherMax(max.x + gap + height * aspectOther, max.y);
            draw->AddRectFilled(otherMin, otherMax, IM_COL32(0, 0, 0, 255));
            bgfx::TextureHandle otherTexture = BGFX_INVALID_HANDLE;
            bool otherFlipped = false;
            std::string otherError = compareError_;
            if (compareRenderer_ && otherError.empty()) otherError = compareRenderer_->drawFrameLive(frame_, otherTexture, otherFlipped);
            if (bgfx::isValid(otherTexture) && otherError.empty()) {
                draw->AddImage(imgui_bgfx::textureId(otherTexture), otherMin, otherMax, ImVec2(0, otherFlipped ? 1.0f : 0.0f), ImVec2(1, otherFlipped ? 0.0f : 1.0f));
            } else if (!otherError.empty()) {
                draw->PushClipRect(otherMin, otherMax, true);
                draw->AddText(ImVec2(otherMin.x + 6, otherMin.y + 6), IM_COL32(255, 120, 100, 255), otherError.c_str());
                draw->PopClipRect();
            }
            draw->AddRect(otherMin, otherMax, IM_COL32(255, 255, 255, 40));
            draw->AddText(ImVec2(otherMin.x + 6, otherMax.y - ImGui::GetFontSize() - 4), IM_COL32(255, 255, 255, 170), std::string(aspectLabel(other.aspect)).c_str());
        }

        bgfx::TextureHandle texture = BGFX_INVALID_HANDLE;
        bool flipped = false;
        std::string error = previewError_;
        if (renderer_ && error.empty()) error = renderer_->drawFrameLive(frame_, texture, flipped);
        // Zoomed in, the view shows 1/zoom of the picture around previewCenter_.
        const float half = 0.5f / previewZoom_;
        previewCenter_.x = std::clamp(previewCenter_.x, half, 1.0f - half);
        previewCenter_.y = std::clamp(previewCenter_.y, half, 1.0f - half);
        const ImVec2 shown0(previewCenter_.x - half, previewCenter_.y - half), shown1(previewCenter_.x + half, previewCenter_.y + half);
        // Where a point of the picture (0 to 1 each way) is on screen.
        const auto onScreen = [&](float px, float py) {
            return ImVec2(min.x + (px - shown0.x) * previewZoom_ * size.x, min.y + (py - shown0.y) * previewZoom_ * size.y);
        };
        if (bgfx::isValid(texture) && error.empty()) {
            draw->AddImage(imgui_bgfx::textureId(texture), min, max, ImVec2(shown0.x, flipped ? 1.0f - shown0.y : shown0.y),
                           ImVec2(shown1.x, flipped ? 1.0f - shown1.y : shown1.y));
        } else {
            std::string building;
            if (autoEdit_.running) {
                const std::lock_guard lock(autoEdit_.mutex);
                building = "Building the edit: " + autoEdit_.stage + " (" + std::to_string(static_cast<int>(autoEdit_.progress.load() * 100.0)) + "%)";
            }
            const char* hint = !error.empty()      ? error.c_str()
                               : !building.empty() ? building.c_str()
                                                   : "Drop gameplay captures and a song here.\nThe edit is built automatically.";
            const ImVec2 textSize = ImGui::CalcTextSize(hint, nullptr, false, size.x * 0.8f);
            ImGui::SetCursorScreenPos(ImVec2(min.x + (size.x - textSize.x) * 0.5f, min.y + (size.y - textSize.y) * 0.5f));
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + size.x * 0.8f);
            ImGui::TextColored(error.empty() ? ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled) : kErrorColor, "%s", hint);
            ImGui::PopTextWrapPos();
        }
        if (showSafeArea_) {
            // Same margins the renderer keeps text inside (see ProjectRenderer::safeArea).
            const Margins m = SafeZones::defaults().textMargins(preset().aspect);
            draw->PushClipRect(min, max, true);
            draw->AddRect(onScreen(static_cast<float>(m.left), static_cast<float>(m.top)),
                          onScreen(1.0f - static_cast<float>(m.right), 1.0f - static_cast<float>(m.bottom)), IM_COL32(255, 255, 255, 90));
            draw->PopClipRect();
        }
        draw->AddRect(min, max, IM_COL32(255, 255, 255, 40));
        if (previewZoom_ > 1.0f) {
            const std::string label = std::format("Zoomed in to look closer: {:.0f} %. Exports show it all. Double-click to go back.", previewZoom_ * 100.0f);
            draw->AddText(ImVec2(min.x + 8, min.y + 6), IM_COL32(255, 255, 255, 200), label.c_str());
        }
        ImGui::SetCursorScreenPos(origin);
        ImGui::InvisibleButton("preview-picture", area, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
        const ImGuiIO& io = ImGui::GetIO();
        if (ImGui::IsItemHovered() && io.MouseWheel != 0.0f && io.KeyCtrl) {
            // The wheel zooms in on whatever is under the pointer.
            const float px = shown0.x + (io.MousePos.x - min.x) / (size.x * previewZoom_);
            const float py = shown0.y + (io.MousePos.y - min.y) / (size.y * previewZoom_);
            const float before = previewZoom_;
            previewZoom_ = std::clamp(previewZoom_ * std::pow(1.2f, io.MouseWheel), 1.0f, 8.0f);
            if (px >= 0.0f && px <= 1.0f && py >= 0.0f && py <= 1.0f && previewZoom_ != before) {
                const float fx = (io.MousePos.x - min.x) / size.x, fy = (io.MousePos.y - min.y) / size.y;
                previewCenter_.x = px - (fx - 0.5f) / previewZoom_;
                previewCenter_.y = py - (fy - 0.5f) / previewZoom_;
            }
        }
        if (ImGui::IsItemActive() && previewZoom_ > 1.0f) {
            // Dragging moves the picture under the pointer.
            previewCenter_.x -= io.MouseDelta.x / (size.x * previewZoom_);
            previewCenter_.y -= io.MouseDelta.y / (size.y * previewZoom_);
        }
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) previewZoom_ = 1.0f;
        // A text in the picture is changed by clicking it.
        if (ImGui::IsItemHovered() && renderer_ && error.empty()) {
            const float px = shown0.x + (io.MousePos.x - min.x) / (size.x * previewZoom_), py = shown0.y + (io.MousePos.y - min.y) / (size.y * previewZoom_);
            std::string under;
            for (const CutRenderer::ShownText& shown : renderer_->shownTexts()) {
                if (px >= shown.left && px <= shown.right && py >= shown.top && py <= shown.bottom) under = shown.id;  // the last drawn is on top
            }
            const auto& overlays = session_.cut().overlays;
            if (std::any_of(overlays.begin(), overlays.end(), [&](const Overlay& o) { return o.id == under && o.kind == OverlayKind::Text; })) {
                ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                ImGui::SetTooltip("Click to change this text");
                // (A drag moves a zoomed picture instead.)
                if (ImGui::IsMouseReleased(ImGuiMouseButton_Left) && ImGui::GetIO().MouseDragMaxDistanceSqr[0] < 16.0f) openText(under);
            }
        }

    }

    // Transport
    const Rate rate = session_.project().frameRate;
    if (ImGui::Button(playing_ ? "Pause" : "Play", ImVec2(ImGui::GetFontSize() * 4.5f, 0))) {
        if (playing_) {
            pause();
        } else {
            play();
        }
    }
    ImGui::SameLine();
    ImGui::Text("%s / %s", timecode(frame_, rate).c_str(), timecode(totalFrames_, rate).c_str());
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-FLT_MIN);
    int frame = static_cast<int>(frame_);
    if (ImGui::SliderInt("##position", &frame, 0, static_cast<int>(std::max<std::int64_t>(totalFrames_ - 1, 0)), "frame %d")) {
        seek(frame);
    }
    if (!audioProblem_.empty() && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", audioProblem_.c_str());
    ImGui::End();
}

// --- timeline --------------------------------------------------------------------

void Editor::showCut(std::size_t index) {
    // The edit being made is the shown cut's: it stays shown until that is done.
    if (index == session_.cutIndex() || autoEdit_.running) return;
    pause();
    session_.selectCut(index);
    clearSelection();
    frame_ = 0;
}

void Editor::cutPicker() {
    const Project& project = session_.project();
    const std::size_t shown = session_.cutIndex();
    const auto kindName = [](int kind) { return kind == 0 ? "teaser" : kind == 2 ? "loop" : "trailer"; };
    // Makes a new cut and, when there is footage, its edit at once.
    const auto newCut = [&](int kind, bool copy) {
        std::size_t same = 1;
        for (const Cut& c : project.cuts) same += project.timingOf(c).kind == kind ? 1 : 0;
        std::string name = kind == 0 ? "Teaser" : kind == 2 ? "Loop" : "Trailer";
        if (copy) name = session_.cut().name + " copy";
        else if (same > 1) name += " " + std::to_string(same);
        pause();
        if (session_.addCut(name, copy, copy ? -1 : kind, copy ? -1.0 : 0.0).empty()) {
            status(std::format("A project can hold {} cuts at most.", kMaxCuts), true);
            return;
        }
        clearSelection();
        frame_ = 0;
        if (!copy && !session_.project().sources.empty()) autoEditWanted_ = true;
        status(copy ? "Copied the cut. Changes to it leave the other alone." : std::format("Added a {}. Its edit is made from the same footage.", kindName(kind)));
    };
    bool openRename = false;
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9.0f);
    // The edit being made is this cut's: another cannot be shown until it is done.
    const bool making = autoEdit_.running;
    // (Begun and ended in the same window: an open list is a window of its
    // own, so the end comes after the list when it is open. An edit that
    // starts while the list is open greys its entries too.)
    ImGui::BeginDisabled(making);
    const bool listOpen = ImGui::BeginCombo("##cut", session_.cut().name.c_str(), ImGuiComboFlags_HeightLargest);
    if (!listOpen) {
        ImGui::EndDisabled();
        if (making && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("This cut's edit is being made. Other cuts can be shown when it is done.");
    }
    if (listOpen) {
        for (std::size_t i = 0; i < project.cuts.size(); ++i) {
            const Cut& c = project.cuts[i];
            const CutTiming timing = project.timingOf(c);
            const std::string label = std::format("{}   ({}, {})##cut{}", c.name, kindName(timing.kind), timecode(c.totalFrames(), project.frameRate), i);
            if (ImGui::Selectable(label.c_str(), i == shown)) showCut(i);
        }
        ImGui::Separator();
        if (ImGui::Selectable("New trailer")) newCut(1, false);
        if (ImGui::Selectable("New teaser")) newCut(0, false);
        if (ImGui::Selectable("New loop")) newCut(2, false);
        if (ImGui::Selectable("Copy this cut")) newCut(-1, true);
        ImGui::Separator();
        if (ImGui::Selectable("Rename this cut...")) cutNameEdit_ = session_.cut().name, openRename = true;
        ImGui::BeginDisabled(project.cuts.size() <= 1);
        if (ImGui::Selectable("Remove this cut")) {
            pause();
            const std::string gone = session_.cut().name;
            if (session_.removeCut(shown)) {
                clearSelection();
                frame_ = 0;
                status("Removed " + gone + " (Ctrl+Z brings it back)");
            }
        }
        ImGui::EndDisabled();
        ImGui::EndCombo();
        ImGui::EndDisabled();  // of `making`, begun before the list
    } else if (!making && ImGui::IsItemHovered()) {
        ImGui::SetTooltip("The cut shown. A project can hold several (a trailer, a teaser, a loop)\nmade from the same footage, each with its own music start and length.");
    }
    if (openRename) ImGui::OpenPopup("rename-cut");
    if (ImGui::BeginPopup("rename-cut")) {
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12.0f);
        const bool done = ImGui::InputText("##name", &cutNameEdit_, ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::SameLine();
        if ((ImGui::Button("OK") || done) && !cutNameEdit_.empty()) {
            session_.renameCut(session_.cutIndex(), cutNameEdit_);
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

void Editor::timelinePanel() {
    ImGui::Begin("Timeline", nullptr, ImGuiWindowFlags_NoScrollWithMouse);
    const Cut& cut = session_.cut();
    const Rate rate = session_.project().frameRate;

    if (ImGui::Button("Add footage...")) showDialog(DialogKind::AddFootage);
    ImGui::SameLine();
    if (ImGui::Button("Add text")) {
        const std::int64_t length = rate.indexAt(Time::fromSeconds(2));
        const std::int64_t start = std::clamp<std::int64_t>(frame_, 0, std::max<std::int64_t>(cut.bodyFrames() - 1, 0));
        selectedOverlay_ = session_.addTextOverlay("YOUR TEXT HERE", start, length);
        selectedClip_.clear();
        selectedEndCard_ = false;
    }
    ImGui::SameLine();
    if (ImGui::Button("Add picture...")) {
        pickFiles(PickKind::Picture, false, [this](const std::vector<fs::path>& files) {
            const Cut& current = session_.cut();
            const std::int64_t length = session_.project().frameRate.indexAt(Time::fromSeconds(2));
            const std::int64_t start = std::clamp<std::int64_t>(frame_, 0, std::max<std::int64_t>(current.bodyFrames() - 1, 0));
            selectedOverlay_ = session_.addPictureOverlay(files.front(), start, length);
            selectedClip_.clear();
            selectedEndCard_ = false;
        });
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Put any picture file on screen at the playhead:\na badge, a rating, an award, a sticker.");
    ImGui::SameLine();
    if (ImGui::Button("Add sound...")) {
        pickFiles(PickKind::Audio, true, [this](const std::vector<fs::path>& files) {
            std::int64_t start = std::max<std::int64_t>(frame_, 0);
            for (const fs::path& file : files) {
                const std::int64_t length = soundFileFrames(file);
                if (length < 1) {
                    status("Cannot read sound from " + fileLabel(file), true);
                    continue;
                }
                const std::string id = session_.addAudioClip(file, start, length);
                if (id.empty()) {
                    status("No more sounds can be added to this edit", true);
                    break;
                }
                clearSelection();
                selectedSound_ = id;
                start += length;  // several files follow one another
            }
        });
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Put any sound file on the timeline at the playhead:\na voice-over, a stinger, a one-off effect.");
    ImGui::SameLine();
    if (ImGui::Button("Add effect")) ImGui::OpenPopup("add-effect");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Put a whoosh, an impact or a riser at the playhead.");
    if (ImGui::BeginPopup("add-effect")) {
        const std::pair<SfxKind, const char*> kinds[] = {{SfxKind::Whoosh, "Whoosh, centered on the playhead"},
                                                         {SfxKind::Impact, "Impact, starting at the playhead"},
                                                         {SfxKind::Riser, "Riser, building up to the playhead"}};
        for (const auto& [kind, label] : kinds) {
            if (!ImGui::MenuItem(label)) continue;
            const std::string id = session_.addSoundEffect(kind, std::max<std::int64_t>(frame_, 0));
            if (id.empty()) continue;
            selectedEffect_ = id;
            selectedClip_.clear();
            selectedOverlay_.clear();
            selectedSound_.clear();
            selectedEndCard_ = false;
        }
        ImGui::EndPopup();
    }
    // In a narrow window the row goes on below instead of out of sight.
    const auto onThisRowIfRoom = [](float needed) {
        ImGui::SameLine();
        if (ImGui::GetContentRegionAvail().x < needed) ImGui::NewLine();
    };
    const float toolEm = ImGui::GetFontSize();
    onThisRowIfRoom(toolEm * 9.5f);
    ImGui::BeginDisabled(selectedClip_.empty());
    const auto clipIndex = [&]() -> int {
        for (std::size_t i = 0; i < cut.clips.size(); ++i) {
            if (cut.clips[i].id == selectedClip_) return static_cast<int>(i);
        }
        return -1;
    };
    if (ImGui::Button("< Earlier")) {
        if (const int i = clipIndex(); i > 0) session_.moveClip(selectedClip_, static_cast<std::size_t>(i - 1));
    }
    ImGui::SameLine();
    if (ImGui::Button("Later >")) {
        if (const int i = clipIndex(); i >= 0 && i + 1 < static_cast<int>(cut.clips.size())) {
            session_.moveClip(selectedClip_, static_cast<std::size_t>(i + 1));
        }
    }
    ImGui::EndDisabled();
    onThisRowIfRoom(toolEm * 4.5f);
    ImGui::BeginDisabled(selectedClip_.empty() && selectedOverlay_.empty());
    if (ImGui::Button("Remove")) {
        if (!selectedClip_.empty()) session_.removeClip(selectedClip_);
        if (!selectedOverlay_.empty()) session_.removeOverlay(selectedOverlay_);
        selectedClip_.clear();
        selectedOverlay_.clear();
    }
    ImGui::EndDisabled();
    onThisRowIfRoom(toolEm * 9.0f);
    ImGui::TextDisabled("%d clips, %s", static_cast<int>(cut.clips.size()), timecode(cut.totalFrames(), rate).c_str());
    onThisRowIfRoom(toolEm * 10.5f);
    cutPicker();

    // The strip: a ruler, a row of overlays, a row of clips and the end card.
    const std::int64_t total = std::max<std::int64_t>(cut.totalFrames(), 1);
    const float em = ImGui::GetFontSize();
    timelineView_.clamp(total);
    {
        // Zoom controls, at the right end of the row of buttons; on a row of
        // their own when the window is too narrow (or the text too large) for that.
        const ImGuiStyle& style = ImGui::GetStyle();
        const float buttons = ImGui::CalcTextSize(" - ").x + ImGui::CalcTextSize(" + ").x + ImGui::CalcTextSize("Show all").x +
                              style.FramePadding.x * 6.0f + style.ItemSpacing.x * 2.0f;
        const float rightEdge = ImGui::GetWindowWidth() - style.WindowPadding.x - buttons;
        ImGui::SameLine();
        const float after = ImGui::GetCursorPosX();
        if (after <= rightEdge) {
            ImGui::SameLine(rightEdge);
        } else {
            ImGui::NewLine();
            ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), rightEdge));
        }
        const double center = timelineView_.fractionOf(static_cast<double>(frame_), total);
        const double pivot = center >= 0.0 && center <= 1.0 ? center : 0.5;
        ImGui::BeginDisabled(timelineView_.zoom <= 1.0);
        if (ImGui::Button(" - ##zoomout")) timelineView_.zoomAround(pivot, 1.0 / 1.5, total);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Zoom out (the - key)");
        ImGui::SameLine();
        if (ImGui::Button(" + ##zoomin")) timelineView_.zoomAround(pivot, 1.5, total);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Zoom in (the + key).\nOr hold Alt or Ctrl and turn the mouse wheel over the timeline.");
        ImGui::SameLine();
        ImGui::BeginDisabled(timelineView_.zoom <= 1.0);
        if (ImGui::Button("Show all")) timelineView_.fit();
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Fit the whole edit in view (the \\ key)");
    }
    // Keep the playhead in view while it moves by itself or by the keyboard.
    if (frame_ != timelineFollowedFrame_ && !timelineDragging_) timelineView_.reveal(static_cast<double>(frame_), total);
    timelineFollowedFrame_ = frame_;
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float width = std::max(ImGui::GetContentRegionAvail().x, 50.0f);
    // Overlays that overlap in time are stacked in lanes.
    std::vector<int> lanes(cut.overlays.size(), 0);
    std::vector<std::int64_t> laneEnds;
    std::vector<std::size_t> byStart(cut.overlays.size());
    std::iota(byStart.begin(), byStart.end(), std::size_t{0});
    std::stable_sort(byStart.begin(), byStart.end(), [&](std::size_t a, std::size_t b) { return cut.overlays[a].timelineFrame < cut.overlays[b].timelineFrame; });
    for (const std::size_t i : byStart) {
        std::size_t lane = 0;
        while (lane < laneEnds.size() && laneEnds[lane] > cut.overlays[i].timelineFrame) ++lane;
        if (lane == laneEnds.size()) laneEnds.push_back(0);
        laneEnds[lane] = cut.overlays[i].endFrame();
        lanes[i] = static_cast<int>(lane);
    }
    const float laneHeight = em * 1.4f;
    const float rulerHeight = em * 1.2f, overlayHeight = laneHeight * static_cast<float>(std::max<std::size_t>(laneEnds.size(), 1)),
                gap = em * 0.25f;
    float clipHeight = em * 3.0f;
    // The user's own sounds get lanes under the shots, stacked where they overlap.
    std::vector<int> soundLanes(cut.audioClips.size(), 0);
    std::vector<std::int64_t> soundLaneEnds;
    for (std::size_t i = 0; i < cut.audioClips.size(); ++i) {
        std::size_t lane = 0;
        while (lane < soundLaneEnds.size() && soundLaneEnds[lane] > cut.audioClips[i].timelineFrame) ++lane;
        if (lane == soundLaneEnds.size()) soundLaneEnds.push_back(0);
        soundLaneEnds[lane] = cut.audioClips[i].endFrame();
        soundLanes[i] = static_cast<int>(lane);
    }
    const float soundHeight = laneHeight * static_cast<float>(soundLaneEnds.size());
    // The music gets a row of its own under the shots: its waveform and beats.
    const Project& shownProject = session_.project();
    const bool hasMusic = !shownProject.music.empty();
    float musicHeight = hasMusic ? em * 1.8f : 0.0f;
    const auto stripHeight = [&] {
        return rulerHeight + overlayHeight + clipHeight + gap * 2 + (hasMusic ? musicHeight + gap : 0.0f) + (soundLaneEnds.empty() ? 0.0f : soundHeight + gap);
    };
    // A short panel squeezes the shots and the music rather than hide the rows under them.
    if (const float spare = ImGui::GetContentRegionAvail().y - stripHeight(); spare < 0.0f) {
        const float fromClips = std::min(-spare, clipHeight - em * 1.9f);
        clipHeight -= std::max(0.0f, fromClips);
        if (hasMusic) musicHeight -= std::clamp(-spare - std::max(0.0f, fromClips), 0.0f, musicHeight - em * 1.1f);
    }
    const float height = stripHeight();
    const auto xOf = [&](std::int64_t frame) {
        return origin.x + width * static_cast<float>(timelineView_.fractionOf(static_cast<double>(frame), total));
    };
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImU32 accent = ImGui::GetColorU32(ImGuiCol_ButtonActive);
    draw->AddRectFilled(origin, ImVec2(origin.x + width, origin.y + height), IM_COL32(18, 19, 22, 255), 4.0f);
    // Everything on the strip is cut off at its edges when zoomed in.
    draw->PushClipRect(origin, ImVec2(origin.x + width, origin.y + height), true);

    // Ruler: labeled ticks as close together as the labels allow, with
    // smaller ticks between them. Zoomed in, the steps go below a second.
    {
        const double fps = rate.perSecond();
        const double visibleSeconds = timelineView_.visibleFrames(total) / fps;
        const double wanted = visibleSeconds * static_cast<double>(em) * 4.0 / static_cast<double>(width);
        double step = 60.0;
        for (const double each : {0.1, 0.25, 0.5, 1.0, 2.0, 5.0, 10.0, 15.0, 30.0}) {
            if (each >= wanted) {
                step = each;
                break;
            }
        }
        const double minor = step / (step == 0.25 || step == 2.0 ? 2.0 : 5.0);
        const double firstSecond = timelineView_.scroll / fps;
        const auto firstTick = static_cast<std::int64_t>(std::floor(firstSecond / minor));
        const auto lastTick = static_cast<std::int64_t>(std::ceil((firstSecond + visibleSeconds) / minor));
        const auto perLabel = static_cast<std::int64_t>(std::llround(step / minor));
        for (std::int64_t tick = firstTick; tick <= lastTick; ++tick) {
            const double second = static_cast<double>(tick) * minor;
            const float x = origin.x + width * static_cast<float>(timelineView_.fractionOf(second * fps, total));
            const bool labeled = tick % perLabel == 0;
            draw->AddLine(ImVec2(x, origin.y), ImVec2(x, origin.y + (labeled ? rulerHeight : rulerHeight * 0.4f)), IM_COL32(255, 255, 255, 50));
            if (labeled) {
                const std::string label = step < 1.0 ? std::format("{:.2f}s", second) : std::format("{}s", static_cast<std::int64_t>(std::llround(second)));
                draw->AddText(ImVec2(x + 3, origin.y), IM_COL32(255, 255, 255, 110), label.c_str());
            }
        }
    }

    const float overlayTop = origin.y + rulerHeight + gap, clipTop = overlayTop + overlayHeight + gap;
    std::string clickedClip, clickedOverlay, clickedSound, clickedEffect;
    bool clickedEndCard = false;
    TimelineDrag pressedMode = TimelineDrag::Seek;
    std::int64_t pressedStart = 0, pressedLength = 0;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    ImGui::InvisibleButton("timeline", ImVec2(width, height));
    const bool hovered = ImGui::IsItemHovered(), active = ImGui::IsItemActive();
    const bool clicked = ImGui::IsItemClicked();

    for (std::size_t i = 0; i < cut.overlays.size(); ++i) {
        const Overlay& overlay = cut.overlays[i];
        const float laneTop = overlayTop + laneHeight * static_cast<float>(lanes[i]);
        const ImVec2 a(xOf(overlay.timelineFrame), laneTop), b(std::max(xOf(overlay.endFrame()), a.x + 4), laneTop + laneHeight - 2.0f);
        const bool selected = overlay.id == selectedOverlay_;
        draw->AddRectFilled(a, b, selected ? accent : IM_COL32(90, 110, 160, 255), 3.0f);
        draw->PushClipRect(a, b, true);
        const std::string label = overlayLabel(overlay);
        draw->AddText(ImVec2(a.x + 4, a.y + (laneHeight - 2.0f - em) * 0.5f), IM_COL32(255, 255, 255, 230), label.c_str(), label.c_str() + std::min(label.find('\n'), label.size()));
        draw->PopClipRect();
        if (mouse.x >= a.x && mouse.x < b.x && mouse.y >= a.y && mouse.y < b.y) {
            // The ends of a text change its length; the middle moves it.
            const float grip = std::min(em * 0.45f, (b.x - a.x) / 3.0f);
            const TimelineDrag mode = overlay.kind == OverlayKind::StudioCard ? TimelineDrag::Seek
                                      : mouse.x >= b.x - grip ? TimelineDrag::OverlayEnd
                                      : mouse.x < a.x + grip ? TimelineDrag::OverlayStart : TimelineDrag::OverlayMove;
            if (hovered && !active && mode != TimelineDrag::Seek) {
                ImGui::SetMouseCursor(mode == TimelineDrag::OverlayMove ? ImGuiMouseCursor_Hand : ImGuiMouseCursor_ResizeEW);
            }
            if (clicked) {
                clickedOverlay = overlay.id;
                pressedMode = mode;
                pressedStart = overlay.timelineFrame;
                pressedLength = overlay.durationFrames;
            }
        }
    }
    for (std::size_t i = 0; i < cut.clips.size(); ++i) {
        const Clip& clip = cut.clips[i];
        const ImVec2 a(xOf(clip.timelineFrame) + 1, clipTop), b(std::max(xOf(clip.endFrame()) - 1, a.x + 3), clipTop + clipHeight);
        const bool selected = clip.id == selectedClip_;
        const bool gone = sourceMissing(clip.source);
        draw->AddRectFilled(a, b, gone ? IM_COL32(110, 32, 36, 255) : i % 2 == 0 ? IM_COL32(58, 62, 74, 255) : IM_COL32(68, 72, 86, 255), 3.0f);
        // A shot kept by hand has an amber top edge, whatever its width.
        if (clip.locked) draw->AddRectFilled(a, ImVec2(b.x, a.y + 3.0f), IM_COL32(240, 170, 40, 255), 3.0f);
        if (selected) draw->AddRect(a, b, accent, 3.0f, 0, 2.0f);
        draw->PushClipRect(a, b, true);
        const ProjectSource* source = session_.project().findSource(clip.source);
        const std::string name = (source ? fileLabel(source->file) : clip.source) + (gone ? " (missing)" : "");
        const float labelX = std::max(a.x, origin.x) + 5;
        draw->AddText(ImVec2(labelX, a.y + 3), IM_COL32(255, 255, 255, 230), name.c_str());
        const std::string detail = std::format("{:.2f}s{}{}", static_cast<double>(clip.durationFrames) / rate.perSecond(),
                                               clip.ramp.enabled ? "  slow-mo" : clip.impact.enabled ? "  impact" : clip.speed != 1.0 ? "  speed" : "", clip.locked ? "  locked" : "");
        // A squeezed row has room for the name only; the rest is in the tooltip and the inspector.
        if (clipHeight >= em * 2.3f) draw->AddText(ImVec2(labelX, a.y + 3 + em * 1.2f), IM_COL32(255, 255, 255, 130), detail.c_str());
        draw->PopClipRect();
        // (Not when the press already took the end of the shot before: its handle reaches a little over the cut.)
        if (clicked && pressedMode != TimelineDrag::ClipEnd && mouse.x >= a.x && mouse.x < b.x && mouse.y >= a.y && mouse.y < b.y) clickedClip = clip.id;
        // The end of a shot can be dragged to make it longer or shorter.
        if (mouse.y >= a.y && mouse.y < b.y && std::fabs(mouse.x - b.x) <= std::min(em * 0.35f, (b.x - a.x) / 3.0f)) {
            if (hovered && !active) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            if (clicked) {
                clickedClip = clip.id;
                pressedMode = TimelineDrag::ClipEnd;
                pressedStart = clip.timelineFrame;
                pressedLength = clip.durationFrames;
            }
        }
        // A shot too narrow to read tells what it is when pointed at.
        if (hovered && !active && (b.x - a.x < em * 9.0f || clipHeight < em * 2.3f) && mouse.x >= a.x && mouse.x < b.x && mouse.y >= a.y && mouse.y < b.y) {
            ImGui::SetTooltip("Shot %d: %s\n%s, from %.1f s in the footage%s", static_cast<int>(i + 1), name.c_str(), detail.c_str(),
                              clip.sourceIn.seconds(), clip.transition.type != TransitionType::Cut ? std::format("\nArrives with: {}", transitionLabel(clip.transition.type)).c_str() : "");
        }
        if (clip.transition.type != TransitionType::Cut) {
            // A small diamond on the cut marks a transition.
            const float x = xOf(clip.timelineFrame), y = clipTop + clipHeight - 6.0f;
            draw->AddQuadFilled(ImVec2(x, y - 5), ImVec2(x + 5, y), ImVec2(x, y + 5), ImVec2(x - 5, y), IM_COL32(255, 200, 80, 255));
        }
    }
    for (const SoundEffect& effect : cut.soundEffects) {
        // Sound effects: a tick under the ruler, colored by kind.
        const float x = xOf(effect.timelineFrame);
        const ImU32 color = effect.kind == SfxKind::Impact ? IM_COL32(255, 110, 90, 255)
                             : effect.kind == SfxKind::Riser ? IM_COL32(150, 220, 120, 255) : IM_COL32(120, 190, 255, 255);
        const bool selected = effect.id == selectedEffect_;
        const float half = selected ? 2.5f : 1.5f, top = origin.y + rulerHeight - (selected ? 9.0f : 5.0f), bottom = origin.y + rulerHeight + 2.0f;
        if (selected) draw->AddRectFilled(ImVec2(x - half - 1.5f, top - 1.5f), ImVec2(x + half + 1.5f, bottom + 1.5f), IM_COL32(255, 255, 255, 255));
        draw->AddRectFilled(ImVec2(x - half, top), ImVec2(x + half, bottom), color);
        // A generous target: the tick itself is only three pixels wide.
        const float reach = em * 0.3f;
        if (mouse.x >= x - reach && mouse.x <= x + reach && mouse.y >= origin.y + rulerHeight - 10.0f && mouse.y <= bottom + 3.0f) {
            if (hovered && !active) {
                ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                ImGui::SetTooltip("%s%s\nDrag to move it, click for its settings.", sfxKindLabel(effect.kind), effect.locked ? " (kept when re-rolling)" : "");
            }
            if (clicked) {
                clickedEffect = effect.id;
                pressedMode = TimelineDrag::EffectMove;
                pressedStart = effect.timelineFrame;
            }
        }
    }
    for (std::size_t i = 0; i < cut.audioClips.size(); ++i) {
        const AudioClip& sound = cut.audioClips[i];
        const float laneTop = clipTop + clipHeight + gap + (hasMusic ? musicHeight + gap : 0.0f) + laneHeight * static_cast<float>(soundLanes[i]);
        const ImVec2 a(xOf(sound.timelineFrame), laneTop), b(std::max(xOf(sound.endFrame()), a.x + 4), laneTop + laneHeight - 2.0f);
        const bool selected = sound.id == selectedSound_;
        draw->AddRectFilled(a, b, selected ? accent : IM_COL32(70, 130, 95, 255), 3.0f);
        draw->PushClipRect(a, b, true);
        if (const editor::SoundPicture* picture = soundPictures_.get(sound.file, {})) {
            // Its own waveform, from where in the file it starts.
            const float mid = (a.y + b.y) * 0.5f, half = (b.y - a.y) * 0.45f;
            const float level = std::min(1.0f, std::pow(10.0f, static_cast<float>(sound.gainDb) / 20.0f));
            const double framesPerPixel = timelineView_.visibleFrames(total) / static_cast<double>(width);
            for (float x = std::max(a.x, origin.x); x < std::min(b.x, origin.x + width); x += 1.0f) {
                const double frame = timelineView_.frameAt(static_cast<double>(x - origin.x) / static_cast<double>(width), total);
                const double at = sound.sourceIn.seconds() + (frame - static_cast<double>(sound.timelineFrame)) / rate.perSecond();
                const float peak = picture->peakBetween(at, at + framesPerPixel / rate.perSecond()) * level;
                if (peak > 0.004f) draw->AddLine(ImVec2(x, mid - peak * half), ImVec2(x, mid + peak * half + 1.0f), IM_COL32(170, 230, 190, 150));
            }
        }
        const std::string label = fileLabel(sound.file);
        draw->AddText(ImVec2(std::max(a.x, origin.x) + 4, a.y + (laneHeight - 2.0f - em) * 0.5f), IM_COL32(255, 255, 255, 230), label.c_str());
        draw->PopClipRect();
        if (mouse.x >= a.x && mouse.x < b.x && mouse.y >= a.y && mouse.y < b.y) {
            const float grip = std::min(em * 0.45f, (b.x - a.x) / 3.0f);
            const TimelineDrag mode = mouse.x >= b.x - grip ? TimelineDrag::SoundEnd : TimelineDrag::SoundMove;
            if (hovered && !active) ImGui::SetMouseCursor(mode == TimelineDrag::SoundMove ? ImGuiMouseCursor_Hand : ImGuiMouseCursor_ResizeEW);
            if (clicked) {
                clickedSound = sound.id;
                pressedMode = mode;
                pressedStart = sound.timelineFrame;
                pressedLength = sound.durationFrames;
            }
        }
    }
    if (hasMusic) {
        // The music as it plays in this cut: each song's waveform from where
        // the cut starts it (songs joined by the automatic editor follow one
        // another), with its beats; bar lines are the taller ones.
        const float top = clipTop + clipHeight + gap, bottom = top + musicHeight;
        const ImVec2 rowA(std::max(origin.x, xOf(0)), top), rowB(std::min(origin.x + width, xOf(total)), bottom);
        draw->AddRectFilled(rowA, rowB, IM_COL32(30, 28, 40, 255), 3.0f);
        editor::SoundPictureOptions musicOptions;
        musicOptions.beats = true;
        musicOptions.forcedBpm = shownProject.edit.bpm;
        musicOptions.downbeatShift = shownProject.edit.barShift;
        const auto songFile = [&](std::size_t track) {
            return track == 0 ? shownProject.music : track - 1 < shownProject.moreMusic.size() ? shownProject.moreMusic[track - 1] : fs::path{};
        };
        const double fps = rate.perSecond();
        const double musicIn = shownProject.musicIn.seconds();
        const float mid = (top + bottom) * 0.5f, half = musicHeight * 0.42f;
        const float level = shownProject.muted.music ? 0.35f : std::min(1.0f, std::pow(10.0f, static_cast<float>(shownProject.musicGainDb) / 20.0f));
        const ImU32 waveColor = shownProject.muted.music ? IM_COL32(150, 150, 160, 120) : IM_COL32(185, 140, 255, 200);
        const double framesPerPixel = timelineView_.visibleFrames(total) / static_cast<double>(width);
        bool waiting = false;
        for (float x = rowA.x; x < rowB.x; x += 1.0f) {
            const double frame = timelineView_.frameAt(static_cast<double>(x - origin.x) / static_cast<double>(width), total);
            const editor::SongMoment moment = editor::songAt(shownProject.musicPlan, Time::fromSecondsRounded(musicIn + frame / fps));
            const editor::SoundPicture* picture = soundPictures_.get(songFile(moment.track), musicOptions);
            if (!picture) {
                waiting = true;
                continue;
            }
            const double at = moment.at.seconds();
            const float peak = picture->peakBetween(at, at + framesPerPixel / fps) * level;
            if (peak > 0.004f) draw->AddLine(ImVec2(x, mid - peak * half), ImVec2(x, mid + peak * half + 1.0f), waveColor);
        }
        // Beats, piece by piece (one piece: the whole song from the cut's start).
        std::vector<MusicPiece> pieces = shownProject.musicPlan;
        if (pieces.empty()) pieces.push_back({0, Time{}, Time{}, Time::fromSeconds(24 * 3600)});
        const double pixelsPerSecond = static_cast<double>(width) / (timelineView_.visibleFrames(total) / fps);
        for (std::size_t k = 0; k < pieces.size(); ++k) {
            const MusicPiece& piece = pieces[k];
            const editor::SoundPicture* picture = soundPictures_.get(songFile(piece.track), musicOptions);
            if (!picture) continue;
            const analysis::BeatGrid& grid = picture->beats;
            const bool everyBeat = grid.bpm > 0.0 && pixelsPerSecond * 60.0 / grid.bpm >= 6.0;
            const double pieceEnd = k + 1 < pieces.size() ? piece.end().seconds() : 1e12;
            // A strip along the bottom shows the parts of the music: where it
            // is quiet, where it builds, and where it drops (the brightest).
            if (grid.parts.size() == grid.beats.size()) {
                const auto partX = [&](std::size_t i) {
                    const double inSong = i < grid.beats.size() ? grid.beats[i].seconds() : picture->seconds;
                    const double joined = std::min(piece.at.seconds() + (std::max(inSong, piece.sourceIn.seconds()) - piece.sourceIn.seconds()), pieceEnd);
                    return std::clamp(xOf(static_cast<std::int64_t>(std::llround((joined - musicIn) * fps))), rowA.x, rowB.x);
                };
                for (std::size_t i = 0; i < grid.parts.size();) {
                    std::size_t end = i + 1;
                    while (end < grid.parts.size() && grid.parts[end] == grid.parts[i]) ++end;
                    const analysis::MusicPart part = grid.parts[i];
                    const float a = partX(i), b = partX(end);
                    if (part != analysis::MusicPart::Steady && b > a + 0.5f) {
                        const ImU32 color = part == analysis::MusicPart::Drop ? IM_COL32(255, 120, 40, 230)
                                            : part == analysis::MusicPart::Build ? IM_COL32(255, 210, 90, 170) : IM_COL32(90, 120, 200, 150);
                        draw->AddRectFilled(ImVec2(a, bottom - 3.0f), ImVec2(b, bottom), color);
                        // The label marks where a drop starts; not one already under way at the row's left, where the file's name is.
                        if (part == analysis::MusicPart::Drop && b - a > em * 3.0f && a > rowA.x + em * 10.0f) {
                            draw->AddText(ImVec2(a + 3.0f, bottom - 3.0f - ImGui::GetFontSize()), IM_COL32(255, 150, 80, 255), "drop");
                        }
                    }
                    i = end;
                }
            }
            for (std::size_t i = 0; i < grid.beats.size(); ++i) {
                const bool bar = grid.isDownbeat(i);
                if (!bar && !everyBeat) continue;
                const double inSong = grid.beats[i].seconds();
                const double joined = piece.at.seconds() + (inSong - piece.sourceIn.seconds());
                if (inSong < piece.sourceIn.seconds() || joined >= pieceEnd) continue;
                const double frame = (joined - musicIn) * fps;
                if (frame < 0.0 || frame > static_cast<double>(total)) continue;
                const float x = xOf(static_cast<std::int64_t>(std::llround(frame)));
                if (x < origin.x || x > origin.x + width) continue;
                draw->AddLine(ImVec2(x, bar ? top : bottom - musicHeight * 0.3f), ImVec2(x, bottom), bar ? IM_COL32(255, 255, 255, 120) : IM_COL32(255, 255, 255, 45));
            }
        }
        const std::string label = fileLabel(songFile(editor::songAt(shownProject.musicPlan, shownProject.musicIn).track));
        draw->AddText(ImVec2(rowA.x + 4, top + 1), IM_COL32(255, 255, 255, 150), waiting ? (label + "  (reading...)").c_str() : label.c_str());
        if (hovered && !active && mouse.y >= top && mouse.y < bottom && mouse.x >= rowA.x && mouse.x < rowB.x) {
            const double frame = timelineView_.frameAt(static_cast<double>(mouse.x - origin.x) / static_cast<double>(width), total);
            const editor::SongMoment moment = editor::songAt(shownProject.musicPlan, Time::fromSecondsRounded(musicIn + frame / fps));
            const editor::SoundPicture* picture = soundPictures_.get(songFile(moment.track), musicOptions);
            const std::string tempo = picture && picture->beats.bpm > 0.0 ? std::format(", {:.1f} BPM", picture->beats.bpm) : "";
            ImGui::SetTooltip("%s at %s%s%s\nTaller lines are bar lines; cuts land on them.\nThe strip below: orange where the music drops, yellow where it builds, blue where it is quiet.",
                              fileLabel(songFile(moment.track)).c_str(), timecode(rate.indexAt(moment.at), rate).c_str(), tempo.c_str(),
                              shownProject.muted.music ? " (muted)" : "");
        }
    }
    if (cut.endCard.enabled) {
        const ImVec2 a(xOf(cut.bodyFrames()) + 1, clipTop), b(xOf(total) - 1, clipTop + clipHeight);
        draw->AddRectFilled(a, b, IM_COL32(40, 40, 46, 255), 3.0f);
        if (selectedEndCard_) draw->AddRect(a, b, accent, 3.0f, 0, 2.0f);
        draw->PushClipRect(a, b, true);
        draw->AddText(ImVec2(a.x + 5, a.y + 3), IM_COL32(255, 255, 255, 200), "End card");
        draw->PopClipRect();
        if (clicked && mouse.x >= a.x && mouse.x < b.x && mouse.y >= a.y && mouse.y < b.y) clickedEndCard = true;
    }
    if (clicked) {
        selectedClip_ = clickedClip;
        selectedOverlay_ = clickedOverlay;
        selectedSound_ = clickedSound;
        selectedEffect_ = clickedEffect;
        if (!clickedEffect.empty()) selectedClip_.clear(), selectedOverlay_.clear(), selectedSound_.clear();
        selectedEndCard_ = clickedEndCard && clickedClip.empty() && clickedOverlay.empty() && clickedEffect.empty();
    }
    if (clicked) {
        timelineDrag_ = pressedMode;
        timelineDragId_ = pressedMode == TimelineDrag::ClipEnd ? clickedClip
                          : pressedMode == TimelineDrag::SoundMove || pressedMode == TimelineDrag::SoundEnd ? clickedSound
                          : pressedMode == TimelineDrag::EffectMove ? clickedEffect : clickedOverlay;
        timelineDragStart_ = pressedStart;
        timelineDragLength_ = pressedLength;
        timelineDragMouseX_ = mouse.x;
        timelineDragFramesPerPixel_ = timelineView_.visibleFrames(total) / static_cast<double>(width);
    }
    if (!active) timelineDrag_ = TimelineDrag::Seek;
    if (active && timelineDrag_ != TimelineDrag::Seek && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f)) {
        // Dragging a text or the end of a shot. The distance is measured in
        // the scale the strip had when the drag began, so that a shot growing
        // (and the strip rescaling under the pointer) cannot feed on itself.
        ImGui::SetMouseCursor(timelineDrag_ == TimelineDrag::OverlayMove || timelineDrag_ == TimelineDrag::SoundMove || timelineDrag_ == TimelineDrag::EffectMove ? ImGuiMouseCursor_Hand : ImGuiMouseCursor_ResizeEW);
        auto delta = static_cast<std::int64_t>(std::llround(static_cast<double>(mouse.x - timelineDragMouseX_) * timelineDragFramesPerPixel_));
        const std::int64_t minimum = 2;
        if (timelineDrag_ == TimelineDrag::EffectMove) {
            for (const SoundEffect& effect : cut.soundEffects) {
                if (effect.id != timelineDragId_) continue;
                SoundEffect changed = effect;
                // Unless Shift is held, it sticks to a nearby cut or to the playhead.
                std::int64_t at = std::clamp<std::int64_t>(timelineDragStart_ + delta, 0, std::max<std::int64_t>(total - 1, 0));
                if (!ImGui::GetIO().KeyShift) {
                    const auto reach = static_cast<std::int64_t>(std::llround(em * 0.5 * timelineDragFramesPerPixel_));
                    std::int64_t best = at, bestDistance = reach + 1;
                    const auto consider = [&](std::int64_t candidate) {
                        const std::int64_t distance = candidate > at ? candidate - at : at - candidate;
                        if (distance < bestDistance) best = candidate, bestDistance = distance;
                    };
                    for (const Clip& clip : cut.clips) consider(clip.timelineFrame);
                    consider(cut.bodyFrames());
                    consider(frame_);
                    at = best;
                }
                changed.timelineFrame = at;
                if (changed != effect) session_.updateSoundEffect(changed, true);
                break;
            }
        } else if (timelineDrag_ == TimelineDrag::SoundMove || timelineDrag_ == TimelineDrag::SoundEnd) {
            for (const AudioClip& sound : cut.audioClips) {
                if (sound.id != timelineDragId_) continue;
                AudioClip changed = sound;
                if (timelineDrag_ == TimelineDrag::SoundMove) {
                    // Unless Shift is held, the start sticks to a nearby cut or to the playhead.
                    std::int64_t start = std::max<std::int64_t>(0, timelineDragStart_ + delta);
                    if (!ImGui::GetIO().KeyShift) {
                        const auto reach = static_cast<std::int64_t>(std::llround(em * 0.5 * timelineDragFramesPerPixel_));
                        std::int64_t best = start, bestDistance = reach + 1;
                        const auto consider = [&](std::int64_t candidate) {
                            const std::int64_t distance = candidate > start ? candidate - start : start - candidate;
                            if (distance < bestDistance) best = candidate, bestDistance = distance;
                        };
                        for (const Clip& clip : cut.clips) consider(clip.timelineFrame);
                        consider(cut.bodyFrames());
                        consider(frame_);
                        start = best;
                    }
                    changed.timelineFrame = std::min(start, std::max<std::int64_t>(total - 1, 0));
                } else {
                    // No longer than the file itself.
                    changed.durationFrames = std::clamp(timelineDragLength_ + delta, minimum, std::max(minimum, soundFileFrames(sound.file)));
                }
                if (changed != sound) session_.updateAudioClip(changed, true);
                break;
            }
        } else if (timelineDrag_ == TimelineDrag::ClipEnd) {
            for (const Clip& clip : cut.clips) {
                if (clip.id != timelineDragId_) continue;
                const std::int64_t length = std::max(minimum, timelineDragLength_ + delta);
                if (length != clip.durationFrames) session_.trimClip(clip.id, clip.sourceIn, length, true);
                break;
            }
        } else {
            for (const Overlay& overlay : cut.overlays) {
                if (overlay.id != timelineDragId_) continue;
                // Unless Shift is held, the moving edge sticks to a nearby cut or to the playhead.
                const auto snapped = [&](std::int64_t frame) {
                    if (ImGui::GetIO().KeyShift) return frame;
                    const auto reach = static_cast<std::int64_t>(std::llround(em * 0.5 * timelineDragFramesPerPixel_));
                    std::int64_t best = frame, bestDistance = reach + 1;
                    const auto consider = [&](std::int64_t candidate) {
                        const std::int64_t distance = candidate > frame ? candidate - frame : frame - candidate;
                        if (distance < bestDistance) best = candidate, bestDistance = distance;
                    };
                    for (const Clip& clip : cut.clips) consider(clip.timelineFrame);
                    consider(cut.bodyFrames());
                    consider(frame_);
                    return best;
                };
                Overlay changed = overlay;
                const std::int64_t last = std::max<std::int64_t>(total - 1, 0);
                if (timelineDrag_ == TimelineDrag::OverlayMove) {
                    changed.timelineFrame = std::clamp(snapped(timelineDragStart_ + delta), std::int64_t{0}, last);
                } else if (timelineDrag_ == TimelineDrag::OverlayEnd) {
                    const std::int64_t end = snapped(timelineDragStart_ + timelineDragLength_ + delta);
                    changed.durationFrames = std::max(minimum, std::min(end, total) - timelineDragStart_);
                } else {
                    const std::int64_t end = timelineDragStart_ + timelineDragLength_;
                    changed.timelineFrame = std::clamp(snapped(timelineDragStart_ + delta), std::int64_t{0}, end - minimum);
                    changed.durationFrames = end - changed.timelineFrame;
                }
                if (changed.timelineFrame != overlay.timelineFrame || changed.durationFrames != overlay.durationFrames) {
                    session_.updateOverlay(changed, true);
                }
                break;
            }
        }
    }
    // Clicking or dragging anywhere else on the strip moves the playhead.
    timelineDragging_ = active;
    if ((active && timelineDrag_ == TimelineDrag::Seek) || (hovered && clicked && pressedMode == TimelineDrag::Seek)) {
        const float t = std::clamp((mouse.x - origin.x) / width, 0.0f, 1.0f);
        seek(static_cast<std::int64_t>(timelineView_.frameAt(static_cast<double>(t), total)));
        // Dragging against an edge of a zoomed-in strip scrolls it along.
        if (active && timelineView_.zoom > 1.0) {
            const double step = timelineView_.visibleFrames(total) * 0.02;
            if (mouse.x < origin.x + em) timelineView_.pan(-step, total);
            if (mouse.x > origin.x + width - em) timelineView_.pan(step, total);
        }
    }
    if (hovered) {
        // Alt or Ctrl with the wheel zooms at the pointer; the wheel alone
        // (or a sideways wheel or touchpad swipe) scrolls a zoomed-in strip.
        const ImGuiIO& io = ImGui::GetIO();
        const double under = std::clamp(static_cast<double>((mouse.x - origin.x) / width), 0.0, 1.0);
        const float wheel = io.MouseWheel != 0.0f ? io.MouseWheel : -io.MouseWheelH;
        if ((io.KeyAlt || io.KeyCtrl) && wheel != 0.0f) {
            timelineView_.zoomAround(under, std::pow(1.25, static_cast<double>(wheel)), total);
        } else if (io.MouseWheel != 0.0f || io.MouseWheelH != 0.0f) {
            const double amount = io.MouseWheelH != 0.0f ? -static_cast<double>(io.MouseWheelH) : -static_cast<double>(io.MouseWheel);
            timelineView_.pan(amount * timelineView_.visibleFrames(total) * 0.12, total);
        }
        // Holding the middle or right mouse button drags the strip sideways.
        for (const ImGuiMouseButton button : {ImGuiMouseButton_Middle, ImGuiMouseButton_Right}) {
            if (ImGui::IsMouseDragging(button, 0.0f)) {
                timelineView_.pan(-static_cast<double>(io.MouseDelta.x / width) * timelineView_.visibleFrames(total), total);
            }
        }
    }
    const float playhead = xOf(frame_);
    draw->AddLine(ImVec2(playhead, origin.y), ImVec2(playhead, origin.y + height), IM_COL32(255, 255, 255, 230), 2.0f);
    draw->AddTriangleFilled(ImVec2(playhead - 5, origin.y), ImVec2(playhead + 5, origin.y), ImVec2(playhead, origin.y + 7), IM_COL32(255, 255, 255, 230));
    draw->PopClipRect();

    if (timelineView_.zoom > 1.0) {
        // A map of the whole edit under the strip: the bright part is what
        // is in view. Click or drag it to move along.
        const ImVec2 barOrigin = ImGui::GetCursorScreenPos();
        const float barHeight = std::round(em * 0.55f);
        ImGui::InvisibleButton("timeline-map", ImVec2(width, barHeight));
        const auto totalFrames = static_cast<double>(total);
        const double visible = timelineView_.visibleFrames(total);
        if (ImGui::IsItemActive()) {
            const double at = static_cast<double>((mouse.x - barOrigin.x) / width) * totalFrames;
            timelineView_.scroll = at - visible / 2.0;
            timelineView_.clamp(total);
        }
        draw->AddRectFilled(barOrigin, ImVec2(barOrigin.x + width, barOrigin.y + barHeight), IM_COL32(18, 19, 22, 255), barHeight / 2.0f);
        const float left = barOrigin.x + width * static_cast<float>(timelineView_.scroll / totalFrames);
        const float right = barOrigin.x + width * static_cast<float>((timelineView_.scroll + visible) / totalFrames);
        draw->AddRectFilled(ImVec2(left, barOrigin.y), ImVec2(std::max(right, left + em), barOrigin.y + barHeight),
                            ImGui::GetColorU32(ImGui::IsItemActive() || ImGui::IsItemHovered() ? ImGuiCol_ButtonHovered : ImGuiCol_Button), barHeight / 2.0f);
        const float mark = barOrigin.x + width * static_cast<float>(static_cast<double>(frame_) / totalFrames);
        draw->AddLine(ImVec2(mark, barOrigin.y), ImVec2(mark, barOrigin.y + barHeight), IM_COL32(255, 255, 255, 230), 2.0f);
    }
    ImGui::End();
}

// --- inspector -------------------------------------------------------------------

void Editor::clipInspector(const Clip& clip) {
    const Rate rate = session_.project().frameRate;
    const double fps = rate.perSecond();
    const ProjectSource* source = session_.project().findSource(clip.source);
    const media::MediaInfo* info = sourceInfo(clip.source);
    ImGui::SeparatorText("Clip");
    if (source) ImGui::TextWrapped("%s", fileLabel(source->file).c_str());
    {
        bool kept = clip.locked;
        if (ImGui::Checkbox("Keep this shot when the edit is made again", &kept)) session_.setClipLocked(clip.id, kept);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Ticked by itself when you change a shot. While any shot is kept, settings do not\nremake the edit by themselves: press Generate again. Untick to hand the shot back:\nit is replaced the next time the edit is made.");
        }
    }
    if (info && info->video) {
        ImGui::TextDisabled("%dx%d, %.2f fps%s, %.1f s", info->video->width, info->video->height,
                            info->video->averageRate.perSecond(), info->video->variableFrameRate ? " (variable)" : "",
                            info->video->duration.seconds());
    }
    const float sourceSeconds = info && info->video ? static_cast<float>(info->video->duration.seconds()) : 3600.0f;

    float start = static_cast<float>(clip.sourceIn.seconds());
    float length = static_cast<float>(static_cast<double>(clip.durationFrames) / fps);
    const float maxLength = std::max(static_cast<float>(1.0 / fps), static_cast<float>((sourceSeconds - start) / clip.speed));
    // No later than leaves footage for the whole shot: past the end the last picture would be held.
    const float latestStart = std::max(0.0f, sourceSeconds - static_cast<float>(clipSourceFrames(clip, clip.durationFrames) / rate.perSecond()));
    bool changed = ImGui::SliderFloat("Starts at", &start, 0.0f, latestStart, "%.2f s in the footage", ImGuiSliderFlags_AlwaysClamp);
    start = std::min(start, std::max(latestStart, static_cast<float>(clip.sourceIn.seconds())));
    changed |= ImGui::SliderFloat("Length", &length, static_cast<float>(1.0 / fps), maxLength, "%.2f s", maxLength > 30.0f ? ImGuiSliderFlags_Logarithmic : ImGuiSliderFlags_None);
    if (changed) {
        const auto frames = std::max<std::int64_t>(1, std::llround(static_cast<double>(length) * fps));
        session_.trimClip(clip.id, Time::fromSecondsRounded(start), frames, true);
    }
    float speed = static_cast<float>(clip.speed);
    // No faster than the footage left in the capture allows: past its end the last picture would be held.
    const double usedNow = clipSourceFrames(clip, clip.durationFrames) / rate.perSecond();
    const double leftInCapture = static_cast<double>(sourceSeconds) - clip.sourceIn.seconds();
    const float fastest = usedNow > 0.0 ? std::clamp(static_cast<float>(clip.speed * leftInCapture / usedNow), 0.25f, 2.0f) : 2.0f;
    // (A shot that already asks for more stays as it is until it is slowed.
    // The top holds still while the slider is dragged: following the value
    // down would pull the value down under a mouse that is not moving.)
    if (ImGui::GetActiveID() != ImGui::GetID("Speed")) speedTop_ = std::max(fastest, std::min(speed, 2.0f));
    if (ImGui::SliderFloat("Speed", &speed, 0.25f, speedTop_, "%.2fx", ImGuiSliderFlags_AlwaysClamp)) {
        session_.setClipSpeed(clip.id, std::min(speed, speedTop_), true);
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("At any speed but 1x the shot's own sound is muted: it cannot follow the picture.");

    bool ramped = clip.ramp.enabled;
    if (ImGui::Checkbox("Slow motion on the key moment", &ramped)) {
        SpeedRamp ramp = ramped ? defaultRamp(clip.durationFrames) : SpeedRamp{};
        session_.setClipRamp(clip.id, ramp);
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Runs fast into the moment, slows through it, then returns to normal.\nThe clip's own sound is muted while this is on.");
    if (clip.ramp.enabled) {
        SpeedRamp ramp = clip.ramp;
        float where = static_cast<float>(ramp.slowAtFrame) / static_cast<float>(std::max<std::int64_t>(clip.durationFrames, 1));
        float share = static_cast<float>(ramp.slowFrames) / static_cast<float>(std::max<std::int64_t>(clip.durationFrames, 1));
        float slow = static_cast<float>(ramp.slowSpeed);
        bool rampChanged = ImGui::SliderFloat("Slow at", &where, 0.1f, 0.9f, "%.2f of the shot");
        rampChanged |= ImGui::SliderFloat("Slow for", &share, 0.1f, 0.8f, "%.2f of the shot");
        rampChanged |= ImGui::SliderFloat("Slow speed", &slow, 0.2f, 0.8f, "%.2fx");
        if (rampChanged) {
            ramp.slowAtFrame = static_cast<std::int64_t>(std::lround(where * static_cast<float>(clip.durationFrames)));
            ramp.slowFrames = std::max<std::int64_t>(1, static_cast<std::int64_t>(std::lround(share * static_cast<float>(clip.durationFrames))));
            ramp.slowSpeed = slow;
            session_.setClipRamp(clip.id, ramp, true);
        }
    }
    bool frozen = clip.impact.enabled;
    if (ImGui::Checkbox("Freeze on the hit", &frozen)) {
        // At the playhead when it is in this shot, else a third of the way in.
        const std::int64_t inClip = frame_ - clip.timelineFrame;
        const std::int64_t at = inClip > 0 && inClip < clip.durationFrames - 2 ? inClip : clip.durationFrames / 3;
        session_.setClipImpact(clip.id, frozen ? defaultImpact(at, fps) : ImpactFrame{});
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("An impact frame: the picture freezes on the hit, punched in, shaken and flashed,\nthen snaps back up to speed. Put the playhead on the hit before you tick this.");
    }
    if (clip.impact.enabled) {
        ImpactFrame impact = clip.impact;
        const float clipSeconds = static_cast<float>(static_cast<double>(clip.durationFrames) / fps);
        float at = static_cast<float>(static_cast<double>(impact.atFrame) / fps);
        float hold = static_cast<float>(static_cast<double>(impact.holdFrames) / fps);
        float strength = static_cast<float>(impact.strength);
        bool impactChanged = ImGui::SliderFloat("Hit at", &at, 0.0f, std::max(clipSeconds - 0.05f, 0.05f), "%.2f s into the shot");
        impactChanged |= ImGui::SliderFloat("Freeze for", &hold, 0.03f, 0.5f, "%.2f s");
        impactChanged |= ImGui::SliderFloat("Punch", &strength, 0.25f, 2.0f, "%.2fx");
        if (ImGui::Button("Hit is at the playhead") && frame_ >= clip.timelineFrame && frame_ < clip.endFrame()) {
            at = static_cast<float>(static_cast<double>(frame_ - clip.timelineFrame) / fps);
            impactChanged = true;
        }
        if (impactChanged) {
            impact.atFrame = std::clamp<std::int64_t>(std::llround(static_cast<double>(at) * fps), 0, std::max<std::int64_t>(clip.durationFrames - 1, 0));
            impact.holdFrames = std::clamp<std::int64_t>(std::llround(static_cast<double>(hold) * fps), 1, 120);
            impact.strength = std::clamp(static_cast<double>(strength), 0.25, 2.0);
            session_.setClipImpact(clip.id, impact, true);
        }
    }
    const auto chooser = [&](const char* label, auto chosen, int count, auto name, auto hint, auto choose) {
        using Kind = decltype(chosen);
        if (!ImGui::BeginCombo(label, name(chosen), ImGuiComboFlags_HeightLargest)) return;
        for (int i = 0; i < count; ++i) {
            const auto kind = static_cast<Kind>(i);
            if (ImGui::Selectable(name(kind), kind == chosen)) choose(kind);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", hint(kind));
        }
        ImGui::EndCombo();
    };
    chooser("Camera", clip.camera.move, kCameraMoveCount, cameraMoveLabel, cameraMoveHint, [&](CameraMove move) { session_.setClipCamera(clip.id, {move, clip.camera.strength}); });
    if (clip.camera.move != CameraMove::Still) {
        float strength = static_cast<float>(clip.camera.strength);
        if (ImGui::SliderFloat("How far", &strength, 0.25f, 2.0f, "%.2fx", ImGuiSliderFlags_AlwaysClamp)) session_.setClipCamera(clip.id, {clip.camera.move, strength}, true);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The camera looks where the framing below does: at the hero, or where you put it.");
    }
    chooser("Effect", clip.look.effect, kShotEffectCount, shotEffectLabel, shotEffectHint, [&](ShotEffect effect) { session_.setClipLook(clip.id, {effect, clip.look.strength}); });
    if (clip.look.effect != ShotEffect::None) {
        float strength = static_cast<float>(clip.look.strength);
        if (ImGui::SliderFloat("How strong", &strength, 0.25f, 2.0f, "%.2fx", ImGuiSliderFlags_AlwaysClamp)) session_.setClipLook(clip.id, {clip.look.effect, strength}, true);
    }
    if (ImGui::BeginCombo("Arrives with", transitionLabel(clip.transition.type), ImGuiComboFlags_HeightLargest)) {
        for (int i = 0; i < kTransitionTypeCount; ++i) {
            const auto type = static_cast<TransitionType>(i);
            if (ImGui::Selectable(transitionLabel(type), type == clip.transition.type)) session_.setClipTransition(clip.id, type);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", transitionHint(type));
        }
        ImGui::EndCombo();
    }
    if (clip.transition.type != TransitionType::Cut) {
        float seconds = static_cast<float>(static_cast<double>(clip.transition.frames) / fps);
        if (ImGui::SliderFloat("Transition length", &seconds, 0.05f, 1.5f, "%.2f s")) {
            const auto frames = std::max<std::int64_t>(2, static_cast<std::int64_t>(std::llround(seconds * fps)));
            session_.setClipTransition(clip.id, clip.transition.type, frames, true);
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Half plays on the end of the shot before, half on the start of this one.\nIt is kept short enough to fit both.");
    }

    ImGui::SeparatorText((std::string("Framing for ") + std::string(aspectLabel(preset().aspect))).c_str());
    Framing framing = clip.framingFor(preset().aspect);
    int mode = static_cast<int>(framing.mode);
    bool framingChanged = ImGui::Combo("Mode", &mode, "Fill the frame (crop)\0Whole picture, blurred surround\0Whole picture, black bars\0");
    framing.mode = static_cast<FramingMode>(mode);
    float cx = static_cast<float>(framing.centerX), cy = static_cast<float>(framing.centerY), zoom = static_cast<float>(framing.zoom);
    // Where the playhead is in this shot: places set by hand go there.
    // (During a freeze on a hit the picture on screen is the hit's: the place is set for that frame.)
    const std::int64_t playhead = frame_ - clip.timelineFrame;
    const bool inside = playhead >= 0 && playhead < clip.durationFrames;
    const std::int64_t here = inside ? pictureFrame(clip, playhead) : playhead;
    if (!framing.follow.empty() || !framing.keys.empty()) {
        ImGui::TextUnformatted(!framing.follow.empty() ? (framing.keys.empty() ? "Following the hero across the picture."
                                                                               : "Following the hero, through the places you set.")
                                                       : "Panning between the places you set.");
        float atHere = static_cast<float>(framing.centerXAt(std::clamp<std::int64_t>(here, 0, std::max<std::int64_t>(clip.durationFrames - 1, 0))));
        ImGui::BeginDisabled(!inside);
        if (ImGui::SliderFloat("Across here", &atHere, 0.0f, 1.0f, "%.2f")) {
            framing.setKey(here, atHere, Framing::kFollowStep);
            framingChanged = true;
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip(inside ? "Sets where the crop is at the playhead. The crop glides from one place you set to the next."
                                     : "Move the playhead into this shot to set where the crop is there.");
        }
        for (std::size_t k = 0; k < framing.keys.size(); ++k) {
            ImGui::PushID(static_cast<int>(k) + 2000);
            ImGui::BulletText("At %.2f s: %.2f", static_cast<double>(framing.keys[k].frame) / fps, framing.keys[k].x);
            ImGui::SameLine();
            if (ImGui::SmallButton("Go")) {
                // The first moment of the shot that shows this place's picture (a freeze on a hit holds an earlier one).
                std::int64_t at = framing.keys[k].frame;
                while (at + 1 < clip.durationFrames && pictureFrame(clip, at) < framing.keys[k].frame) ++at;
                seek(clip.timelineFrame + at);
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Remove")) {
                framing.keys.erase(framing.keys.begin() + static_cast<std::ptrdiff_t>(k));
                framingChanged = true;
                ImGui::PopID();
                break;
            }
            ImGui::PopID();
        }
        if (!framing.follow.empty()) {
            if (ImGui::Button("Stop following")) {
                framing.follow.clear();
                framingChanged = true;
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip(framing.keys.empty() ? "Holds the crop still at the middle of its path,\nwhere you can then place it by hand with Across."
                                                       : "The crop then pans only between the places you set.");
            }
        }
        if (!framing.keys.empty()) {
            if (!framing.follow.empty()) ImGui::SameLine();
            if (ImGui::Button("Forget the places")) {
                framing.keys.clear();
                framingChanged = true;
            }
        }
    } else {
        framingChanged |= ImGui::SliderFloat("Across", &cx, 0.0f, 1.0f, "%.2f");
        ImGui::BeginDisabled(!inside);
        if (ImGui::Button("Pan during the shot")) {
            framing.setKey(here, framing.centerX);
            framingChanged = true;
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip(inside ? "Keeps the crop where it is at the playhead. Then move the playhead\nand set Across here again: the crop glides between the places."
                                     : "Move the playhead into this shot first.");
        }
    }
    framingChanged |= ImGui::SliderFloat("Up / down", &cy, 0.0f, 1.0f, "%.2f");
    framingChanged |= ImGui::SliderFloat("Zoom", &zoom, 1.0f, 4.0f, "%.2fx");
    if (framingChanged) {
        framing.centerX = cx;
        framing.centerY = cy;
        framing.zoom = zoom;
        session_.setClipFraming(clip.id, preset().aspect, framing, true);
    }
    ImGui::TextDisabled("Each output shape keeps its own framing.");

    ImGui::SeparatorText("Sound of this clip");
    bool muted = clip.gameAudioMuted;
    float gain = static_cast<float>(clip.gameAudioGainDb);
    bool audioChanged = ImGui::Checkbox("Mute", &muted);
    audioChanged |= ImGui::SliderFloat("Level", &gain, -40.0f, 6.0f, "%.1f dB", ImGuiSliderFlags_AlwaysClamp);
    if (audioChanged) session_.setClipAudio(clip.id, gain, muted, true);

    if (source) {
        ImGui::SeparatorText("This footage, wherever it is used");
        bool pixelArt = source->pixelArt;
        float hudCrop = static_cast<float>(source->hudCrop);
        bool sourceChanged = ImGui::Checkbox("Pixel art (keep pixels sharp)", &pixelArt);
        sourceChanged |= ImGui::SliderFloat("Crop edges", &hudCrop, 1.0f, 1.15f, "%.2fx");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Enlarges the picture slightly to push interface or debug text at the screen edges out of frame.");
        if (sourceChanged) session_.setSourceOptions(source->id, pixelArt, hudCrop, true);
        if (ImGui::Button("Find the HUD automatically")) {
            std::vector<fs::path> captures;
            for (const ProjectSource& each : session_.project().sources) captures.push_back(each.file);
            const analysis::HudDetectResult detected = analysis::detectHud(captures);
            if (!detected.error.empty()) {
                status(detected.error, true);
            } else {
                if (detected.suggestion.any()) {
                    session_.setSourceTrim("", detected.suggestion.trim);
                    session_.setSourceCovers("", detected.suggestion.covers);
                }
                status("HUD: " + detected.suggestion.describe(), false);
            }
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Looks through all the footage for interface that stays put while the game moves,\nthen trims or blurs it. Applies to every capture; undo brings the old settings back.");
        ImGui::TextDisabled("Or hide a HUD by trimming the edge it sits on:");
        EdgeTrim trim = source->trim;
        float top = static_cast<float>(trim.top), bottom = static_cast<float>(trim.bottom), left = static_cast<float>(trim.left),
              right = static_cast<float>(trim.right);
        bool trimChanged = ImGui::SliderFloat("Trim top", &top, 0.0f, 0.35f, "%.2f");
        trimChanged |= ImGui::SliderFloat("Trim bottom", &bottom, 0.0f, 0.35f, "%.2f");
        trimChanged |= ImGui::SliderFloat("Trim left", &left, 0.0f, 0.35f, "%.2f");
        trimChanged |= ImGui::SliderFloat("Trim right", &right, 0.0f, 0.35f, "%.2f");
        if (trimChanged) session_.setSourceTrim(source->id, {top, bottom, left, right}, true);
        if (ImGui::Button("Use this trim for all footage")) session_.setSourceTrim("", source->trim);

        ImGui::TextDisabled("Blur out what trimming cannot reach:");
        std::vector<CoverRect> covers = source->covers;
        bool coversChanged = false, coversStep = false;
        for (std::size_t i = 0; i < covers.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            float position[2] = {static_cast<float>(covers[i].x), static_cast<float>(covers[i].y)};
            float size[2] = {static_cast<float>(covers[i].width), static_cast<float>(covers[i].height)};
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9);
            if (ImGui::SliderFloat2("Left, top", position, 0.0f, 1.0f, "%.2f")) coversChanged = true;
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9);
            if (ImGui::SliderFloat2("Width, height", size, 0.0f, 1.0f, "%.2f")) coversChanged = true;
            covers[i] = {position[0], position[1], size[0], size[1]};
            ImGui::SameLine();
            if (ImGui::SmallButton("Remove")) {
                covers.erase(covers.begin() + static_cast<std::ptrdiff_t>(i));
                coversStep = true;
                ImGui::PopID();
                break;
            }
            ImGui::PopID();
        }
        if (covers.size() < kMaxCovers && ImGui::Button("Add a blur patch")) {
            covers.push_back({0.80, 0.80, 0.20, 0.20});  // starts in the bottom-right corner
            coversStep = true;
        }
        if (coversChanged || coversStep) session_.setSourceCovers(source->id, covers, coversChanged && !coversStep);
        if (!source->covers.empty()) {
            ImGui::SameLine();
            if (ImGui::Button("Use these patches for all footage")) session_.setSourceCovers("", source->covers);
        }

        ImGui::TextDisabled("Parts the automatic edit must never use, or must use:");
        footageMarksList(*source);
        footageMarksButton(source->id);

        ignoreAreasInspector(*source);
    }
}

void Editor::ignoreAreasInspector(const ProjectSource& source) {
    ImGui::TextDisabled("Areas that are not action (motion there is not judged):");
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("A health bar that flashes, a timer, a kill feed or a webcam can look like action\n"
                          "to the automatic edit. Areas marked here are left out of its judgement; they stay in the video.");
    }
    std::vector<CoverRect> areas = source.ignore;
    for (std::size_t i = 0; i < areas.size(); ++i) {
        ImGui::PushID(static_cast<int>(i) + 1000);
        const CoverRect& area = areas[i];
        ImGui::BulletText("At %.0f%%, %.0f%%, %.0f%% by %.0f%%", area.x * 100.0, area.y * 100.0, area.width * 100.0, area.height * 100.0);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Left edge, top edge, width and height, as parts of the picture.");
        ImGui::SameLine();
        if (ImGui::SmallButton("Remove")) {
            areas.erase(areas.begin() + static_cast<std::ptrdiff_t>(i));
            session_.setSourceIgnore(source.id, areas);
            ImGui::PopID();
            return;
        }
        ImGui::PopID();
    }
    if (ImGui::Button("Draw areas...")) {
        openMarker(kFootageMarker, source.id);
        markerDrawAreas_ = true;
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Opens the footage; drag over the picture around each area.");
    if (!source.ignore.empty()) {
        ImGui::SameLine();
        if (ImGui::Button("Use these areas for all footage")) session_.setSourceIgnore("", source.ignore);
        ImGui::SameLine();
        if (ImGui::Button("Save as...")) {
            savedAreasName_.clear();
            ImGui::OpenPopup("Save areas");
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Keeps these areas under a name (the game, say) to use in other projects.");
    }
    if (ImGui::BeginPopup("Save areas")) {
        ImGui::TextUnformatted("Name these areas (the game, for instance):");
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 16);
        const bool entered = ImGui::InputText("##areasname", &savedAreasName_, ImGuiInputTextFlags_EnterReturnsTrue);
        std::string name = savedAreasName_;
        name.erase(0, name.find_first_not_of(" \t"));
        name.erase(name.find_last_not_of(" \t") + 1);
        const auto same = std::find_if(savedAreas_.begin(), savedAreas_.end(), [&](const SavedAreas& each) { return each.name == name; });
        const bool full = same == savedAreas_.end() && savedAreas_.size() >= kMaxSavedAreas;
        if (same != savedAreas_.end()) ImGui::TextDisabled("Replaces the areas saved as \"%s\".", name.c_str());
        if (full) ImGui::TextColored(kErrorColor, "%zu sets are saved already. Delete one first.", kMaxSavedAreas);
        ImGui::BeginDisabled(name.empty() || full);
        if (ImGui::Button("Save") || (entered && !name.empty() && !full)) {
            if (same != savedAreas_.end()) {
                same->areas = source.ignore;
            } else {
                savedAreas_.push_back({name, source.ignore});
            }
            rememberPreferences();
            status("Saved the areas as \"" + name + "\".", false);
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    if (!savedAreas_.empty()) {
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14);
        if (ImGui::BeginCombo("##savedareas", "Use saved areas")) {
            for (std::size_t i = 0; i < savedAreas_.size(); ++i) {
                ImGui::PushID(static_cast<int>(i));
                const SavedAreas& saved = savedAreas_[i];
                const std::string label = saved.name + " (" + std::to_string(saved.areas.size()) + (saved.areas.size() == 1 ? " area)" : " areas)");
                if (ImGui::Selectable(label.c_str())) {
                    session_.setSourceIgnore("", saved.areas);
                    status("All footage uses the areas saved as \"" + saved.name + "\".", false);
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("For all footage in this project.");
                ImGui::PopID();
            }
            ImGui::Separator();
            if (ImGui::BeginMenu("Delete a saved set")) {
                for (std::size_t i = 0; i < savedAreas_.size(); ++i) {
                    ImGui::PushID(static_cast<int>(i));
                    if (ImGui::MenuItem(savedAreas_[i].name.c_str())) {
                        savedAreas_.erase(savedAreas_.begin() + static_cast<std::ptrdiff_t>(i));
                        rememberPreferences();
                        ImGui::PopID();
                        break;
                    }
                    ImGui::PopID();
                }
                ImGui::EndMenu();
            }
            ImGui::EndCombo();
        }
    }
}

void Editor::overlayInspector(const Overlay& original, bool words) {
    const Rate rate = session_.project().frameRate;
    const double fps = rate.perSecond();
    Overlay overlay = original;
    bool changed = false;
    if (words) ImGui::SeparatorText(overlayKindName(overlay.kind));
    if (overlay.kind == OverlayKind::Picture) {
        std::error_code ec;
        const bool there = fs::is_regular_file(overlay.file, ec);
        ImGui::TextColored(there ? ImGui::GetStyleColorVec4(ImGuiCol_Text) : kErrorColor, "%s%s", fileLabel(overlay.file).c_str(), there ? "" : " (missing)");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", pathToUtf8(overlay.file).c_str());
        if (ImGui::Button("Choose another...")) {
            const std::string id = overlay.id;
            pickFiles(PickKind::Picture, false, [this, id](const std::vector<fs::path>& files) {
                for (const Overlay& each : session_.cut().overlays) {
                    if (each.id != id) continue;
                    Overlay replaced = each;
                    replaced.file = files.front();
                    session_.updateOverlay(replaced);
                    break;
                }
            });
        }
    }
    if (overlay.kind == OverlayKind::MoveName || overlay.kind == OverlayKind::CharacterCard) {
        std::string text = overlay.text;
        if (ImGui::InputText(overlay.kind == OverlayKind::MoveName ? "Name##move" : "Character##name", &text) &&
            (!text.empty() || overlay.kind == OverlayKind::CharacterCard)) {
            overlay.text = text;
            changed = true;
        }
    }
    if (overlay.kind == OverlayKind::Text) {
        std::string text = overlay.text;
        if (words && ImGui::InputTextMultiline("##text", &text, ImVec2(-FLT_MIN, ImGui::GetFontSize() * 4.5f)) && !text.empty()) {
            overlay.text = text;
            changed = true;
        }
        static const char* const styles[] = {"title", "callout", "small"};
        int style = overlay.style == "title" ? 0 : overlay.style == "small" ? 2 : 1;
        if (ImGui::Combo("Style", &style, "Title (display font, outlined)\0Callout\0Small\0")) {
            overlay.style = styles[style];
            changed = true;
        }
    }
    int animation = static_cast<int>(overlay.animation);
    if (ImGui::Combo("Arrives", &animation, "Automatic (by style)\0Fade\0Slam\0Rise\0Glitch\0Wipe\0Letter by letter\0")) {
        overlay.animation = static_cast<TextAnimation>(animation);
        changed = true;
    }
    // Position and size: the usual ones, or this output shape's own.
    const std::string shape = aspectKey(preset().aspect);
    bool ownPlace = overlay.perShape.contains(shape);
    if (ImGui::Checkbox(("Place it differently in " + std::string(aspectLabel(preset().aspect))).c_str(), &ownPlace)) {
        if (ownPlace) {
            overlay.perShape[shape] = {overlay.anchor, overlay.scale};
        } else {
            overlay.perShape.erase(shape);
        }
        changed = true;
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Gives this %s its own position and size in this output shape only,\n"
                          "for when the usual place does not suit a tall or square frame.\n"
                          "Choose the shape above the preview.",
                          overlay.kind == OverlayKind::Picture ? "picture" : "text");
    }
    Anchor& placeAnchor = ownPlace ? overlay.perShape[shape].anchor : overlay.anchor;
    double& placeScale = ownPlace ? overlay.perShape[shape].scale : overlay.scale;
    int anchor = static_cast<int>(placeAnchor);
    if (ImGui::Combo(ownPlace ? ("Position in " + shape).c_str() : "Position", &anchor,
                     "Top left\0Top\0Top right\0Left\0Center\0Right\0Bottom left\0Bottom\0Bottom right\0")) {
        placeAnchor = static_cast<Anchor>(anchor);
        changed = true;
    }
    float scale = static_cast<float>(placeScale);
    if (ImGui::SliderFloat(ownPlace ? ("Size in " + shape).c_str() : "Size", &scale, 0.3f, 3.0f, "%.2fx")) {
        placeScale = scale;
        changed = true;
    }
    if (!overlay.perShape.empty()) {
        std::string others;
        for (const auto& [key, place] : overlay.perShape) {
            if (key != shape) others += (others.empty() ? "" : ", ") + key;
        }
        if (!others.empty()) ImGui::TextDisabled("Also placed differently in: %s", others.c_str());
    }
    float start = static_cast<float>(static_cast<double>(overlay.timelineFrame) / fps);
    float length = static_cast<float>(static_cast<double>(overlay.durationFrames) / fps);
    const float cutSeconds = static_cast<float>(static_cast<double>(std::max<std::int64_t>(session_.cut().bodyFrames(), 1)) / fps);
    if (ImGui::SliderFloat("Appears at", &start, 0.0f, cutSeconds, "%.2f s")) {
        overlay.timelineFrame = std::max<std::int64_t>(0, std::llround(static_cast<double>(start) * fps));
        changed = true;
    }
    if (ImGui::SliderFloat("Stays for", &length, 0.2f, 10.0f, "%.2f s")) {
        overlay.durationFrames = std::max<std::int64_t>(1, std::llround(static_cast<double>(length) * fps));
        changed = true;
    }
    ImGui::Checkbox("Keep when the edit is made again", &overlay.locked);
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Kept as it is when the edit is made again (a new length, tempo or version).\nTicked by itself when you change it; untick to let the automatic edit redo it.");
    }
    if (overlay.locked != original.locked) {
        session_.updateOverlay(overlay, false);
        return;
    }
    if (changed) session_.updateOverlay(overlay, true);
}

void Editor::projectInspector() {
    const Project& project = session_.project();
    ImGui::SeparatorText("Project");
    std::string name = project.name;
    if (ImGui::InputText("Name", &name) && !name.empty()) session_.setName(name);

    ImGui::SeparatorText("Music");
    if (project.music.empty()) {
        ImGui::TextDisabled("None. Drop an audio file on the window.");
    } else {
        ImGui::TextWrapped("%s", fileLabel(project.music).c_str());
    }
    if (ImGui::Button("Choose...")) showDialog(DialogKind::ChooseMusic);
    if (!project.music.empty()) {
        ImGui::SameLine();
        if (ImGui::Button("Remove##music")) session_.setMusic({}, project.musicGainDb, Time{});
        float gain = static_cast<float>(project.musicGainDb);
        if (ImGui::SliderFloat("Music level##music", &gain, -40.0f, 6.0f, "%.1f dB", ImGuiSliderFlags_AlwaysClamp)) {
            session_.setMusic(project.music, gain, project.musicIn, true);
        }
        float start = static_cast<float>(project.musicIn.seconds());
        if (ImGui::SliderFloat("Starts at##music", &start, 0.0f, 600.0f, "%.1f s into the track")) {
            session_.setMusic(project.music, project.musicGainDb, Time::fromSecondsRounded(start), true);
        }
        moreMusicEditor();
    }
    {
        // The other two faders of the mix; the music's own is above.
        float game = static_cast<float>(project.gameSoundGainDb), effects = static_cast<float>(project.effectsGainDb);
        bool changed = ImGui::SliderFloat("Game sound", &game, -40.0f, 12.0f, "%+.1f dB");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Raises or lowers the captures' own sound in every shot at once.\nEach shot also has its own level.");
        changed |= ImGui::SliderFloat("Effects", &effects, -40.0f, 12.0f, "%+.1f dB");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Raises or lowers all whooshes, impacts and risers at once.\nThe finished mix is still brought to -14 LUFS on export.");
        if (changed) session_.setMix(game, effects, true);
        bool hitsOnly = project.gameHitsOnly;
        if (ImGui::Checkbox("Game sound: bring out the hits only", &hitsOnly)) session_.setGameHitsOnly(hitsOnly);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Each shot's own sound opens up around its blow and stays low the rest of the time.\nMost captures have the game's music in them, which would fight the trailer's song.\nUntick this if your captures were recorded with the game's music off.");
        }
        float sounds = static_cast<float>(project.soundsGainDb);
        if (ImGui::SliderFloat("Your sounds", &sounds, -40.0f, 12.0f, "%+.1f dB")) session_.setSoundsGain(sounds, true);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Raises or lowers every sound you put on the timeline with Add sound...\nEach one also has its own level.");

        // Silence a part, or hear one part alone, to judge the mix.
        MixMutes muted = project.muted;
        const std::pair<const char*, bool MixMutes::*> parts[] = {
            {"Music", &MixMutes::music}, {"Game sound", &MixMutes::gameSound}, {"Effects", &MixMutes::effects}, {"Your sounds", &MixMutes::sounds}};
        ImGui::TextDisabled("Silence a part, or hear one alone:");
        if (ImGui::BeginTable("mutes", 3, ImGuiTableFlags_SizingFixedFit)) {
            for (const auto& [label, member] : parts) {
                ImGui::PushID(label);
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                if (muted.*member) ImGui::TextDisabled("%s", label); else ImGui::TextUnformatted(label);
                ImGui::TableNextColumn();
                ImGui::Checkbox("Mute", &(muted.*member));
                ImGui::TableNextColumn();
                bool alone = !(muted.*member);
                for (const auto& other : parts) alone = alone && (other.second == member || muted.*(other.second));
                if (ImGui::SmallButton(alone ? "Hear all" : "Only this")) {
                    for (const auto& other : parts) muted.*(other.second) = !alone && other.second != member;
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        if (muted != project.muted) session_.setMuted(muted);
        if (project.muted.any()) ImGui::TextColored(kErrorColor, "Muted parts are also left out of exports.");
    }
    soundsSection();

    if (!project.music.empty()) {
        ImGui::SeparatorText("Music credit on screen");
        MusicCredit credit = project.musicCredit;
        bool creditChanged = ImGui::Checkbox("Show as each song starts", &credit.show);
        creditChanged |= ImGui::InputText("Song", &credit.title);
        creditChanged |= ImGui::InputText("Artist", &credit.artist);
        creditChanged |= ImGui::InputText("Album", &credit.album);
        if (creditChanged) session_.setMusicCredit(credit, true);
        moreCreditsEditor();
    }

    ImGui::SeparatorText("End card");
    EndCard card = session_.cut().endCard;
    bool changed = ImGui::Checkbox("Show the end card", &card.enabled);
    const double fps = project.frameRate.perSecond();
    float seconds = static_cast<float>(static_cast<double>(card.durationFrames) / fps);
    if (ImGui::SliderFloat("Holds for", &seconds, 1.0f, 15.0f, "%.1f s")) {
        card.durationFrames = std::max<std::int64_t>(1, std::llround(static_cast<double>(seconds) * fps));
        keepEndCardForSpotlight(seconds);
        changed = true;
    }
    if (const BrandConfig* b = brand()) {
        const int current = card.callToAction >= 0 && card.callToAction < static_cast<int>(b->callsToAction.size())
                                ? card.callToAction
                                : static_cast<int>(b->defaultCallToAction);
        if (!b->callsToAction.empty() && ImGui::BeginCombo("Call to action", b->callsToAction[static_cast<std::size_t>(current)].c_str())) {
            for (int i = 0; i < static_cast<int>(b->callsToAction.size()); ++i) {
                if (ImGui::Selectable(b->callsToAction[static_cast<std::size_t>(i)].c_str(), i == current)) {
                    card.callToAction = i;
                    changed = true;
                }
            }
            ImGui::EndCombo();
        }
    }
    if (changed) session_.setEndCard(card, true);
    linksEditor();

    ImGui::SeparatorText("Brand");
    if (const BrandConfig* b = brand()) {
        ImGui::TextWrapped("%s / %s", b->studioName.c_str(), b->gameTitle.c_str());
    }
    ImGui::TextDisabled("Names, logos, colors, fonts and texts are in the Brand tab.");
}

void Editor::soundsSection() {
    const Project& project = session_.project();
    ImGui::SeparatorText("Sound effects");
    ImGui::TextDisabled("Your own recordings, for this project. Any file names.");
    for (const SfxKind kind : {SfxKind::Whoosh, SfxKind::Impact, SfxKind::Riser}) {
        ImGui::PushID(static_cast<int>(kind));
        int count = 0;
        std::optional<std::size_t> remove;
        for (std::size_t i = 0; i < project.sounds.size(); ++i) {
            if (project.sounds[i].kind != kind) continue;
            ++count;
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::SmallButton("x")) remove = i;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Stop using this sound (the file itself is not touched)");
            ImGui::SameLine();
            std::error_code ec;
            const bool there = fs::is_regular_file(project.sounds[i].file, ec);
            ImGui::TextColored(there ? ImGui::GetStyleColorVec4(ImGuiCol_Text) : kErrorColor, "%s: %s%s", sfxKindLabel(kind),
                               fileLabel(project.sounds[i].file).c_str(), there ? "" : " (missing)");
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", pathToUtf8(project.sounds[i].file).c_str());
            ImGui::PopID();
        }
        if (remove) session_.removeSound(*remove);
        const std::string add = std::format("Add {}...", kind == SfxKind::Whoosh ? "a whoosh" : kind == SfxKind::Impact ? "an impact" : "a riser");
        if (ImGui::Button(add.c_str())) {
            pickFiles(PickKind::Audio, true, [this, kind](const std::vector<fs::path>& files) {
                int added = 0;
                for (const fs::path& file : files) added += session_.addSound(kind, file) ? 1 : 0;
                if (added > 0) status(std::format("Added {} {} sound{}", added, sfxKindName(kind), added == 1 ? "" : "s"));
            });
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", kind == SfxKind::Whoosh ? "Plays across moving transitions; its loudest moment lands on the cut."
                                    : kind == SfxKind::Impact ? "Starts on a hard hit: a title landing, a flash."
                                                              : "Builds up and ends on a big moment.");
        }
        if (count == 0) {
            ImGui::SameLine();
            ImGui::TextDisabled("using the built-in one");
        }
        ImGui::PopID();
    }
}

bool Editor::fileRow(const char* label, const BrandFileSlot& slot, PickKind kind) {
    BrandLoadResult& edited = editedBrand();
    fs::path* current = edited.ok() ? slot(*edited.config) : nullptr;
    if (!current) return false;
    fs::path& file = *current;
    bool changed = false;
    ImGui::PushID(label);
    std::error_code ec;
    const bool there = !file.empty() && fs::is_regular_file(file, ec);
    if (ImGui::Button("Choose...")) {
        // The profile may be reloaded before the answer comes, so the place
        // to put it is looked up again then.
        pickFiles(kind, false, [this, slot](const std::vector<fs::path>& files) {
            BrandLoadResult& brand = editedBrand();
            if (!brand.ok()) return;
            if (fs::path* target = slot(*brand.config)) {
                *target = files.front();
                brandChanged_ = true;
            }
        });
    }
    if (kind == PickKind::Picture && ImGui::IsItemHovered()) {
        ImGui::SetTooltip("A still picture, or a moving one (WebM or MOV with transparency, GIF):\n"
                          "a moving logo plays where it appears; on a card it plays once and stays.");
    }
    if (kind == PickKind::Font || kind == PickKind::ColorGrade) {
        // The files that ship with the studio, one click away; "Choose..."
        // still takes any file from anywhere.
        const bool font = kind == PickKind::Font;
        std::vector<fs::path>& bundled = font ? bundledFonts_ : bundledGrades_;
        bool& listed = font ? bundledFontsListed_ : bundledGradesListed_;
        ImGui::SameLine();
        if (ImGui::Button("Bundled...")) {
            if (!listed) {
                listed = true;
                std::error_code scanError;
                for (fs::recursive_directory_iterator it(options_.root / "assets" / (font ? "fonts" : "luts"), scanError), end; !scanError && it != end; it.increment(scanError)) {
                    std::string extension = pathToUtf8(it->path().extension());
                    std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                    if (font ? extension == ".ttf" || extension == ".otf" : extension == ".cube") bundled.push_back(it->path());
                }
                std::sort(bundled.begin(), bundled.end());
            }
            ImGui::OpenPopup("bundled-files");
        }
        if (ImGui::BeginPopup("bundled-files")) {
            if (bundled.empty()) ImGui::TextDisabled(font ? "No fonts found in assets/fonts." : "No color grades found in assets/luts.");
            for (const fs::path& each : bundled) {
                std::string name = pathToUtf8(each.stem());
                if (!font) {
                    // arcade_punch reads as Arcade Punch.
                    bool start = true;
                    for (char& c : name) {
                        if (c == '_') c = ' ';
                        else if (start) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
                        start = c == ' ';
                    }
                }
                if (ImGui::Selectable(name.c_str(), each == file)) {
                    file = each;
                    changed = true;
                }
            }
            ImGui::EndPopup();
        }
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(file.empty());
    if (ImGui::Button("Clear")) {
        file.clear();
        changed = true;
    }
    ImGui::EndDisabled();
    const std::string text = file.empty() ? std::format("{}: none", label)
                                          : std::format("{}: {}{}", label, fileLabel(file), there ? "" : " (missing)");
    // Beside the buttons when it fits; below them, wrapped, when the panel is narrow.
    ImGui::SameLine();
    if (ImGui::CalcTextSize(text.c_str()).x > ImGui::GetContentRegionAvail().x) ImGui::NewLine();
    ImGui::PushStyleColor(ImGuiCol_Text, file.empty() ? ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled)
                                         : there      ? ImGui::GetStyleColorVec4(ImGuiCol_Text)
                                                      : kErrorColor);
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
    if (!file.empty() && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", pathToUtf8(file).c_str());
    ImGui::PopID();
    return changed;
}

void Editor::brandPanel() {
    if (!fullEditor_) {
        // On the simple screen the settings are a window that can be closed.
        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 30, viewport->WorkSize.y * 0.85f), ImGuiCond_Appearing);
        ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - ImGui::GetFontSize(), viewport->WorkPos.y + viewport->WorkSize.y * 0.5f),
                                ImGuiCond_Appearing, ImVec2(1.0f, 0.5f));
    }
    ImGui::Begin("Brand", fullEditor_ ? nullptr : &showBrand_);
    ImGui::PushItemWidth(-ImGui::GetFontSize() * 7.5f);
    if (!brand_.ok()) {
        ImGui::PushStyleColor(ImGuiCol_Text, kErrorColor);
        ImGui::TextWrapped("%s", brand_.error.c_str());
        ImGui::PopStyleColor();
        if (ImGui::Button("Try again")) reloadBrandProfile();
        ImGui::SameLine();
        if (ImGui::Button("Start a new profile")) {
            globalBrand_ = BrandLoadResult{};
            globalBrand_.config = BrandConfig{};
            remakeBrand();
            brandForProject_ = false;  // the new profile is saved to its file
            brandChanged_ = true;
        }
        ImGui::PopItemWidth();
        ImGui::End();
        return;
    }
    bool changed = false;
    // Which values the edits go to: the profile every project uses, or this project's own.
    if (ImGui::RadioButton("All projects", !brandForProject_)) brandForProject_ = false;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Changes go to the brand profile, used by every project");
    ImGui::SameLine();
    if (ImGui::RadioButton("This project only", brandForProject_)) brandForProject_ = true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Changes are kept in this project; the brand profile and other projects keep theirs");
    const std::vector<std::string> own = brandOverrideNames(session_.project().brandOverrides);
    if (brandForProject_) {
        ImGui::TextDisabled("Changes are kept in this project and saved with it.");
    } else {
        ImGui::TextDisabled("Used by every project. Saved as you go.");
    }
    if (!own.empty()) {
        std::string names;
        for (const std::string& name : own) names += (names.empty() ? "" : ", ") + name;
        ImGui::PushStyleColor(ImGuiCol_Text, kWarnColor);
        ImGui::TextWrapped("This project has its own %s.%s", names.c_str(),
                           brandForProject_ ? "" : " Shown here is the profile's; this project keeps its own.");
        ImGui::PopStyleColor();
        if (ImGui::Button("Use the brand profile for everything")) session_.setBrandOverrides({});
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Forget this project's own brand values (Ctrl+Z brings them back)");
    }
    BrandLoadResult& edited = editedBrand();  // brand_ is read: the profile under it is too
    BrandConfig& b = *edited.config;

    ImGui::SeparatorText("Studio");
    changed |= ImGui::InputText("Studio name", &b.studioName);
    changed |= fileRow("Logo", [](BrandConfig& c) { return &c.studioLogo; }, PickKind::Picture);

    ImGui::SeparatorText("Game");
    changed |= ImGui::InputText("Title", &b.gameTitle);
    changed |= ImGui::InputText("Tagline", &b.tagline);
    ImGui::PushID("game");
    changed |= fileRow("Logo or key art", [](BrandConfig& c) { return &c.gameLogo; }, PickKind::Picture);
    ImGui::PopID();

    ImGui::SeparatorText("Colors");
    const auto colorRow = [&](const char* label, Color& color) {
        float value[4] = {static_cast<float>(color.r) / 255.0f, static_cast<float>(color.g) / 255.0f, static_cast<float>(color.b) / 255.0f, 1.0f};
        if (ImGui::ColorEdit3(label, value, ImGuiColorEditFlags_DisplayHex)) {
            const auto byte = [](float v) { return static_cast<std::uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
            color = Color{byte(value[0]), byte(value[1]), byte(value[2]), color.a};
            changed = true;
        }
    };
    colorRow("Main color", b.primary);
    colorRow("Second color", b.secondary);
    colorRow("Text", b.text);
    colorRow("Shadow", b.shadow);

    ImGui::SeparatorText("Fonts and color grade");
    changed |= fileRow("Title font", [](BrandConfig& c) { return &c.displayFont; }, PickKind::Font);
    ImGui::TextDisabled("The title card, character names and the box art.");
    changed |= fileRow("Callout font", [](BrandConfig& c) { return &c.calloutFont; }, PickKind::Font);
    ImGui::TextDisabled("Callouts and texts you add. None: the title font.");
    changed |= fileRow("Text font", [](BrandConfig& c) { return &c.bodyFont; }, PickKind::Font);
    ImGui::TextDisabled("The end card's button, credits and small print.");
    changed |= fileRow("Color grade", [](BrandConfig& c) { return &c.defaultLut; }, PickKind::ColorGrade);
    if (b.defaultLut.empty()) {
        gradeChecked_.clear();
        gradeError_.clear();
    } else {
        if (gradeChecked_ != b.defaultLut) {
            gradeChecked_ = b.defaultLut;
            gradeError_ = loadCubeLut(b.defaultLut).error;
        }
        if (!gradeError_.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, kErrorColor);
            ImGui::TextWrapped("This color grade cannot be used. %s", gradeError_.c_str());
            ImGui::PopStyleColor();
        }
        auto percent = static_cast<float>(b.gradeStrength * 100.0);
        if (ImGui::SliderFloat("Strength", &percent, 0.0f, 200.0f, "%.0f %%", ImGuiSliderFlags_AlwaysClamp)) {
            b.gradeStrength = std::round(static_cast<double>(percent)) / 100.0;
            changed = true;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("100 %%: the grade as it was made. More pushes it further.");
    }

    ImGui::SeparatorText("Backgrounds");
    ImGui::TextDisabled("Your own pictures behind the cards. None: the built-in look.");
    ImGui::PushID("backgrounds");
    changed |= fileRow("End card", [](BrandConfig& c) { return &c.endCardBackground; }, PickKind::Picture);
    changed |= fileRow("Studio card", [](BrandConfig& c) { return &c.studioCardBackground; }, PickKind::Picture);
    ImGui::PopID();

    ImGui::SeparatorText("Content notice");
    ImGui::TextDisabled("An optional card before the studio's: a notice and your\ngame's rating picture. Empty: no card.");
    ImGui::PushID("notice");
    changed |= ImGui::InputTextMultiline("Notice", &b.noticeText, ImVec2(0, ImGui::GetTextLineHeight() * 3.2f));
    changed |= fileRow("Rating picture", [](BrandConfig& c) { return &c.noticeImage; }, PickKind::Picture);
    {
        float seconds = static_cast<float>(b.noticeSeconds);
        if (ImGui::SliderFloat("Length", &seconds, 1.0f, 10.0f, "%.1f s")) {
            b.noticeSeconds = seconds;
            changed = true;
        }
    }
    ImGui::PopID();

    ImGui::SeparatorText("Stock sounds");
    ImGui::TextDisabled("Your own whooshes, impacts and risers, used in every project\nin place of the built-in ones. Any audio files.");
    for (const SfxKind kind : {SfxKind::Whoosh, SfxKind::Impact, SfxKind::Riser}) {
        const auto listOf = [kind](BrandConfig& c) -> std::vector<fs::path>& {
            return kind == SfxKind::Whoosh ? c.whooshSounds : kind == SfxKind::Impact ? c.impactSounds : c.riserSounds;
        };
        std::vector<fs::path>& files = listOf(b);
        ImGui::PushID(static_cast<int>(kind) + 100);
        std::optional<std::size_t> remove;
        for (std::size_t i = 0; i < files.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::SmallButton("x")) remove = i;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Stop using this sound (the file itself is not touched)");
            ImGui::SameLine();
            std::error_code ec;
            const bool there = fs::is_regular_file(files[i], ec);
            ImGui::TextColored(there ? ImGui::GetStyleColorVec4(ImGuiCol_Text) : kErrorColor, "%s: %s%s", sfxKindLabel(kind), fileLabel(files[i]).c_str(),
                               there ? "" : " (missing)");
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", pathToUtf8(files[i]).c_str());
            ImGui::PopID();
        }
        if (remove) {
            files.erase(files.begin() + static_cast<std::ptrdiff_t>(*remove));
            changed = true;
        }
        const std::string add = std::format("Add {}...", kind == SfxKind::Whoosh ? "whooshes" : kind == SfxKind::Impact ? "impacts" : "risers");
        if (ImGui::Button(add.c_str())) {
            // The profile may be reloaded before the answer comes, so the list is looked up again then.
            pickFiles(PickKind::Audio, true, [this, listOf](const std::vector<fs::path>& picked) {
                BrandLoadResult& brand = editedBrand();
                if (!brand.ok()) return;
                std::vector<fs::path>& target = listOf(*brand.config);
                for (const fs::path& file : picked) {
                    if (std::find(target.begin(), target.end(), file) == target.end()) target.push_back(file);
                }
                brandChanged_ = true;
            });
        }
        ImGui::PopID();
    }

    // A list of lines with remove buttons and one to add; `keepOne` stops the last from being removed.
    const auto lineList = [&](const char* id, std::vector<std::string>& lines, const char* addLabel, const char* fresh, bool keepOne,
                              std::size_t* chosen) {
        ImGui::PushID(id);
        std::optional<std::size_t> remove;
        for (std::size_t i = 0; i < lines.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            if (chosen) {
                if (ImGui::RadioButton("##default", *chosen == i)) *chosen = i, changed = true;
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Use this one unless a project says otherwise");
                ImGui::SameLine();
            }
            ImGui::BeginDisabled(keepOne && lines.size() <= 1);
            if (ImGui::SmallButton("x")) remove = i;
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::SetNextItemWidth(-FLT_MIN);
            changed |= ImGui::InputText("##line", &lines[i]);
            ImGui::PopID();
        }
        if (remove) {
            lines.erase(lines.begin() + static_cast<std::ptrdiff_t>(*remove));
            if (chosen && *chosen >= lines.size()) *chosen = lines.empty() ? 0 : lines.size() - 1;
            if (chosen && *remove < *chosen) --*chosen;
            if (chosen) {
                // The open project names its call to action by position: keep it on the same words.
                EndCard card = session_.cut().endCard;
                const int gone = static_cast<int>(*remove);
                if (card.callToAction == gone) card.callToAction = -1;
                else if (card.callToAction > gone) --card.callToAction;
                session_.setEndCard(card);
            }
            changed = true;
        }
        if (ImGui::Button(addLabel)) lines.emplace_back(fresh), changed = true;
        ImGui::PopID();
    };
    ImGui::SeparatorText("Calls to action (end card)");
    lineList("cta", b.callsToAction, "Add a call to action", "WISHLIST NOW", true, &b.defaultCallToAction);
    if (!brandForProject_ && session_.project().brandOverrides.find("feature_callouts") != std::string::npos) {
        // The profile's list while this project keeps its own: this video does not follow it.
        ImGui::SeparatorText("Feature callouts (in the edit)");
        lineList("callouts", b.featureCallouts, "Add a callout", "YOUR FEATURE HERE", false, nullptr);
    } else {
        ImGui::PushID("callouts");
        bool remake = false;
        textCardsEditor(&b, changed, remake);
        cardsRemake_ |= remake;
        ImGui::PopID();
    }

    ImGui::SeparatorText("Platform badges (end card)");
    {
        std::optional<std::size_t> remove;
        for (std::size_t i = 0; i < b.platformBadges.size(); ++i) {
            PlatformBadge& badge = b.platformBadges[i];
            ImGui::PushID(static_cast<int>(i) + 1000);
            if (ImGui::SmallButton("x")) remove = i;
            ImGui::SameLine();
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::InputText("##label", &badge.label)) changed = true;
            changed |= fileRow("Picture", [i](BrandConfig& c) { return i < c.platformBadges.size() ? &c.platformBadges[i].image : nullptr; }, PickKind::Picture);
            ImGui::PopID();
        }
        if (remove) b.platformBadges.erase(b.platformBadges.begin() + static_cast<std::ptrdiff_t>(*remove)), changed = true;
        if (ImGui::Button("Add a badge")) {
            PlatformBadge badge;
            badge.label = "Platform";
            b.platformBadges.push_back(badge);
            changed = true;
        }
    }

    ImGui::SeparatorText("End card");
    float hold = static_cast<float>(b.endCardHoldSeconds);
    if (ImGui::SliderFloat("Usual length", &hold, 0.5f, 30.0f, "%.1f s", ImGuiSliderFlags_Logarithmic)) b.endCardHoldSeconds = std::clamp(static_cast<double>(hold), 0.5, 30.0), changed = true;
    changed |= ImGui::InputText("Legal line", &b.legalLine);

    ImGui::SeparatorText("Exported files");
    BrandConfig titleOnly;
    titleOnly.gameTitle = b.gameTitle;
    const std::string automaticPrefix = exportPrefix(titleOnly);
    changed |= prefilledText("Names start with", automaticPrefix, b.filePrefix);
    ImGui::TextDisabled("For example %s_%s_main_16x9-1080p_60fps_v01.mp4", exportPrefix(b).c_str(), "My-Trailer");

    for (const std::string& warning : edited.warnings) {
        ImGui::PushStyleColor(ImGuiCol_Text, kWarnColor);
        ImGui::TextWrapped("%s", warning.c_str());
        ImGui::PopStyleColor();
    }
    if (!brandSaveError_.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, kErrorColor);
        ImGui::TextWrapped("%s", brandSaveError_.c_str());
        ImGui::PopStyleColor();
    }
    if (ImGui::Button("Reload from disk")) {
        reloadBrandProfile();
        renderer_.reset();
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", pathToUtf8(options_.brandFile).c_str());
    brandChanged_ |= changed;
    ImGui::PopItemWidth();
    ImGui::End();
}

void Editor::saveBrandWhenChanged() {
    if (!studioLogoSeen_ && brand_.ok()) studioLogoSeen_ = brand_.config->studioLogo;
    BrandLoadResult& brand = editedBrand();
    // Apply and save once the hand is off the control, not on every keystroke.
    if (brandChanged_ && !ImGui::IsAnyItemActive() && brand.ok()) {
        brandChanged_ = false;
        BrandConfig& edited = *brand.config;
        // Rules the file must obey: every badge has an id, the ids differ.
        for (std::size_t i = 0; i < edited.platformBadges.size(); ++i) {
            if (edited.platformBadges[i].id.empty()) edited.platformBadges[i].id = std::format("badge{}", i + 1);
        }
        if (edited.callsToAction.empty()) edited.callsToAction.emplace_back("COMING SOON");
        edited.defaultCallToAction = std::min(edited.defaultCallToAction, edited.callsToAction.size() - 1);
        if (brandForProject_ && globalBrand_.ok()) {
            // Only what differs from the profile is kept, in the project (and its undo).
            brandSaveError_.clear();
            session_.setBrandOverrides(brandOverridesBetween(*globalBrand_.config, edited));
        } else if (const auto error = saveBrandConfig(edited, options_.brandFile)) {
            brandSaveError_ = "Not saved: " + *error;
        } else {
            brandSaveError_.clear();
            // Reading it back refreshes the warnings (a missing logo, say).
            if (BrandLoadResult reloaded = loadBrandConfig(options_.brandFile); reloaded.ok()) globalBrand_ = std::move(reloaded);
        }
        remakeBrand();
        // The opening card exists only with a studio logo: a new one means a new edit.
        if (brand_.ok()) {
            if (studioLogoSeen_ && *studioLogoSeen_ != brand_.config->studioLogo) cardsRemake_ = true;
            studioLogoSeen_ = brand_.config->studioLogo;
        }
    }
}

void Editor::reloadBrandProfile() {
    globalBrand_ = loadBrandConfig(options_.brandFile);
    remakeBrand();
}

void Editor::remakeBrand() {
    brandApplied_ = session_.project().brandOverrides;
    brandChanged_ = false;
    brand_ = globalBrand_;
    if (globalBrand_.ok() && !brandApplied_.empty()) {
        BrandLoadResult mixed = applyBrandOverrides(*globalBrand_.config, brandApplied_);
        if (mixed.ok()) {
            brand_ = std::move(mixed);  // its warnings cover the profile's files too
        } else {
            brand_.warnings.push_back(mixed.error);  // the profile alone, and why
        }
    }
    rendererStale_ = true;
}

void Editor::openText(const std::string& id) {
    pause();
    if (fullEditor_) {
        clearSelection();
        selectedOverlay_ = id;
        ImGui::SetWindowFocus("Inspector");
    } else {
        showCards_ = true;
        openCard_ = id;
        openCardScroll_ = true;
    }
}

void Editor::textCardsEditor(BrandConfig* b, bool& changed, bool& remake) {
    ImGui::SeparatorText("Callouts (text cards during the trailer)");
    ImGui::TextDisabled("\"Edit\": when it shows, where, how big, how it arrives.");
    const auto textOf = [&](const std::string& id) -> const Overlay* {
        for (const Overlay& overlay : session_.cut().overlays) {
            if (overlay.id == id && overlay.kind == OverlayKind::Text) return &overlay;
        }
        return nullptr;
    };
    // The end of a row, and what it opens. (The session changes under a pointer to the text: it is looked up each time.)
    const float editWidth = ImGui::CalcTextSize("Close").x + ImGui::GetStyle().FramePadding.x * 2.0f + ImGui::GetStyle().ItemSpacing.x;
    const auto editButton = [&](const std::string& id) {
        const Overlay* overlay = textOf(id);
        const bool open = overlay && openCard_ == id;
        ImGui::SameLine();
        ImGui::BeginDisabled(!overlay);
        if (ImGui::Button(open ? "Close" : "Edit", ImVec2(editWidth - ImGui::GetStyle().ItemSpacing.x, 0))) {
            openCard_ = open ? std::string{} : id;
            if (!open) seek(overlay->timelineFrame + overlay->durationFrames / 2);
        }
        ImGui::EndDisabled();
    };
    const auto details = [&](const std::string& id) {
        const Overlay* overlay = textOf(id);
        if (!overlay || openCard_ != id) return;
        ImGui::Indent();
        if (openCardScroll_) ImGui::SetScrollHereY(0.3f), openCardScroll_ = false;
        const Overlay copy = *overlay;
        overlayInspector(copy, false);
        ImGui::Unindent();
        ImGui::Spacing();
    };
    // A card is put in, changed or taken out at once, without making the
    // edit again. Where the edit is the automatic one, the next one made
    // places the card itself; in an edit changed by hand it stays put.
    // (An edit being made right now was begun with the old cards: again, then.)
    const bool planned = session_.project().mode == ProjectMode::Trailer && cutIsAutomatic() && !session_.project().sources.empty();
    const auto placeNow = [&](std::size_t index, const std::string& text) {
        const std::string id = session_.placeTextCard(index, text, !planned);
        if (id.empty()) return;
        openCard_ = id;
        openCardScroll_ = true;
        if (const Overlay* placed = textOf(id)) seek(placed->timelineFrame + placed->durationFrames / 2);
    };
    const std::size_t cards = b ? b->featureCallouts.size() : 0;
    std::optional<std::size_t> remove;
    for (std::size_t i = 0; i < cards; ++i) {
        const std::string id = EditSession::textCardId(i);
        const Overlay* overlay = textOf(id);
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::SmallButton("x")) remove = i;
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-editWidth);
        // A card changed by hand in this trailer shows its own words.
        std::string words = overlay && overlay->locked ? overlay->text : b->featureCallouts[i];
        if (ImGui::InputText("##callout", &words)) {
            b->featureCallouts[i] = words;
            changed = true;
            session_.setTextCardWords(i, words);
        }
        editButton(id);
        if (!textOf(id) && !autoEdit_.running && !cardsRemake_ && !autoEditWanted_ && session_.cut().bodyFrames() > 0) {
            ImGui::TextDisabled("Not in this video.");
            ImGui::SameLine();
            ImGui::BeginDisabled(b->featureCallouts[i].empty());
            if (ImGui::SmallButton("Put it in")) placeNow(i, b->featureCallouts[i]);
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                ImGui::SetTooltip("The automatic edit found no room for it.\nThis puts it where there is the most room; move it from there.");
            }
        }
        details(id);
        ImGui::PopID();
    }
    if (remove) {
        b->featureCallouts.erase(b->featureCallouts.begin() + static_cast<std::ptrdiff_t>(*remove));
        session_.removeTextCard(*remove);
        openCard_.clear();  // the numbers moved
        changed = true;
        remake = remake || (planned && autoEdit_.running);
    }
    if (b && ImGui::Button("Add a callout")) {
        b->featureCallouts.emplace_back("YOUR FEATURE HERE");
        changed = true;
        placeNow(b->featureCallouts.size() - 1, b->featureCallouts.back());
        remake = remake || (planned && autoEdit_.running);
    }

    // The other texts of this video: added on the timeline, or by an edit with more cards than the list has now.
    std::vector<std::string> others;
    for (const Overlay& overlay : session_.cut().overlays) {
        bool listed = overlay.kind != OverlayKind::Text;
        for (std::size_t i = 0; i < cards && !listed; ++i) listed = overlay.id == EditSession::textCardId(i);
        if (!listed) others.push_back(overlay.id);
    }
    if (others.empty()) return;
    ImGui::TextDisabled("Other texts in this video");
    ImGui::PushID("others");
    for (const std::string& id : others) {
        const Overlay* overlay = textOf(id);
        if (!overlay) continue;
        ImGui::PushID(id.c_str());
        if (ImGui::SmallButton("x")) {
            session_.removeOverlay(id);
            ImGui::PopID();
            continue;
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-editWidth);
        Overlay renamed = *overlay;
        const float lines = 1.0f + static_cast<float>(std::count(renamed.text.begin(), renamed.text.end(), '\n'));
        const bool typed = lines > 1.0f ? ImGui::InputTextMultiline("##text", &renamed.text, ImVec2(-editWidth, ImGui::GetTextLineHeight() * lines + ImGui::GetStyle().FramePadding.y * 2.0f))
                                        : ImGui::InputText("##text", &renamed.text);
        if (typed && !renamed.text.empty()) session_.updateOverlay(renamed, true);
        editButton(id);
        details(id);
        ImGui::PopID();
    }
    ImGui::PopID();
}

void Editor::cardsWindow() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 30, viewport->WorkSize.y * 0.85f), ImGuiCond_Appearing);
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - ImGui::GetFontSize(), viewport->WorkPos.y + viewport->WorkSize.y * 0.5f),
                            ImGuiCond_Appearing, ImVec2(1.0f, 0.5f));  // at the right: the preview stays in view
    if (!ImGui::Begin("Cards and text", &showCards_)) {
        ImGui::End();
        return;
    }
    ImGui::PushItemWidth(-ImGui::GetFontSize() * 7.5f);
    const Project& project = session_.project();
    const double fps = project.frameRate.perSecond();
    // Jumps the preview to where a card is, so a change is seen as it is made.
    const auto showButton = [&](const char* id, std::int64_t frame) {
        ImGui::SameLine();
        ImGui::PushID(id);
        if (ImGui::SmallButton("Show in preview")) seek(frame);
        ImGui::PopID();
    };
    bool changed = false;   // the brand profile
    bool remake = false;    // what the automatic edit is built from

    ImGui::SeparatorText("Opening card (your studio)");
    showButton("opening", 0);
    if (ImGui::Checkbox("Open with the studio card", &autoStudioCard_)) remake = true;
    if (BrandConfig* b = editedBrand().ok() ? &*editedBrand().config : nullptr) {
        changed |= ImGui::InputText("Studio name", &b->studioName);
        changed |= fileRow("Studio logo", [](BrandConfig& c) { return &c.studioLogo; }, PickKind::Picture);
        changed |= fileRow("Opening background", [](BrandConfig& c) { return &c.studioCardBackground; }, PickKind::Picture);
        std::error_code ec;
        if (autoStudioCard_ && !fs::is_regular_file(b->studioLogo, ec)) {
            ImGui::TextColored(kErrorColor, "Choose a studio logo: the opening card is left out without one.");
        }
    }

    ImGui::SeparatorText("Content notice (before your studio)");
    if (ImGui::Checkbox("Open with the content notice", &autoNotice_)) remake = true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("A card with your notice and rating picture opens the trailer, before the studio card.");
    if (BrandConfig* b = editedBrand().ok() ? &*editedBrand().config : nullptr) {
        changed |= ImGui::InputTextMultiline("Notice", &b->noticeText, ImVec2(0, ImGui::GetTextLineHeight() * 3.2f));
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("For example \"This trailer contains intense violence and blood.\" Lines wrap by themselves.");
        changed |= fileRow("Rating picture", [](BrandConfig& c) { return &c.noticeImage; }, PickKind::Picture);
        float seconds = static_cast<float>(b->noticeSeconds);
        if (ImGui::SliderFloat("Notice length", &seconds, 1.0f, 10.0f, "%.1f s")) {
            b->noticeSeconds = seconds;
            changed = true;
        }
        if (ImGui::IsItemDeactivatedAfterEdit()) remake = true;
        if (autoNotice_ && !b->hasNotice()) ImGui::TextDisabled("Write a notice or choose a rating picture to show this card.");
    }

    if (!project.music.empty()) {
        ImGui::SeparatorText("Music credit (shown as each song starts)");
        MusicCredit credit = project.musicCredit;
        bool creditChanged = ImGui::Checkbox("Show the music credit", &credit.show);
        creditChanged |= ImGui::InputText("Song", &credit.title);
        creditChanged |= ImGui::InputText("Artist", &credit.artist);
        creditChanged |= ImGui::InputText("Album", &credit.album);
        if (creditChanged) session_.setMusicCredit(credit, true);
        moreCreditsEditor();
    }

    textCardsEditor(editedBrand().ok() ? &*editedBrand().config : nullptr, changed, remake);

    ImGui::SeparatorText("End card");
    showButton("end", session_.cut().bodyFrames() + session_.cut().endCard.durationFrames / 2);
    EndCard card = session_.cut().endCard;
    bool cardChanged = ImGui::Checkbox("Show the end card", &card.enabled);
    float seconds = static_cast<float>(static_cast<double>(card.durationFrames) / fps);
    if (ImGui::SliderFloat("Holds for", &seconds, 1.0f, 15.0f, "%.1f s")) {
        card.durationFrames = std::max<std::int64_t>(1, std::llround(static_cast<double>(seconds) * fps));
        keepEndCardForSpotlight(seconds);
        cardChanged = true;
    }
    if (BrandConfig* b = editedBrand().ok() ? &*editedBrand().config : nullptr) {
        changed |= ImGui::InputText("Game title", &b->gameTitle);
        changed |= ImGui::InputText("Tagline", &b->tagline);
        ImGui::TextUnformatted("Call to action (the selected one is shown)");
        const std::size_t current = card.callToAction >= 0 && card.callToAction < static_cast<int>(b->callsToAction.size())
                                        ? static_cast<std::size_t>(card.callToAction)
                                        : std::min(b->defaultCallToAction, b->callsToAction.size() - 1);
        std::optional<std::size_t> remove;
        for (std::size_t i = 0; i < b->callsToAction.size(); ++i) {
            ImGui::PushID(static_cast<int>(i + 1000));
            if (ImGui::RadioButton("##use", current == i)) {
                card.callToAction = static_cast<int>(i);
                cardChanged = true;
            }
            ImGui::SameLine();
            ImGui::BeginDisabled(b->callsToAction.size() <= 1);
            if (ImGui::SmallButton("x")) remove = i;
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::SetNextItemWidth(-FLT_MIN);
            changed |= ImGui::InputText("##cta", &b->callsToAction[i]);
            ImGui::PopID();
        }
        if (remove) {
            b->callsToAction.erase(b->callsToAction.begin() + static_cast<std::ptrdiff_t>(*remove));
            if (b->defaultCallToAction > *remove || b->defaultCallToAction >= b->callsToAction.size()) {
                b->defaultCallToAction = b->defaultCallToAction == 0 ? 0 : b->defaultCallToAction - 1;
            }
            // The project's choice follows the line it pointed at.
            if (card.callToAction == static_cast<int>(*remove)) card.callToAction = -1;
            else if (card.callToAction > static_cast<int>(*remove)) --card.callToAction;
            changed = cardChanged = true;
        }
        if (ImGui::Button("Add a call to action")) {
            b->callsToAction.emplace_back("WISHLIST NOW");
            card.callToAction = static_cast<int>(b->callsToAction.size() - 1);
            changed = cardChanged = true;
        }
        changed |= fileRow("Game logo or key art", [](BrandConfig& c) { return &c.gameLogo; }, PickKind::Picture);
        changed |= fileRow("End card background", [](BrandConfig& c) { return &c.endCardBackground; }, PickKind::Picture);
        changed |= ImGui::InputText("Legal line", &b->legalLine);
    }
    if (cardChanged) session_.setEndCard(card, true);
    linksEditor();

    if (!brand_.ok()) {
        ImGui::PushStyleColor(ImGuiCol_Text, kErrorColor);
        ImGui::TextWrapped("The brand profile could not be loaded: %s", brand_.error.c_str());
        ImGui::PopStyleColor();
    }
    ImGui::Separator();
    ImGui::TextDisabled("Fonts, colors, badges and your own sounds: Look and sound.");
    brandChanged_ |= changed;
    cardsRemake_ |= remake;
    ImGui::PopItemWidth();
    ImGui::End();
}

std::int64_t Editor::soundFileFrames(const fs::path& file) {
    const std::string key = pathToUtf8(file);
    auto it = probes_.find(key);
    if (it == probes_.end()) it = probes_.emplace(key, media::probe(file)).first;
    if (!it->second.ok() || !it->second.info->audio) return 0;
    return std::max<std::int64_t>(1, session_.project().frameRate.indexAt(it->second.info->audio->duration));
}

void Editor::effectInspector(const SoundEffect& original) {
    const double fps = session_.project().frameRate.perSecond();
    SoundEffect effect = original;
    bool changed = false;
    ImGui::SeparatorText("Sound effect");
    int kind = static_cast<int>(effect.kind);
    const SfxKind kinds[] = {SfxKind::Whoosh, SfxKind::Impact, SfxKind::Riser};
    if (ImGui::BeginCombo("Kind", sfxKindLabel(effect.kind))) {
        for (const SfxKind choice : kinds) {
            if (ImGui::Selectable(sfxKindLabel(choice), static_cast<int>(choice) == kind)) effect.kind = choice, changed = true;
        }
        ImGui::EndCombo();
    }
    {
        // How it moves between the speakers.
        // A whoosh travels; an impact and a riser are wide by themselves, or stay in the middle.
        const bool travels = effect.kind == SfxKind::Whoosh;
        // (An impact or riser that still stores a travelling choice from an older version is wide: shown so, and left as it is.)
        const SfxMotion current = travels || effect.motion == SfxMotion::Center ? effect.motion : SfxMotion::Auto;
        std::vector<std::pair<SfxMotion, const char*>> motions = {{SfxMotion::Auto, travels ? "Automatic" : "Wide"}};
        if (travels) motions.insert(motions.end(), {{SfxMotion::LeftToRight, "Left to right"}, {SfxMotion::RightToLeft, "Right to left"}, {SfxMotion::Outward, "Opens outward"}});
        motions.emplace_back(SfxMotion::Center, "Stays in the middle");
        const char* shown = motions.front().second;
        for (const auto& [motion, label] : motions) {
            if (motion == current) shown = label;
        }
        if (ImGui::BeginCombo("In stereo", shown)) {
            for (const auto& [motion, label] : motions) {
                if (ImGui::Selectable(label, motion == current) && motion != current) effect.motion = motion, changed = true;
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("How the built-in sound moves between the speakers. A whoosh made with a whip pan\nalready travels the way the picture does. Your own recordings play as recorded.");
    }
    ImGui::TextDisabled("%s", effect.kind == SfxKind::Whoosh ? "A whoosh is centered on its moment."
                              : effect.kind == SfxKind::Impact ? "An impact starts on its moment." : "A riser builds up to its moment.");
    float at = static_cast<float>(static_cast<double>(effect.timelineFrame) / fps);
    if (ImGui::SliderFloat("Moment", &at, 0.0f, static_cast<float>(static_cast<double>(std::max<std::int64_t>(totalFrames_ - 1, 1)) / fps), "%.2f s")) {
        effect.timelineFrame = std::max<std::int64_t>(0, std::llround(static_cast<double>(at) * fps));
        changed = true;
    }
    float gain = static_cast<float>(effect.gainDb);
    if (ImGui::SliderFloat("Level", &gain, -40.0f, 12.0f, "%+.1f dB")) {
        effect.gainDb = gain;
        changed = true;
    }
    changed |= ImGui::Checkbox("Keep when the edit is re-rolled", &effect.locked);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Turned on by itself when you move or change the effect.\nTurn it off to hand the effect back to the automatic editor.");
    if (changed) session_.updateSoundEffect(effect, true);
    if (ImGui::Button("Remove this effect")) {
        session_.removeSoundEffect(effect.id);
        selectedEffect_.clear();
    }
    ImGui::TextDisabled("To use recordings of your own for the effects, see Sound effects\nin the project settings (click an empty part of the timeline).");
}

void Editor::soundInspector(const AudioClip& original) {
    const double fps = session_.project().frameRate.perSecond();
    AudioClip sound = original;
    bool changed = false;
    ImGui::SeparatorText("Sound");
    std::error_code ec;
    const bool there = fs::is_regular_file(sound.file, ec);
    ImGui::TextColored(there ? ImGui::GetStyleColorVec4(ImGuiCol_Text) : kErrorColor, "%s%s", fileLabel(sound.file).c_str(), there ? "" : " (missing)");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", pathToUtf8(sound.file).c_str());
    const std::int64_t whole = std::max<std::int64_t>(soundFileFrames(sound.file), 1);
    float start = static_cast<float>(static_cast<double>(sound.timelineFrame) / fps);
    if (ImGui::SliderFloat("Starts at", &start, 0.0f, static_cast<float>(static_cast<double>(std::max<std::int64_t>(totalFrames_ - 1, 1)) / fps), "%.2f s")) {
        sound.timelineFrame = std::max<std::int64_t>(0, std::llround(static_cast<double>(start) * fps));
        changed = true;
    }
    float length = static_cast<float>(static_cast<double>(sound.durationFrames) / fps);
    if (ImGui::SliderFloat("Plays for", &length, static_cast<float>(2.0 / fps), static_cast<float>(static_cast<double>(whole) / fps), "%.2f s")) {
        sound.durationFrames = std::clamp<std::int64_t>(std::llround(static_cast<double>(length) * fps), 2, std::max<std::int64_t>(whole, 2));
        changed = true;
    }
    float gain = static_cast<float>(sound.gainDb);
    if (ImGui::SliderFloat("Level", &gain, -40.0f, 12.0f, "%+.1f dB")) {
        sound.gainDb = gain;
        changed = true;
    }
    changed |= ImGui::Checkbox("Lower the music while it plays", &sound.duckMusic);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("For a voice-over, so the words are heard. Turn off for a sound that should sit on top of the music.");
    if (sound.duckMusic) {
        auto depth = static_cast<float>(sound.duckDb);
        if (ImGui::SliderFloat("How far", &depth, 0.0f, 24.0f, "%.0f dB", ImGuiSliderFlags_AlwaysClamp)) {
            sound.duckDb = depth;
            changed = true;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("How far the music drops under this sound. About 12 dB keeps a voice clear over loud music.");
    }
    if (changed) session_.updateAudioClip(sound, true);
    if (ImGui::Button("Remove this sound")) {
        session_.removeAudioClip(sound.id);
        selectedSound_.clear();
    }
    ImGui::TextDisabled("Drag it on the timeline to move it; drag its end to shorten it.");
}

void Editor::inspectorPanel() {
    ImGui::Begin("Inspector");
    ImGui::PushItemWidth(-ImGui::GetFontSize() * 6.5f);
    const Cut& cut = session_.cut();
    const Clip* clip = nullptr;
    const Overlay* overlay = nullptr;
    for (const Clip& c : cut.clips) {
        if (c.id == selectedClip_) clip = &c;
    }
    for (const Overlay& o : cut.overlays) {
        if (o.id == selectedOverlay_) overlay = &o;
    }
    if (clip) {
        // The session may change under the reference during the call; copy first.
        const Clip copy = *clip;
        clipInspector(copy);
    } else if (overlay) {
        const Overlay copy = *overlay;
        overlayInspector(copy);
    } else if (const auto effect = std::find_if(cut.soundEffects.begin(), cut.soundEffects.end(), [&](const SoundEffect& s) { return s.id == selectedEffect_; });
               effect != cut.soundEffects.end()) {
        const SoundEffect copy = *effect;
        effectInspector(copy);
    } else if (const auto sound = std::find_if(cut.audioClips.begin(), cut.audioClips.end(), [&](const AudioClip& c) { return c.id == selectedSound_; });
               sound != cut.audioClips.end()) {
        const AudioClip copy = *sound;
        soundInspector(copy);
    } else {
        projectInspector();
    }
    ImGui::PopItemWidth();
    ImGui::End();
}

// --- export --------------------------------------------------------------------

void Editor::exportPanel() {
    ImGui::Begin("Export");
    exportBody();
    ImGui::End();
}

void Editor::exportBody() {
    const auto presets = outputPresets();
    if (ImGui::BeginTable("formats", 2, ImGuiTableFlags_SizingStretchSame)) {
        for (std::size_t i = 0; i < presets.size(); ++i) {
            ImGui::TableNextColumn();
            bool checked = exportPresets_[i];
            if (ImGui::Checkbox(std::string(presets[i].label).c_str(), &checked)) exportPresets_[i] = checked;
        }
        ImGui::EndTable();
    }
    ImGui::Checkbox("Draft quality (fast, for checking)", &exportDraft_);
    if (session_.project().cuts.size() > 1) {
        ImGui::Checkbox(std::format("Every cut ({}), not only \"{}\"", session_.project().cuts.size(), session_.cut().name).c_str(), &exportAllCuts_);
    }
    ImGui::Checkbox("Thumbnails", &exportThumbnail_);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Seven different ones from the video's best moments, each for YouTube,\nTikTok, Reels and Shorts, Instagram, and square.");
    ImGui::SameLine();
    if (ImGui::SmallButton("See and change...")) showThumbnails_ = true;
    const fs::path folder = exportFolder_.empty() ? defaultExportFolder() : exportFolder_;
    {
        // The end of a long path is the part that tells folders apart, and
        // the button after it must stay on screen: shorten it from the front.
        const std::string full = pathToUtf8(folder);
        const ImGuiStyle& style = ImGui::GetStyle();
        const float room = ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize("Change...").x - style.FramePadding.x * 2.0f -
                           style.ItemSpacing.x - ImGui::CalcTextSize("To: ").x;
        std::string shown = full;
        std::size_t cut = 0;
        while (cut < full.size() && ImGui::CalcTextSize(shown.c_str()).x > room) {
            // Step by whole UTF-8 characters.
            do ++cut;
            while (cut < full.size() && (static_cast<unsigned char>(full[cut]) & 0xC0) == 0x80);
            shown = "..." + full.substr(cut);
        }
        ImGui::TextDisabled("To: %s", shown.c_str());
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", full.c_str());
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Change...")) showDialog(DialogKind::ExportFolder);

    const bool empty = session_.cut().clips.empty();
    ImGui::BeginDisabled(empty);
    if (session_.project().muted.any()) {
        const MixMutes& muted = session_.project().muted;
        std::string parts;
        for (const auto& [label, on] : {std::pair{"music", muted.music}, std::pair{"game sound", muted.gameSound},
                                        std::pair{"effects", muted.effects}, std::pair{"your sounds", muted.sounds}}) {
            if (on) parts += (parts.empty() ? "" : ", ") + std::string(label);
        }
        ImGui::PushStyleColor(ImGuiCol_Text, kErrorColor);
        ImGui::TextWrapped("Muted, and left out of the export: %s", parts.c_str());
        ImGui::PopStyleColor();
        if (ImGui::Button("Hear everything again")) session_.setMuted({});
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Takes off every Mute and Only this in the Inspector.");
    }
    if (ImGui::Button("Export", ImVec2(ImGui::GetFontSize() * 8, 0))) {
        std::vector<OutputPreset> chosen;
        for (std::size_t i = 0; i < presets.size(); ++i) {
            if (exportPresets_[i]) chosen.push_back(presets[i]);
        }
        std::string error;
        if (exportAllCuts_ && session_.project().cuts.size() > 1) {
            for (const Cut& c : session_.project().cuts) {
                if (c.clips.empty()) continue;  // nothing to make yet
                if (error.empty()) error = exports_.add(session_.project(), c.id, chosen, folder, exportDraft_);
            }
        } else {
            error = exports_.add(session_.project(), session_.cut().id, chosen, folder, exportDraft_);
        }
        if (error.empty() && exportThumbnail_) error = exports_.addThumbnails(session_.project(), session_.cut().id, folder);
        if (!error.empty()) status(error, true);
    }
    ImGui::SameLine();
    if (ImGui::Button("Save this frame")) {
        // The frame under the playhead, at full size, in the format shown in the preview.
        const std::string error = exports_.addStill(session_.project(), session_.cut().id, preset(), frame_, folder);
        if (!error.empty()) status(error, true);
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Writes the frame under the playhead as a full-size PNG,\nin the format chosen above the preview. Good for posters and store pages.");
    ImGui::EndDisabled();
    if (exports_.busy()) {
        ImGui::SameLine();
        if (ImGui::Button("Cancel all")) exports_.cancelAll();
    } else if (!exports_.jobs().empty()) {
        ImGui::SameLine();
        if (ImGui::Button("Clear list")) exports_.clearFinished();
    }

    for (const ExportJob& job : exports_.jobs()) {
        ImGui::Separator();
        ImGui::TextUnformatted(job.label.c_str());
        ImGui::SameLine();
        switch (job.state) {
            case ExportJob::State::Waiting: ImGui::TextDisabled("waiting"); break;
            case ExportJob::State::Running: ImGui::TextDisabled("%d %%", static_cast<int>(job.progress * 100.0)); break;
            case ExportJob::State::Done: ImGui::TextColored(kOkColor, "done"); break;
            case ExportJob::State::Failed: ImGui::TextColored(kErrorColor, "failed"); break;
            case ExportJob::State::Canceled: ImGui::TextColored(kWarnColor, "canceled"); break;
        }
        if (job.state == ExportJob::State::Running) ImGui::ProgressBar(static_cast<float>(job.progress), ImVec2(-FLT_MIN, ImGui::GetFontSize() * 0.5f), "");
        ImGui::TextDisabled("%s", fileLabel(job.output).c_str());
        if (!job.message.empty() && job.state != ExportJob::State::Done) {
            ImGui::PushStyleColor(ImGuiCol_Text, job.state == ExportJob::State::Failed ? kErrorColor : kWarnColor);
            ImGui::TextWrapped("%s", job.message.c_str());
            ImGui::PopStyleColor();
        } else if (!job.warning.empty() && job.state == ExportJob::State::Done) {
            // Written, but not quite as made: say what was left out.
            ImGui::PushStyleColor(ImGuiCol_Text, kWarnColor);
            ImGui::TextWrapped("Note: %s", job.warning.c_str());
            ImGui::PopStyleColor();
        }
    }
}

// --- automatic edit -----------------------------------------------------------------

void Editor::makePanel() {
    const Project& project = session_.project();
    const bool spotlight = project.mode == ProjectMode::Spotlight;
    const bool devlog = project.mode == ProjectMode::DevLog;
    ImGui::Begin(spotlight ? "Character spotlight###Make" : devlog ? "Dev log###Make" : "Trailer###Make");
    const bool running = autoEdit_.running;
    modePicker();

    ImGui::SeparatorText("1. Footage and music");
    if (project.sources.empty()) {
        ImGui::TextWrapped(devlog ? "Drop your narrated recording, any gameplay, and a song on the window."
                                  : "Drop your gameplay captures and a song on the window.");
    } else {
        ImGui::Text("%d %s%s", static_cast<int>(project.sources.size()), devlog ? "video" : "capture",
                    project.sources.size() == 1 ? "" : "s");
        const char* noMusic = devlog ? "No music yet: drop a song for a bed under your voice." : "No music yet: drop a song for cuts on the beat.";
        ImGui::TextWrapped("%s", project.music.empty() ? noMusic : fileLabel(project.music).c_str());
    }
    if (ImGui::Button("Add footage...")) showDialog(DialogKind::AddFootage);
    ImGui::SameLine();
    if (ImGui::Button("Choose music...")) showDialog(DialogKind::ChooseMusic);
    if (!spotlight && !devlog && !project.sources.empty()) {
        ImGui::SameLine();
        footageMarksButton(project.sources.front().id);
        footageMarksSummary();
    }
    if (!project.music.empty()) moreMusicEditor();

    if (spotlight) {
        spotlightSetup();
        ImGui::SeparatorText("The spotlight");
    } else if (devlog) {
        devlogSetup();
        ImGui::SeparatorText("The dev log");
    } else {
        ImGui::SeparatorText("2. The edit");
        ImGui::BeginDisabled(running);
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::Combo("##kind", &autoProfile_, "Teaser (about 20 s)\0Trailer (about 60 s)\0Loop (about 12 s)\0");
        lengthControls();
        transitionControls(false);
        cameraControls(false);
        ImGui::EndDisabled();
    }
    if (running) {
        std::string stage;
        {
            const std::lock_guard lock(autoEdit_.mutex);
            stage = autoEdit_.stage;
        }
        ImGui::ProgressBar(static_cast<float>(autoEdit_.progress.load()), ImVec2(-FLT_MIN, 0), stage.c_str());
        if (ImGui::Button("Cancel")) autoEdit_.cancel = true;
    } else if (!project.sources.empty()) {
        const Cut& cut = session_.cut();
        if (spotlight && !spotlightReady()) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::TextWrapped("Add a move and mark a clip of it: the spotlight is made from those.");
            ImGui::PopStyleColor();
        } else if (cut.clips.empty()) {
            if (ImGui::Button(spotlight ? "Make the spotlight" : devlog ? "Make the dev log" : "Make the edit", ImVec2(-FLT_MIN, 0))) startAutoEdit(false);
        } else if (devlog) {
            ImGui::TextDisabled("%s, %d chapter%s", timecode(cut.totalFrames(), project.frameRate).c_str(), static_cast<int>(cut.chapters.size()),
                                cut.chapters.size() == 1 ? "" : "s");
            if (ImGui::Button("Make it again", ImVec2(-FLT_MIN, 0))) startAutoEdit(false);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("It is made again by itself when the dev log's settings change.");
        } else if (spotlight) {
            ImGui::TextDisabled("%d shots, %s%s", static_cast<int>(cut.clips.size()), timecode(cut.totalFrames(), project.frameRate).c_str(),
                                project.music.empty() ? "" : ", cut to the music");
            if (ImGui::Button("Make it again", ImVec2(-FLT_MIN, 0))) startAutoEdit(false);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("It is made again by itself when the moves change.");
        } else {
            ImGui::TextDisabled("%d shots%s", static_cast<int>(cut.clips.size()), project.music.empty() ? "" : ", cut to the music");
            if (!cutIsAutomatic()) {
                // Shots changed by hand hold the edit: say so for as long as it is true.
                const auto kept = std::count_if(cut.clips.begin(), cut.clips.end(), [](const Clip& clip) { return clip.locked; });
                ImGui::PushStyleColor(ImGuiCol_Text, kWarnColor);
                ImGui::TextWrapped("%s", kept > 0 ? std::format("{} shot{} changed by hand: settings wait for \"Make it again\".", kept, kept == 1 ? "" : "s").c_str()
                                                  : "Shots were changed, removed or moved by hand: settings wait for \"Make it again\".");
                ImGui::PopStyleColor();
                if (ImGui::Button("Make it again", ImVec2(-FLT_MIN, 0))) startAutoEdit(false);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Makes the edit again with the settings above. Shots you changed stay as they are.");
                if (ImGui::Button("Let go of my changes", ImVec2(-FLT_MIN, 0))) startAutoEdit(false, true);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Hands every shot back to the automatic edit and makes it again. Edit > Undo brings your shots back.");
            }
            if (ImGui::Button("Another version", ImVec2(-FLT_MIN, 0))) startAutoEdit(true);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Different shots, same rhythm. Edit > Undo brings the previous one back.");
        }
    }
    ImGui::BeginDisabled(running);
    hideHudCheckbox();
    ImGui::EndDisabled();
    for (const std::string& note : autoNotes_) {
        ImGui::PushStyleColor(ImGuiCol_Text, kWarnColor);
        ImGui::TextWrapped("%s", note.c_str());
        ImGui::PopStyleColor();
    }

    ImGui::SeparatorText("3. Export");
    exportBody();

    ImGui::Separator();
    if (ImGui::Button("Cards and text...", ImVec2(-FLT_MIN, 0))) showCards_ = true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("The opening card, the music credit, the text cards\nbetween shots and the end card.");
    if (ImGui::Button("Thumbnails...", ImVec2(-FLT_MIN, 0))) showThumbnails_ = true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Pictures for YouTube, TikTok, Reels, Shorts and Instagram,\nfrom the video's best moments.");
    if (ImGui::Button("Look and sound...", ImVec2(-FLT_MIN, 0))) showBrand_ = true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("For every project: logos, colors, fonts, card backgrounds,\nyour own impacts, risers and whooshes, calls to action.");
    if (ImGui::Button("Fine-tune in the full editor", ImVec2(-FLT_MIN, 0))) {
        fullEditor_ = true;
        layoutBuilt_ = false;
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Timeline, text, sounds, colors and fonts.\nView > Full editor switches back.");
    ImGui::End();
}


void Editor::hideHudCheckbox() {
    if (session_.project().mode == ProjectMode::Trailer) {
        ImGui::Checkbox("Fights only", &autoFightsOnly_);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Leaves out running and standing about. If there is not enough fighting for the\nwhole length, the video is made shorter. Parts you marked must-use still go in.");
        }
    }
    if (ImGui::Checkbox("Hide the game's HUD", &autoHideHud_)) {
        if (autoHideHud_) {
            // Look again, and show the result: the edit is made anew.
            hudLookedIn_.clear();
            if (!session_.project().sources.empty()) {
                if (cutIsAutomatic()) {
                    autoEditWanted_ = true;
                } else {
                    status("The HUD is looked for the next time the edit is generated.");
                }
            }
        } else {
            session_.clearHudFix();
            hudNote_.clear();
        }
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Health bars, scores and debug text that stay put while the game moves\nare found in the footage, then trimmed off or blurred. Unchecking shows them again.");
    }
    if (autoHideHud_ && !hudNote_.empty()) ImGui::TextDisabled("%s", hudNote_.c_str());
}

void Editor::recoverFromError(const std::string& what) {
    log::error("unexpected problem, recovered: {}", what);
    std::optional<std::string> backupError;
    // Whatever went wrong may go wrong again here: it must not end the program.
    try {
        backupError = session_.autosave();
        if (!backupError && !unsavedBackup_.empty()) backupError = session_.backupUnsaved(unsavedBackup_);
    } catch (const std::exception& e) {
        backupError = e.what();
    }
    if (backupError) log::error("the emergency backup failed: {}", *backupError);
    status("Something went wrong (" + what + "). Your work was backed up; save it soon. Details are in the log file.", true);
}

void Editor::lastRunCrashed(const std::filesystem::path& log) {
    log::warn("the last run ended unexpectedly; its log: {}", pathToUtf8(log));
    crashLog_ = log;
}

void Editor::startAutoEdit(bool newSeed, bool letGo) {
    if (autoEdit_.running) return;
    if (autoEdit_.worker.joinable()) autoEdit_.worker.join();
    pause();
    // A dev log's recording is no game: it has no HUD to hide. Patches that
    // an earlier trailer build put on every capture come off it.
    std::string recording;
    if (session_.project().mode == ProjectMode::DevLog && !session_.project().sources.empty()) {
        recording = session_.project().findSource(session_.project().devlog.recording) ? session_.project().devlog.recording
                                                                                        : session_.project().sources.front().id;
        const ProjectSource* own = session_.project().findSource(recording);
        const bool automatic = std::any_of(session_.project().sources.begin(), session_.project().sources.end(), [&](const ProjectSource& other) {
            return other.id != recording && other.trim == own->trim && other.covers == own->covers;
        });
        if ((own->trim.any() || !own->covers.empty()) && automatic) {
            session_.setSourceTrim(recording, {});
            session_.setSourceCovers(recording, {});
        }
    }
    autoEdit_.hudExcept = recording;
    editor::AutoEditJobOptions options;
    options.project = session_.project();
    options.cutIndex = session_.cutIndex();
    if (letGo && options.cutIndex < options.project.cuts.size()) {
        // The edit is made as if no shot had been changed by hand. The shots
        // themselves are let go of only when the new edit replaces them: one
        // step to undo, and nothing is lost if the edit is stopped or fails.
        Cut& free = options.project.cuts[options.cutIndex];
        for (Clip& clip : free.clips) clip.locked = false;
        free.handEdited = false;
    }
    options.profile = static_cast<editor::PacingProfile>(autoProfile_);
    options.bodySeconds = autoLength_;
    options.forcedBpm = autoBpm_;
    options.downbeatShift = autoBarShift_;
    options.masks = editor::maskPreset(static_cast<editor::MaskPreset>(autoMask_));
    if (const BrandConfig* b = brand()) {
        options.callouts = b->featureCallouts;
        std::error_code logoError;
        options.studioCard = autoStudioCard_ && fs::is_regular_file(b->studioLogo, logoError);
        options.noticeSeconds = autoNotice_ && b->hasNotice() ? b->noticeSeconds : 0.0;
    }
    // A new seed for "another version"; the project's own seed to repeat it.
    autoEdit_.seed = newSeed ? (SDL_GetPerformanceCounter() ^ (session_.project().seed * 0x9E3779B97F4A7C15ull)) % 1000000u + 1u
                             : session_.project().seed;
    options.seed = autoEdit_.seed;
    // Analyses are kept beside the project, or in the temporary folder for an unsaved one.
    options.cacheDir = session_.file().empty() ? fs::temp_directory_path() / "tbr_trailer_studio_cache"
                                               : session_.file().parent_path() / ".tbr_cache";
    options.progress = [this](double progress, const std::string& stage) {
        autoEdit_.progress = progress;
        {
            const std::lock_guard lock(autoEdit_.mutex);
            autoEdit_.stage = stage;
        }
        return !autoEdit_.cancel.load();
    };
    autoEdit_.cancel = false;
    autoEdit_.done = false;
    autoEdit_.progress = 0.0;
    autoEdit_.running = true;
    autoEdit_.sourcesAtStart = session_.project().sources;
    autoEdit_.musicAtStart = session_.project().music;
    autoEdit_.clipsAtStart = session_.cut().clips;
    autoEdit_.cutId = session_.cut().id;
    autoEdit_.modeAtStart = session_.project().mode;
    autoEdit_.spotlightAtStart = session_.project().spotlight;
    autoEdit_.devlogAtStart = session_.project().devlog;
    // The game's own interface is found and hidden as part of the edit,
    // once for each set of captures. Captures the user trimmed are left alone.
    std::vector<fs::path> lookForHud;
    autoEdit_.hud = {};
    autoEdit_.hudLooked.clear();
    if (autoHideHud_) {
        std::vector<fs::path> files;
        bool untouched = false;
        for (const ProjectSource& source : session_.project().sources) {
            if (source.id == recording) continue;
            files.push_back(source.file);
            untouched = untouched || (!source.trim.any() && source.covers.empty());
        }
        if (untouched && files != hudLookedIn_) lookForHud = autoEdit_.hudLooked = std::move(files);
    }
    autoEdit_.worker = std::thread([this, options = std::move(options), lookForHud = std::move(lookForHud)]() mutable {
        if (!lookForHud.empty()) {
            {
                const std::lock_guard lock(autoEdit_.mutex);
                autoEdit_.stage = "Looking for the game's HUD";
            }
            const analysis::HudDetectResult detected =
                analysis::detectHud(lookForHud, [this](double) { return !autoEdit_.cancel.load(); });
            // A capture that cannot be read is reported by the edit itself.
            if (detected.error.empty() && detected.suggestion.any()) {
                autoEdit_.hud = detected.suggestion;
                for (ProjectSource& source : options.project.sources) {
                    if (source.id == autoEdit_.hudExcept || source.trim.any() || !source.covers.empty()) continue;
                    source.trim = detected.suggestion.trim;
                    source.covers = detected.suggestion.covers;
                }
            }
        }
        autoEdit_.result = editor::runAutoEdit(options);
        autoEdit_.done = true;
    });
}

void Editor::finishAutoEdit() {
    if (!autoEdit_.running || !autoEdit_.done) return;
    autoEdit_.worker.join();
    autoEdit_.running = false;
    const editor::AutoEditJobResult& result = autoEdit_.result;
    if (!result.error.empty()) {
        if (result.error != "canceled") status(result.error, true);
        // The other openings would be made from an edit that failed or was stopped.
        openingsQueued_.clear();
        openingsMaking_ = false;
        return;
    }
    if (session_.cut().id != autoEdit_.cutId) {
        // Undo or redo brought another cut up meanwhile: the edit goes to the
        // cut it was made for, which is shown again; if that cut is gone, nowhere.
        const auto& cuts = session_.project().cuts;
        const auto made = std::find_if(cuts.begin(), cuts.end(), [&](const Cut& cut) { return cut.id == autoEdit_.cutId; });
        if (made == cuts.end()) {
            openingsQueued_.clear();
            openingsMaking_ = false;
            status("The cut the edit was made for is no longer there, so it was not applied.", true);
            return;
        }
        showCut(static_cast<std::size_t>(made - cuts.begin()));
    }
    // What the footage analysis skipped stays true even if the project changed meanwhile.
    for (const auto& [id, ranges] : result.skipped) skipped_[id] = ranges;
    if (session_.project().sources != autoEdit_.sourcesAtStart || session_.project().music != autoEdit_.musicAtStart ||
        session_.cut().clips != autoEdit_.clipsAtStart || session_.project().mode != autoEdit_.modeAtStart ||
        session_.project().spotlight != autoEdit_.spotlightAtStart || session_.project().devlog != autoEdit_.devlogAtStart) {
        // More footage or other music arrived meanwhile: make the edit again
        // with everything, without being asked. Hand-made timelines are not touched.
        if (cutIsAutomatic()) {
            autoEditWanted_ = true;
        } else {
            status("The project changed while the edit was being made; press Generate again.", true);
        }
        return;
    }
    if (!autoEdit_.hudLooked.empty()) hudLookedIn_ = autoEdit_.hudLooked;
    // A text or card of the user's taken out while the edit was being made stays out.
    Cut made = result.cut;
    std::erase_if(made.overlays, [&](const Overlay& overlay) {
        const auto& now = session_.cut().overlays;
        return overlay.locked && std::none_of(now.begin(), now.end(), [&](const Overlay& o) { return o.id == overlay.id; });
    });
    const int hudHidden = autoEdit_.hud.any() ? session_.applyHudFix(autoEdit_.hud.trim, autoEdit_.hud.covers, autoEdit_.hudExcept) : 0;
    // Text cards given other words meanwhile show the new ones.
    if (const BrandConfig* b = brand()) {
        for (std::size_t i = 0; i < b->featureCallouts.size(); ++i) {
            if (b->featureCallouts[i].empty()) continue;
            for (Overlay& overlay : made.overlays) {
                if (overlay.id == EditSession::textCardId(i) && !overlay.locked) overlay.text = b->featureCallouts[i];
            }
        }
    }
    if (!session_.applyAutoEdit(made, result.musicIn, autoEdit_.seed, result.musicPlan)) {
        status("The automatic edit could not be applied.", true);
        return;
    }
    autoNotes_ = result.notes;
    if (hudHidden > 0) hudNote_ = "HUD hidden: " + autoEdit_.hud.describe() + ".";
    autoFoundBpm_ = result.bpm;
    autoDropFrame_ = result.dropFrame;
    clearSelection();
    frame_ = 0;
    if (session_.project().mode == ProjectMode::Spotlight) {
        status(std::format("Spotlight made: {} shots, {}", result.cut.clips.size(), timecode(result.cut.totalFrames(), session_.project().frameRate)));
    } else if (session_.project().mode == ProjectMode::DevLog) {
        status(std::format("Dev log made: {}, {} chapter{}", timecode(result.cut.totalFrames(), session_.project().frameRate), result.cut.chapters.size(),
                           result.cut.chapters.size() == 1 ? "" : "s"));
    } else if (openingsMaking_ && openingsQueued_.empty()) {
        openingsMaking_ = false;
        status("Made openings B and C as cuts of their own. Choose between them in the cut list on the timeline.");
    } else {
        status("New edit made: " + std::to_string(result.cut.clips.size()) + " shots");
    }
    autoPlay_ = !showMarker_;  // show the result straight away, unless clips are being marked
}

void Editor::lengthControls() {
    bool noLimit = autoLength_ < 0.0f;
    if (ImGui::Checkbox("No limit on length", &noLimit)) autoLength_ = noLimit ? static_cast<float>(kNoLimit) : 0.0f;
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("The video runs for as long as there is footage worth showing: everything that is\nnot still, dark or marked never-use, or every fight with \"Fights only\".\nThe songs take turns, and come round again if the video outlasts them.\nExporting needs about 3 GB of memory for each hour of video.");
    }
    if (noLimit) return;
    float minutes = autoLength_;
    const int whole = static_cast<int>(std::lround(autoLength_));
    const std::string shown = autoLength_ <= 0.0f ? "usual for this kind" : whole < 60 ? std::format("{} s", whole) : std::format("{}:{:02} min", whole / 60, whole % 60);
    if (ImGui::SliderFloat("Length", &minutes, 0.0f, 1800.0f, shown.c_str(), ImGuiSliderFlags_Logarithmic)) {
        autoLength_ = std::round(std::clamp(minutes, 0.0f, static_cast<float>(kLongestEdit)));
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("All the way left: the usual length. Ctrl+click (Cmd on a Mac) to type any number of seconds, past the end of the slider too.\nExporting needs about 3 GB of memory for each hour of video.");
}

void Editor::cameraControls(bool full) {
    const auto width = [full] {
        if (!full) ImGui::SetNextItemWidth(-ImGui::GetFontSize() * 6.0f);
    };
    width();
    ImGui::Combo("Camera moves", &autoCamera_, "None\0Some shots\0Most shots\0");
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("The camera pushes in, pulls out, follows the hero up close or snaps in on a hit,\nin every shape, widescreen too. \"Most shots\" adds sweeps, step zooms and tilts.\nAny shot's own can be changed in the Inspector.");
    }
    width();
    ImGui::Combo("Shot effects", &autoEffects_, "None\0A few, on the hardest hits\0More, of every kind\0");
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Speed lines, a shockwave or glowing edges on the hardest hits. \"More\" adds old tape,\ncomic print and black and white with one color. Any shot's own can be changed in the Inspector.");
    }
}

void Editor::transitionControls(bool full) {
    if (full) ImGui::SeparatorText("Transitions");
    const auto width = [full] {
        if (!full) ImGui::SetNextItemWidth(-ImGui::GetFontSize() * 6.0f);
    };
    width();
    ImGui::Combo("Transitions", &autoTransitions_, "None (hard cuts only)\0A few\0Some\0Lots\0");
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("How many cuts get an effect. \"A few\" marks where the music starts a new section;\n"
                          "\"Lots\" puts one on most bar lines. Any shot's own can be changed in the Inspector.");
    }
    ImGui::BeginDisabled(autoTransitions_ == 0 && !autoTransitionAtDrop_);
    std::string styles;
    for (int i = 0; i < kTransitionStyleCount; ++i) styles.append(transitionStyleLabel(static_cast<TransitionStyle>(i))).push_back('\0');
    width();
    ImGui::Combo("Style", &autoTransitionStyle_, styles.c_str());
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Mixed: a bit of everything.  Punchy: whips, zooms and hits for action.\n"
                          "Smooth: dips, color flashes and wipes.  Glitchy: digital breakups and strobes.\n"
                          "Chosen by hand: only the ones you tick (in the full editor's Auto Edit tab).");
    }
    if (full) {
        if (autoTransitionStyle_ == static_cast<int>(TransitionStyle::Custom)) {
            ImGui::Indent();
            if (ImGui::BeginTable("##picks", 2)) {
                for (int i = 1; i < kTransitionTypeCount; ++i) {  // never Cut: that is no transition
                    const auto type = static_cast<TransitionType>(i);
                    ImGui::TableNextColumn();
                    bool on = (autoTransitionPick_ & transitionBit(type)) != 0;
                    if (ImGui::Checkbox(transitionLabel(type), &on)) {
                        autoTransitionPick_ = on ? autoTransitionPick_ | transitionBit(type) : autoTransitionPick_ & ~transitionBit(type);
                    }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", transitionHint(type));
                }
                ImGui::EndTable();
            }
            if (transitionPool(TransitionStyle::Custom, autoTransitionPick_).empty()) ImGui::TextColored(kWarnColor, "Tick at least one, or the edit has only hard cuts.");
            ImGui::Unindent();
        } else {
            std::string names;
            for (TransitionType type : transitionPool(static_cast<TransitionStyle>(autoTransitionStyle_), autoTransitionPick_)) {
                if (!names.empty()) names += ", ";
                names += transitionLabel(type);
            }
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::TextWrapped("Uses: %s", names.c_str());
            ImGui::PopStyleColor();
        }
        ImGui::SliderFloat("Speed", &autoTransitionLength_, 0.5f, 2.0f,
                           autoTransitionLength_ < 0.9f ? "snappier (%.1fx)" : autoTransitionLength_ > 1.1f ? "slower (%.1fx)" : "usual (%.1fx)", ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("How long each transition lasts, times its usual length.");
        ImGui::Checkbox("Sound with each transition", &autoTransitionSounds_);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("A whoosh or an impact under each one, from your brand's sounds\n(Look and sound) or the built-in ones.");
    }
    ImGui::EndDisabled();
    if (full) {
        ImGui::Checkbox("A big one where the montage starts", &autoTransitionAtDrop_);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The edit's biggest moment, where the shots get fast, arrives with\nthe boldest transition of the style, even when the amount is None.");
    }
}

void Editor::autoEditPanel() {
    ImGui::Begin("Auto Edit");
    modePicker();
    const bool spotlight = session_.project().mode == ProjectMode::Spotlight;
    ImGui::PushItemWidth(-ImGui::GetFontSize() * 6.5f);
    const bool running = autoEdit_.running;
    const bool noFootage = session_.project().sources.empty();
    ImGui::BeginDisabled(running);
    if (spotlight) {
        ImGui::TextDisabled("The character and moves are in the Spotlight tab.");
    } else if (session_.project().mode == ProjectMode::DevLog) {
        ImGui::TextDisabled("The recording, chapters and polish are in the Dev log tab.");
    } else {
        ImGui::Combo("Kind", &autoProfile_, "Teaser (about 20 s)\0Trailer (about 60 s)\0Loop (about 12 s)\0");
        lengthControls();
        if (!noFootage) {
            footageMarksButton(session_.project().sources.front().id);
            footageMarksSummary();
        }
        if (autoProfile_ != 1) {
            // Short videos are kept or swiped away in their first two seconds.
            ImGui::Checkbox("Open on the strongest moment", &autoHook_);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("The hook: the video starts on the hardest hit in all your footage, a third of a second in,\nbecause viewers of short videos decide in the first two seconds whether to keep watching.");
            }
            if (autoHook_) {
                ImGui::Combo("Opening", &autoOpening_, "The strongest moment\0The second strongest\0The third strongest\0");
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Which moment the video opens on. Each cut keeps its own.");
                ImGui::InputTextWithHint("Hook words", "none (for example: THIS BOSS HAS NO MERCY)", &autoHookText_);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Shown large at the top for the first two seconds. Leave empty for none.");
                const bool room = session_.project().cuts.size() + 2 <= kMaxCuts;
                ImGui::BeginDisabled(!room || noFootage || !openingsQueued_.empty() || session_.cut().clips.empty());
                if (ImGui::Button("Make all three openings to compare")) {
                    // This cut becomes opening A; B and C are made as cuts of their own.
                    autoOpening_ = 0;
                    openingsQueued_ = {1, 2};
                    openingsMaking_ = true;
                }
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                    ImGui::SetTooltip("Makes two more cuts of this edit, each opening on a different moment (B and C).\nExport all three, post them, and keep the one that holds viewers best.");
                }
            }
        }
    }
    ImGui::Combo("Not action", &autoMask_, "Nothing\0Bars at top and bottom\0The four corners\0");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Parts of the screen to disregard when judging how much is happening,\nso health bars and timers do not count as action.");
    hideHudCheckbox();
    ImGui::Checkbox("Open with the studio card", &autoStudioCard_);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Trailers start with the studio's logo for about two seconds, cutting to gameplay on the beat.");
    ImGui::Checkbox("Open with the content notice", &autoNotice_);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Before the studio card: the notice and rating picture from the Brand tab (Content notice).");
    if (autoNotice_ && brand_.ok() && !brand_.config->hasNotice()) {
        ImGui::Indent();
        ImGui::TextDisabled("No notice yet: write one in the Brand tab.");
        ImGui::Unindent();
    }
    ImGui::SliderFloat("Tempo", &autoBpm_, 0.0f, 220.0f, autoBpm_ <= 0.0f ? "detect from the music" : "%.1f BPM");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Leave on \"detect\" unless cuts land off the beat. Ctrl+click to type a value.");
    // Tap along with the music to set the tempo; halve or double what is there.
    if (ImGui::Button("Tap")) {
        const double now = static_cast<double>(SDL_GetTicksNS()) / 1e9;
        // A pause of more than two seconds starts a new count.
        if (!tempoTaps_.empty() && now - tempoTaps_.back() > 2.0) tempoTaps_.clear();
        tempoTaps_.push_back(now);
        if (tempoTaps_.size() > 12) tempoTaps_.erase(tempoTaps_.begin());
        if (const double tapped = analysis::tempoFromTaps(tempoTaps_); tapped > 0.0) autoBpm_ = static_cast<float>(std::clamp(tapped, 30.0, 220.0));
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Play the music and click here on each beat, four times or more.");
    const double shownBpm = autoBpm_ > 0.0f ? static_cast<double>(autoBpm_) : autoFoundBpm_;
    ImGui::SameLine();
    ImGui::BeginDisabled(shownBpm < 60.0);
    if (ImGui::Button("Half")) autoBpm_ = static_cast<float>(shownBpm / 2.0);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Half the tempo: fewer, longer shots.");
    ImGui::SameLine();
    ImGui::BeginDisabled(shownBpm <= 0.0 || shownBpm > 110.0);
    if (ImGui::Button("Double")) autoBpm_ = static_cast<float>(shownBpm * 2.0);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Twice the tempo: more, shorter shots.");
    if (autoBpm_ > 0.0f) {
        ImGui::SameLine();
        if (ImGui::Button("Detect")) autoBpm_ = 0.0f, tempoTaps_.clear();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Go back to finding the tempo from the music.");
    }
    ImGui::Combo("Bars start", &autoBarShift_, "Where the program hears them\0One beat later\0Two beats later\0Three beats later\0");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Change this if cuts are on the beat but the big moments\n(the title, section changes) land on the wrong beat of the bar.");
    if (session_.project().mode == ProjectMode::Trailer && autoProfile_ != 2 && !session_.project().music.empty()) {
        // The music's big moment: the fast part of the edit starts on it.
        const Rate dropRate = session_.project().frameRate;
        if (autoDrop_ >= 0.0) {
            ImGui::Text("Big moment: %s into the music (set by you)", timecode(dropRate.indexAt(Time::fromSecondsRounded(autoDrop_)), dropRate).c_str());
        } else if (autoDropFrame_ >= 0) {
            ImGui::Text("Big moment: found in the music, at %s of the edit", timecode(autoDropFrame_, dropRate).c_str());
        } else {
            ImGui::TextDisabled("Big moment: found from the music, when it has one");
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Where the music kicks in (its drop). The edit builds up to it and the fast\npart starts exactly there. The program looks for it; if it picks the wrong\nplace, move the playhead to the right one and click \"Set at the playhead\".");
        }
        const bool inBody = frame_ > 0 && frame_ < session_.cut().bodyFrames();
        ImGui::BeginDisabled(!inBody);
        if (ImGui::Button("Set at the playhead")) {
            autoDrop_ = session_.project().musicIn.seconds() + static_cast<double>(frame_) / dropRate.perSecond();
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip("Play the edit, stop where the music kicks in, and click here.\nThe edit is made again with its fast part starting at that moment of the song.");
        }
        if (autoDrop_ >= 0.0) {
            ImGui::SameLine();
            if (ImGui::Button("Find it for me")) autoDrop_ = -1.0;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Go back to letting the program find the big moment.");
        }
    }
    if (session_.project().mode == ProjectMode::Trailer) {
        ImGui::Combo("Impact frames", &autoImpacts_, "None\0A few, on the hardest hits\0More\0");
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("On a hard hit the picture freezes for a moment, punched in, shaken and flashed,\nwith a heavy impact sound, then snaps back up to speed: the hit lands harder.\nAny shot can have one or lose it in the Inspector (\"Freeze on the hit\").");
        }
        transitionControls(true);
        ImGui::SeparatorText("Camera and effects");
        cameraControls(true);
    }
    ImGui::EndDisabled();

    if (running) {
        std::string stage;
        {
            const std::lock_guard lock(autoEdit_.mutex);
            stage = autoEdit_.stage;
        }
        ImGui::ProgressBar(static_cast<float>(autoEdit_.progress.load()), ImVec2(-FLT_MIN, 0), stage.c_str());
        if (ImGui::Button("Cancel")) autoEdit_.cancel = true;
    } else {
        ImGui::BeginDisabled(noFootage);
        const bool hasCut = !session_.cut().clips.empty();
        if (ImGui::Button(hasCut ? "Generate again" : "Generate", ImVec2(ImGui::GetFontSize() * 9, 0))) startAutoEdit(false);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Builds the edit from the footage and the music.\nLocked clips and texts stay where they are.");
        ImGui::SameLine();
        if (ImGui::Button("Another version")) startAutoEdit(true);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The same rhythm with different shots. Undo brings the previous version back.");
        ImGui::EndDisabled();
        if (noFootage) {
            ImGui::TextDisabled("Drop gameplay captures and a music file on the window first.");
        } else {
            ImGui::TextDisabled("%d captures, %s", static_cast<int>(session_.project().sources.size()),
                                session_.project().music.empty() ? "no music (even 120 BPM pulse)" : fileLabel(session_.project().music).c_str());
            if (autoFoundBpm_ > 0.0) ImGui::TextDisabled("Tempo found: %.1f BPM. Version %llu.", autoFoundBpm_, static_cast<unsigned long long>(session_.project().seed));
        }
    }
    for (const std::string& note : autoNotes_) {
        ImGui::PushStyleColor(ImGuiCol_Text, kWarnColor);
        ImGui::TextWrapped("%s", note.c_str());
        ImGui::PopStyleColor();
    }
    ImGui::PopItemWidth();
    ImGui::End();
}

// --- chrome ----------------------------------------------------------------------

void Editor::shortcutsWindow() {
    if (!showShortcuts_) return;
    ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 36, ImGui::GetFontSize() * 30), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Shortcuts", &showShortcuts_)) {
        static const char* const rows[][2] = {
            {"Space", "Play or pause"},
            {"Left / Right", "One frame back or forward (with Shift: ten)"},
            {"Up / Down", "Jump to the previous or next cut"},
            {"Home / End", "Go to the start or the end"},
            {"Delete", "Remove the selected shot or text"},
            {"Ctrl Z / Ctrl Shift Z", "Undo / redo"},
            {"Ctrl S / Ctrl O", "Save / open a project"},
            {"+ / -", "Zoom the timeline in or out at the playhead"},
            {"\\", "Show the whole timeline"},
            {"Alt or Ctrl + mouse wheel", "Zoom the timeline at the pointer"},
            {"Mouse wheel on the timeline", "Scroll along it when zoomed in"},
            {"Middle or right drag on the timeline", "Slide it sideways"},
            {"Drag a text on the timeline", "Move it; drag an end to change its length (Shift: no sticking to cuts)"},
            {"Drag the end of a shot", "Make it longer or shorter"},
            {"Ctrl (Cmd) + mouse wheel on the picture", "Zoom in on the picture; drag to move, double-click to see it all"},
            {"Ctrl + / Ctrl - / Ctrl 0", "Larger, smaller or normal text everywhere"},
            {"I / O in a marking window", "Mark where a part starts / ends"},
            {"N / M / A in Mark footage", "The marked part is never used / must be used / allowed"},
            {"Ctrl click on a slider", "Type an exact value"},
            {"F1", "Show or hide this list"},
        };
        if (ImGui::BeginTable("shortcuts", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) {
            for (const auto& row : rows) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(row[0]);
                ImGui::TableNextColumn();
                ImGui::TextDisabled("%s", row[1]);
            }
            ImGui::EndTable();
        }
    }
    ImGui::End();
}

void Editor::checksWindow() {
    if (!showChecks_) return;
    ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 55, ImGui::GetFontSize() * 30), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("System Check", &showChecks_)) {
        if (ImGui::SmallButton("Run again")) checks_ = runSystemChecks({options_.root, options_.brandFile});
        if (ImGui::BeginTable("checks", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable)) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 3);
            ImGui::TableSetupColumn("Area", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 6);
            ImGui::TableSetupColumn("Item", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 16);
            ImGui::TableSetupColumn("Detail");
            ImGui::TableHeadersRow();
            for (const Check& check : checks_) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                switch (check.status) {
                    case CheckStatus::Ok: ImGui::TextColored(kOkColor, "ok"); break;
                    case CheckStatus::Warning: ImGui::TextColored(kWarnColor, "warn"); break;
                    case CheckStatus::Failed: ImGui::TextColored(kErrorColor, "FAIL"); break;
                }
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(check.group.c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(check.name.c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(check.detail.c_str());
            }
            ImGui::EndTable();
        }
    }
    ImGui::End();
}

void Editor::menuBar(const char* rendererName, bool& quit) {
    (void)quit;
    if (!ImGui::BeginMainMenuBar()) return;
    if (ImGui::BeginMenu("File")) {
        if (ImGui::MenuItem("New project")) {
            unlessUnsaved("start a new project", [this] { startNewProject(); });
        }
        if (ImGui::MenuItem("Open...", "Ctrl+O")) showDialog(DialogKind::OpenProject);
        {
            // The projects opened or saved last, newest first; ones that have gone are left out.
            std::error_code ec;
            std::vector<fs::path> existing;
            for (const fs::path& file : recentProjects_) {
                if (fs::is_regular_file(file, ec)) existing.push_back(file);
            }
            if (ImGui::BeginMenu("Open recent", !existing.empty())) {
                for (std::size_t i = 0; i < existing.size(); ++i) {
                    const fs::path& file = existing[i];
                    ImGui::PushID(static_cast<int>(i));
                    if (ImGui::MenuItem(pathToUtf8(file.stem()).c_str(), nullptr, file == session_.file())) {
                        unlessUnsaved("open " + fileLabel(file), [this, file] { openProject(file, true); });
                    }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", pathToUtf8(file).c_str());
                    ImGui::PopID();
                }
                ImGui::Separator();
                if (ImGui::MenuItem("Clear this list")) recentProjects_.clear();
                ImGui::EndMenu();
            }
        }
        if (ImGui::MenuItem("Save", "Ctrl+S")) saveOrAsk();
        if (ImGui::MenuItem("Save as...")) showDialog(DialogKind::SaveProject);
        ImGui::Separator();
        ImGui::MenuItem("Use the built-in file window", nullptr, &builtInFiles_);
        if (ImGui::MenuItem("Show log files")) {
            // Each run of the program and each export keeps a log here, which
            // is what to send along when something went wrong.
            const fs::path folder = logFolder();
            if (folder.empty() || !SDL_OpenURL(fileUrl(folder).c_str())) {
                status("The log files are in " + (folder.empty() ? std::string("no folder (the system has none for settings)")
                                                                    : pathToUtf8(folder)), folder.empty());
            } else {
                status("Opened the log folder: " + pathToUtf8(folder), false);
            }
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Quit", "Ctrl+Q")) wantQuit_ = true;
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Edit")) {
        const std::string undo = session_.canUndo() ? "Undo " + session_.undoLabel() : "Undo";
        const std::string redo = session_.canRedo() ? "Redo " + session_.redoLabel() : "Redo";
        if (ImGui::MenuItem(undo.c_str(), "Ctrl+Z", false, session_.canUndo())) undoOrRedo(false);
        if (ImGui::MenuItem(redo.c_str(), "Ctrl+Shift+Z", false, session_.canRedo())) undoOrRedo(true);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Footage")) {
        if (ImGui::MenuItem("Add footage...")) showDialog(DialogKind::AddFootage);
        if (ImGui::MenuItem("Choose music...")) showDialog(DialogKind::ChooseMusic);
        if (ImGui::MenuItem("Find missing files...")) showDialog(DialogKind::RelinkFolder);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("View")) {
        {
            const std::int64_t total = std::max<std::int64_t>(session_.cut().totalFrames(), 1);
            const double at = timelineView_.fractionOf(static_cast<double>(frame_), total);
            const double pivot = at >= 0.0 && at <= 1.0 ? at : 0.5;
            if (ImGui::MenuItem("Zoom in on the timeline", "+")) timelineView_.zoomAround(pivot, 1.5, total);
            if (ImGui::MenuItem("Zoom out of the timeline", "-", false, timelineView_.zoom > 1.0)) timelineView_.zoomAround(pivot, 1.0 / 1.5, total);
            if (ImGui::MenuItem("Show the whole timeline", "\\", false, timelineView_.zoom > 1.0)) timelineView_.fit();
            if (ImGui::MenuItem("Show the whole picture", nullptr, false, previewZoom_ > 1.0f)) previewZoom_ = 1.0f;
            ImGui::Separator();
            if (ImGui::MenuItem("Larger text", "Ctrl +", false, interfaceZoom_ < 2.0f)) setInterfaceZoom(interfaceZoom_ + 0.1f);
            if (ImGui::MenuItem("Smaller text", "Ctrl -", false, interfaceZoom_ > 0.7f)) setInterfaceZoom(interfaceZoom_ - 0.1f);
            if (ImGui::MenuItem("Normal text size", "Ctrl 0", false, interfaceZoom_ != 1.0f)) setInterfaceZoom(1.0f);
            ImGui::Separator();
        }
        if (ImGui::MenuItem("Full editor (timeline, inspector, brand)", nullptr, fullEditor_)) {
            fullEditor_ = !fullEditor_;
            layoutBuilt_ = false;
        }
        ImGui::MenuItem("Cards and text...", nullptr, &showCards_);
        ImGui::MenuItem("Thumbnails...", nullptr, &showThumbnails_);
        if (ImGui::MenuItem("Reset layout")) layoutBuilt_ = false;
        ImGui::MenuItem("System check", nullptr, &showChecks_);
        ImGui::MenuItem("Keyboard and mouse shortcuts", "F1", &showShortcuts_);
        ImGui::EndMenu();
    }
    // Right side: the latest message for a few seconds, then version and GPU.
    std::string right = std::string("TBR Trailer Studio ") + kVersionString + "  |  " + rendererName;
    const bool showStatus = !statusText_.empty() && SDL_GetTicks() - statusTicks_ < (statusIsError_ ? 12000u : 4000u);
    if (showStatus) right = statusText_;
    const float width = ImGui::CalcTextSize(right.c_str()).x;
    ImGui::SameLine(std::max(ImGui::GetCursorPosX() + ImGui::GetFontSize(), ImGui::GetWindowWidth() - width - ImGui::GetStyle().WindowPadding.x * 2.0f));
    if (showStatus) {
        ImGui::TextColored(statusIsError_ ? kErrorColor : kOkColor, "%s", right.c_str());
    } else {
        ImGui::TextDisabled("%s", right.c_str());
    }
    ImGui::EndMainMenuBar();
}

void Editor::shortcuts() {
    const ImGuiIO& io = ImGui::GetIO();
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Q)) wantQuit_ = true;
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_S)) saveOrAsk();
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_O)) showDialog(DialogKind::OpenProject);
    if (ImGui::IsKeyPressed(ImGuiKey_F1, false)) showShortcuts_ = !showShortcuts_;
    if (io.WantTextInput || fileBrowser_.isOpen()) return;  // typing in a text box, or choosing a file: leave the rest alone
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z) || ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Y)) {
        undoOrRedo(true);
    } else if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Z)) {
        undoOrRedo(false);
    }
    if (markerFocused_) return;  // the marking window has Space, the arrows, I and O
    if (ImGui::IsKeyPressed(ImGuiKey_Space, false)) {
        if (playing_) {
            pause();
        } else {
            play();
        }
    }
    {
        // + and - zoom the timeline around the playhead; \ shows all of it.
        // With Ctrl held they change the size of the interface's text instead.
        const bool plus = ImGui::IsKeyPressed(ImGuiKey_Equal) || ImGui::IsKeyPressed(ImGuiKey_KeypadAdd);
        const bool minus = ImGui::IsKeyPressed(ImGuiKey_Minus) || ImGui::IsKeyPressed(ImGuiKey_KeypadSubtract);
        const std::int64_t total = std::max<std::int64_t>(session_.cut().totalFrames(), 1);
        const double at = timelineView_.fractionOf(static_cast<double>(frame_), total);
        const double pivot = at >= 0.0 && at <= 1.0 ? at : 0.5;
        if (io.KeyCtrl) {
            if (plus) setInterfaceZoom(interfaceZoom_ + 0.1f);
            if (minus) setInterfaceZoom(interfaceZoom_ - 0.1f);
            if (ImGui::IsKeyPressed(ImGuiKey_0) || ImGui::IsKeyPressed(ImGuiKey_Keypad0)) setInterfaceZoom(1.0f);
        } else {
            if (plus) timelineView_.zoomAround(pivot, 1.5, total);
            if (minus) timelineView_.zoomAround(pivot, 1.0 / 1.5, total);
            if (ImGui::IsKeyPressed(ImGuiKey_Backslash)) timelineView_.fit();
        }
    }
    if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) seek(frame_ - (io.KeyShift ? 10 : 1));
    if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) seek(frame_ + (io.KeyShift ? 10 : 1));
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow) || ImGui::IsKeyPressed(ImGuiKey_DownArrow)) {
        // Up and Down step from cut to cut, selecting the shot arrived at.
        const bool forward = ImGui::IsKeyPressed(ImGuiKey_DownArrow);
        const Clip* target = nullptr;
        for (const Clip& clip : session_.cut().clips) {
            if (forward ? clip.timelineFrame > frame_ : clip.timelineFrame < frame_) {
                target = &clip;
                if (forward) break;
            }
        }
        if (target) {
            seek(target->timelineFrame);
            selectedClip_ = target->id;
            selectedOverlay_.clear();
            selectedEndCard_ = false;
        }
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Home)) seek(0);
    if (ImGui::IsKeyPressed(ImGuiKey_End)) seek(totalFrames_ - 1);
    if (ImGui::IsKeyPressed(ImGuiKey_Delete) && !selectedClip_.empty()) {
        session_.removeClip(selectedClip_);
        selectedClip_.clear();
    } else if (ImGui::IsKeyPressed(ImGuiKey_Delete) && !selectedOverlay_.empty()) {
        session_.removeOverlay(selectedOverlay_);
        selectedOverlay_.clear();
    } else if (ImGui::IsKeyPressed(ImGuiKey_Delete) && !selectedEffect_.empty()) {
        session_.removeSoundEffect(selectedEffect_);
        selectedEffect_.clear();
    } else if (ImGui::IsKeyPressed(ImGuiKey_Delete) && !selectedSound_.empty()) {
        session_.removeAudioClip(selectedSound_);
        selectedSound_.clear();
    }
}

void Editor::popups(bool& quit) {
    fileBrowser_.draw();
    if (quitAfterSave_) quit = true;
    if (offerUnsaved_) ImGui::OpenPopup("Recover the project you had not saved?");
    if (ImGui::BeginPopupModal("Recover the project you had not saved?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("The program closed last time before a new project was saved.");
        ImGui::TextUnformatted("A backup of it was kept.");
        ImGui::Spacing();
        if (ImGui::Button("Recover it")) {
            offerUnsaved_ = false;
            pause();
            if (auto error = session_.openUnsaved(unsavedBackup_)) {
                status("The backup cannot be opened: " + *error, true);
                reopenLastProject();
            } else {
                forgetProjectState();
                status("Recovered the project you had not saved. Save it to keep it.");
            }
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Discard it")) {
            offerUnsaved_ = false;
            dropUnsavedBackup();
            reopenLastProject();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    // After a crash: say so once, and where its details are (after any recovery question).
    if (!crashLog_.empty() && !offerUnsaved_ && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) ImGui::OpenPopup("The program closed unexpectedly");
    if (ImGui::BeginPopupModal("The program closed unexpectedly", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("TBR Trailer Studio closed unexpectedly last time. Sorry about that.");
        ImGui::TextUnformatted("Automatic backups of your work are offered when you open a project.");
        ImGui::Spacing();
        ImGui::TextUnformatted("What happened was written to this file. Please send it to the developers:");
        ImGui::TextDisabled("%s", pathToUtf8(crashLog_).c_str());
        ImGui::Spacing();
        if (ImGui::Button("Show the file")) {
            if (!SDL_OpenURL(fileUrl(crashLog_.parent_path()).c_str())) status("The logs folder could not be opened.", true);
        }
        ImGui::SameLine();
        if (ImGui::Button("Copy its location")) ImGui::SetClipboardText(pathToUtf8(crashLog_).c_str());
        ImGui::SameLine();
        if (ImGui::Button("OK")) {
            crashLog_.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    // Changes that would be lost by opening or starting another project.
    if (afterDiscard_) ImGui::OpenPopup("Unsaved changes");
    if (ImGui::BeginPopupModal("Unsaved changes", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("The project has changes that are not saved.");
        ImGui::Text("Save them before you %s?", discardWhat_.c_str());
        ImGui::Spacing();
        if (ImGui::Button(session_.file().empty() ? "Save as..." : "Save")) {
            saveThen(std::exchange(afterDiscard_, {}));
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Don't save")) {
            session_.discardAutosave();
            std::exchange(afterDiscard_, {})();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            afterDiscard_ = {};
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    if (wantQuit_) {
        wantQuit_ = false;
        if (session_.modified() || exports_.busy()) {
            confirmQuit_ = true;
        } else {
            quit = true;
        }
    }
    if (confirmQuit_) ImGui::OpenPopup("Quit?");
    if (ImGui::BeginPopupModal("Quit?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (exports_.busy()) ImGui::TextUnformatted("An export is still running and will be canceled.");
        if (session_.modified()) ImGui::TextUnformatted("The project has changes that are not saved.");
        ImGui::Spacing();
        if (session_.modified() && ImGui::Button(session_.file().empty() ? "Save as... and quit" : "Save and quit")) {
            saveThen([this] { quitAfterSave_ = true; });
            confirmQuit_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Quit without saving")) {
            if (session_.file().empty()) dropUnsavedBackup();
            else session_.discardAutosave();
            quit = true;
            confirmQuit_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) {
            confirmQuit_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (!recoverFile_.empty()) ImGui::OpenPopup("Recover unsaved work?");
    if (ImGui::BeginPopupModal("Recover unsaved work?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextWrapped("%s", ("An automatic backup of " + fileLabel(recoverFile_) + " is newer than the file itself. "
                                  "The program probably closed before the last changes were saved.").c_str());
        ImGui::Spacing();
        if (ImGui::Button("Open the backup")) {
            const fs::path file = recoverFile_, backup = recoverAutosave_;
            recoverFile_.clear();
            pause();
            if (auto error = session_.openRecovered(file, backup)) {
                status(*error, true);
            } else {
                forgetProjectState();
                rememberRecent(file);
                status("Recovered unsaved changes to " + fileLabel(file) + ". Save to keep them.");
            }
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Open the saved file")) {
            const fs::path file = recoverFile_;
            const fs::path declined = recoverAutosave_;
            recoverFile_.clear();
            openProject(file, false);
            // Declined: not to be offered at every start. But only once the
            // saved file has opened: if it is damaged, the backup is the only copy.
            std::error_code backupError;
            if (!session_.file().empty() && fs::equivalent(session_.file(), file, backupError) && !backupError) fs::remove(declined, backupError);
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

EditChoices Editor::shownChoices() const {
    return {autoProfile_, static_cast<double>(autoLength_), autoMask_, static_cast<double>(autoBpm_), autoBarShift_, autoStudioCard_, autoHideHud_, autoNotice_,
            autoTransitions_, autoTransitionStyle_, autoTransitionPick_, static_cast<double>(autoTransitionLength_),
            autoTransitionSounds_, autoTransitionAtDrop_, autoImpacts_, autoDrop_, autoHook_, autoHookText_, autoOpening_, autoFightsOnly_, autoSongSeconds_, autoCamera_, autoEffects_};
}

void Editor::frame(const char* rendererName, bool& quit) {
    handleDialogResults();
    // The edit's settings live in the project: a new or another project, or
    // an undo, shows its own. What the controls change is written back below.
    if (const EditChoices& kept = session_.project().edit; kept != choicesShown_) {
        autoProfile_ = kept.kind;
        autoLength_ = static_cast<float>(kept.seconds);
        autoMask_ = kept.ignoreHud;
        autoBpm_ = static_cast<float>(kept.bpm);
        autoBarShift_ = kept.barShift;
        autoStudioCard_ = kept.studioCard;
        autoHideHud_ = kept.hideHud;
        autoNotice_ = kept.notice;
        autoTransitions_ = kept.transitions;
        autoTransitionStyle_ = kept.transitionStyle;
        autoTransitionPick_ = kept.transitionPick;
        autoTransitionLength_ = static_cast<float>(kept.transitionLength);
        autoTransitionSounds_ = kept.transitionSounds;
        autoTransitionAtDrop_ = kept.transitionAtDrop;
        autoDrop_ = kept.drop;
        autoImpacts_ = kept.impacts;
        autoHook_ = kept.hook;
        autoHookText_ = kept.hookText;
        autoOpening_ = kept.opening;
        autoFightsOnly_ = kept.fightsOnly;
        autoSongSeconds_ = kept.songSeconds;
        autoCamera_ = kept.camera;
        autoEffects_ = kept.effects;
        choicesShown_ = shownChoices();
    }
    // Letting go of a control ends its undo step.
    if (!ImGui::IsAnyItemActive()) session_.endGesture();
    finishAutoEdit();
    // The other openings of a short video, one cut at a time: a copy of the
    // cut shown, then its own edit with the next strongest moment first.
    if (!openingsQueued_.empty() && !autoEdit_.running && !autoEditWanted_ && !choicesRemake_ && !ImGui::IsAnyItemActive()) {
        const int opening = openingsQueued_.front();
        openingsQueued_.erase(openingsQueued_.begin());
        // "Teaser" gives "Teaser B" and "Teaser C"; made from "Teaser B", C is still "Teaser C".
        std::string base = session_.cut().name;
        if (base.size() > 2 && base[base.size() - 2] == ' ' && (base.back() == 'B' || base.back() == 'C')) base.resize(base.size() - 2);
        pause();
        if (session_.addCut(base + (opening == 1 ? " B" : " C"), true).empty()) {
            openingsQueued_.clear();
            openingsMaking_ = false;
            status(std::format("A project can hold {} cuts at most.", kMaxCuts), true);
        } else {
            EditChoices choices = session_.project().edit;
            choices.opening = opening;
            session_.setEditChoices(choices, false);
            clearSelection();
            frame_ = 0;
            autoEditWanted_ = true;
        }
    }
    if (autoEditWanted_ && !autoEdit_.running) {
        autoEditWanted_ = false;
        if (!session_.project().sources.empty() && spotlightReady()) {
            startAutoEdit(false);
            status("Finding the action in your footage and cutting it to the music...");
        }
    }
    exports_.update();
    thumbnailWork();
    // Checked a few times a second; written only when something changed.
    if (SDL_GetTicks() - lastPreferencesTicks_ > 300) {
        lastPreferencesTicks_ = SDL_GetTicks();
        if (!ImGui::IsAnyMouseDown()) rememberPreferences();
    }
    if (SDL_GetTicks() - lastAutosaveTicks_ > 30000) {
        lastAutosaveTicks_ = SDL_GetTicks();
        if (auto error = session_.autosave()) status("Automatic backup failed: " + *error, true);
        if (!unsavedBackup_.empty() && !offerUnsaved_) {
            if (auto error = session_.backupUnsaved(unsavedBackup_)) status("Automatic backup failed: " + *error, true);
        }
    }

    menuBar(rendererName, quit);
    shortcuts();

    const ImGuiID dockspace = ImGui::DockSpaceOverViewport(0, ImGui::GetMainViewport());
    if (!layoutBuilt_) {
        layoutBuilt_ = true;
        ImGui::DockBuilderRemoveNode(dockspace);
        ImGui::DockBuilderAddNode(dockspace, ImGuiDockNodeFlags_DockSpace);
        ImGui::DockBuilderSetNodeSize(dockspace, ImGui::GetMainViewport()->WorkSize);
        ImGuiID center = dockspace;
        if (fullEditor_) {
            const ImGuiID right = ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, 0.26f, nullptr, &center);
            const ImGuiID bottom = ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, 0.24f, nullptr, &center);
            ImGuiID rightTop = right;
            const ImGuiID rightBottom = ImGui::DockBuilderSplitNode(rightTop, ImGuiDir_Down, 0.36f, nullptr, &rightTop);
            ImGui::DockBuilderDockWindow("Preview", center);
            ImGui::DockBuilderDockWindow("Timeline", bottom);
            ImGui::DockBuilderDockWindow("Auto Edit", rightTop);
            ImGui::DockBuilderDockWindow("Spotlight", rightTop);
            ImGui::DockBuilderDockWindow("Brand", rightTop);
            ImGui::DockBuilderDockWindow("Inspector", rightTop);
            ImGui::DockBuilderDockWindow("Export", rightBottom);
        } else {
            // The simple screen: the picture, and one panel that makes the trailer.
            const ImGuiID right = ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, 0.24f, nullptr, &center);
            ImGui::DockBuilderDockWindow("Preview", center);
            ImGui::DockBuilderDockWindow("###Make", right);
        }
        ImGui::DockBuilderFinish(dockspace);
    }
    previewPanel();
    if (fullEditor_) {
        timelinePanel();
        inspectorPanel();
        autoEditPanel();
        if (session_.project().mode == ProjectMode::Spotlight) spotlightPanel();
        if (session_.project().mode == ProjectMode::DevLog) devlogPanel();
        brandPanel();
        exportPanel();
    } else {
        makePanel();
        if (showBrand_) brandPanel();
    }
    if (showCards_) cardsWindow();
    if (showThumbnails_) thumbnailWindow();
    saveBrandWhenChanged();
    // Undo, opening a project or a new one can change the project's own brand values.
    if (!brandChanged_ && session_.project().brandOverrides != brandApplied_) remakeBrand();
    if (!brandScopeKnown_) {
        brandScopeKnown_ = true;
        brandForProject_ = !session_.project().brandOverrides.empty();
    }
    if (const EditChoices now = shownChoices(); now != choicesShown_) {
        // The HUD checkbox takes care of itself; everything else changes the cut.
        EditChoices exceptHud = now;
        exceptHud.hideHud = choicesShown_.hideHud;
        if (exceptHud != choicesShown_) {
            choicesRemake_ = true;
            choicesChangedTicks_ = SDL_GetTicks();
        }
        choicesShown_ = now;
        session_.setEditChoices(now, true);
        // A float slider cannot hold every number the file can.
        if (session_.project().edit != now) choicesShown_ = session_.project().edit;
    }
    // A new kind, length or tempo is a new edit, made without being asked
    // once the control is let go (and a run of tempo taps has ended).
    if (choicesRemake_ && !ImGui::IsAnyItemActive() && !autoEdit_.running && SDL_GetTicks() - choicesChangedTicks_ > 700) {
        choicesRemake_ = false;
        if (!session_.project().sources.empty() && cutIsAutomatic()) autoEditWanted_ = true;
        else if (!session_.cut().clips.empty()) status(heldMessage());
    }
    // The words on the text cards are part of the edit: once the typing
    // stops, the automatic edit is made again with them.
    if (cardsRemake_ && !ImGui::IsAnyItemActive()) {
        cardsRemake_ = false;
        if (!session_.project().sources.empty() && cutIsAutomatic()) autoEditWanted_ = true;
        else if (!session_.cut().clips.empty()) status(heldMessage());
    }
    // A change to the spotlight's moves or character: made again once the typing stops.
    if (spotlightRemake_ && !ImGui::IsAnyItemActive()) {
        spotlightRemake_ = false;
        if (!session_.project().sources.empty() && cutIsAutomatic() && spotlightReady()) autoEditWanted_ = true;
        else if (!session_.cut().clips.empty() && !cutIsAutomatic()) status(heldMessage());
    }
    markerWindow();
    checksWindow();
    shortcutsWindow();
    popups(quit);
}

}  // namespace tbr
