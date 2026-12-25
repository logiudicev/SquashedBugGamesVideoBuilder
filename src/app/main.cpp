// TBR Trailer Studio entry point: one program, interface or command line.

#include "app/Doctor.hpp"
#include "app/StudioApp.hpp"
#include "app/SpeechModel.hpp"
#include "core/CrashLog.hpp"
#include "core/ProcessPriority.hpp"
#include "core/Captions.hpp"
#include "core/Log.hpp"
#include "editor/Transcriber.hpp"
#include "core/OutputPreset.hpp"
#include "core/PathText.hpp"
#include "core/EditSession.hpp"
#include "editor/AutoEditJob.hpp"
#include "media/FFmpeg.hpp"
#include "media/MediaInfo.hpp"
#include "media/TestPattern.hpp"
#include "media/Transcode.hpp"
#include "platform/Resources.hpp"
#include "core/BrandConfig.hpp"
#include "core/Project.hpp"
#include "core/SpotlightText.hpp"
#include "core/VideoDescription.hpp"
#include "analysis/FootageAnalysis.hpp"

#include <array>
#include "analysis/HudDetect.hpp"
#include "app/MakeAll.hpp"
#include "core/ExportReport.hpp"
#include "core/SafeZones.hpp"
#include "graphics/BoxArt.hpp"
#include "media/ImageFile.hpp"
#include "media/ImageFile.hpp"
#include "render/GpuDevice.hpp"
#include "render/ProjectRenderer.hpp"
#include "render/ThumbnailMaker.hpp"
#include "version.hpp"

#include <CLI/CLI.hpp>
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_main.h>
#include <SDL3/SDL_platform.h>

#include <algorithm>
#include <cstdio>
#include <format>
#include <fstream>
#include <optional>
#include <string>

namespace {

/// The brand profile, with the project's own brand values over it when there is a project.
tbr::BrandLoadResult projectBrand(const std::filesystem::path& brandFile, const tbr::Project* project) {
    tbr::BrandLoadResult brand = tbr::loadBrandConfig(brandFile);
    if (!brand.ok() || !project || project->brandOverrides.empty()) return brand;
    return tbr::applyBrandOverrides(*brand.config, project->brandOverrides);
}

/// The brand profile to use: the --brand file when given, otherwise the
/// user's own profile in the preferences folder (created from the one that
/// comes with the program the first time), so brand edits are kept apart from
/// the program, which may be read-only or replaced by a new version. Falls back
/// to the program's profile when there is no preferences folder.
std::filesystem::path brandFileFor(const std::string& brandText, const std::optional<std::filesystem::path>& root) {
    if (!brandText.empty()) return tbr::pathFromUtf8(brandText);
    const std::filesystem::path shipped = root.value_or(std::filesystem::path{}) / "config" / "brand_config.json";
    if (!root) return shipped;
    std::filesystem::path own;
    if (char* folder = SDL_GetPrefPath("Squashed Bug Games", "TBR Trailer Studio")) {
        own = tbr::pathFromUtf8(folder) / "brand_config.json";
        SDL_free(folder);
    }
    if (own.empty()) return shipped;
    std::error_code ec;
    if (std::filesystem::is_regular_file(own, ec)) return own;
    const tbr::BrandLoadResult brand = tbr::loadBrandConfig(shipped);
    if (!brand.ok() || tbr::saveBrandConfig(*brand.config, own)) return shipped;
    return own;
}

}  // namespace

int main(int argc, char** argv) {
    CLI::App cli{"TBR Trailer Studio: turns gameplay captures, music and a brand profile into beat-synced trailers."};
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
    cli.add_option("--brand", brandText, "Brand profile to load (default: your own, in the preferences folder)");
    cli.add_option("--backend", backend, std::string("GPU backend: ") + tbr::GpuDevice::backendNames());
    std::string projectText;
    cli.add_option("project-file", projectText, "A .tbrproj file to open in the editor");
    int screenshotFrame = 8;
    std::string screenshotPanel;
    double screenshotTimelineZoom = 0;
    float screenshotPictureZoom = 0, screenshotTextSize = 0;
    bool autoPlay = false;
    cli.add_option("--screenshot-frame", screenshotFrame, "With --screenshot: which interface frame to capture")
        ->group("Diagnostics");
    cli.add_flag("--play", autoPlay, "Start playing as soon as the project is open")->group("Diagnostics");
    cli.add_option("--screenshot-panel", screenshotPanel, "With --screenshot: bring this panel to the front first")->group("");
    cli.add_option("--screenshot-timeline-zoom", screenshotTimelineZoom)->group("");
    cli.add_option("--screenshot-picture-zoom", screenshotPictureZoom)->group("");
    cli.add_option("--screenshot-text-size", screenshotTextSize)->group("");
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
    std::string momentsFile;
    CLI::App* momentsCommand = cli.add_subcommand("moments", "Show what the automatic editor sees in a capture: its best moments, and how each quarter second scores");
    momentsCommand->add_option("file", momentsFile, "The capture to look at")->required();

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
    transcodeCommand->add_flag("--pixel-sharp", transcodePixelSharp, "Scale with nearest neighbor, for pixel art");
    transcodeCommand->add_option("--quality", transcodeQuality, "H.264 quality level, lower is better (default 15)");
    transcodeCommand->add_option("--encoder", transcodeEncoder, "Force an H.264 encoder, e.g. h264_nvenc");

    // tbr_studio testpattern <output> ...
    std::string patternOutput, patternPreset = "16x9-1080p";
    int patternSeconds = 10, patternFps = 60;
    bool patternDraft = false;
    CLI::App* patternCommand = cli.add_subcommand(
        "testpattern", "Write a reference movie (color bars, gray ramp, moving marker, beep and flash each second)");
    patternCommand->add_option("output", patternOutput, "File to write (.mp4)")->required();
    patternCommand->add_option("--preset", patternPreset, "Output format id; see --list-presets")->capture_default_str();
    patternCommand->add_option("--seconds", patternSeconds, "Length")->capture_default_str();
    patternCommand->add_option("--fps", patternFps, "Frame rate: 24, 25, 30, 50 or 60")->capture_default_str();
    patternCommand->add_flag("--draft", patternDraft, "Encode fast instead of at master quality");

    // tbr_studio new <project> <files...>
    std::string newProjectFile, newName;
    std::vector<std::string> newFiles;
    bool newForce = false;
    CLI::App* newCommand = cli.add_subcommand("new", "Create a project from gameplay captures and a music file");
    newCommand->add_option("project", newProjectFile, "The .tbrproj file to create")->required();
    newCommand->add_option("files", newFiles, "Video files become footage; the first audio file becomes the music")->required();
    newCommand->add_option("--name", newName, "Project name (default: the file name)");
    std::string newSongTitle, newArtist, newAlbum;
    newCommand->add_option("--song", newSongTitle, "Song title for the on-screen music credit (default: from the music file's name)");
    newCommand->add_option("--artist", newArtist, "Artist for the music credit");
    newCommand->add_option("--album", newAlbum, "Album for the music credit");
    tbr::EdgeTrim newTrim;
    newCommand->add_option("--trim-top", newTrim.top, "Cut this fraction (0 to 0.35) off the top of every capture, to hide a HUD");
    newCommand->add_option("--trim-bottom", newTrim.bottom, "The same for the bottom");
    newCommand->add_option("--trim-left", newTrim.left, "The same for the left");
    newCommand->add_option("--trim-right", newTrim.right, "The same for the right");
    std::vector<std::string> newCovers;
    newCommand->add_option("--cover", newCovers, "Blur out an area of every capture: left,top,width,height as fractions (e.g. 0.9,0.86,0.1,0.12); repeatable");
    std::vector<std::string> newIgnore;
    newCommand->add_option("--ignore", newIgnore,
                           "An area of every capture that is not action (a timer, a kill feed): left,top,width,height as fractions; "
                           "the automatic edit does not judge motion there; repeatable");
    std::vector<std::string> newSounds, makeSounds;
    newCommand->add_option("--sound", newSounds, "Use your own sound for an effect: whoosh=FILE, impact=FILE or riser=FILE; repeatable");
    bool newDetectHud = false;
    newCommand->add_flag("--detect-hud", newDetectHud, "Find the game's fixed interface and trim or blur it (ignored when --trim-* or --cover is given)");
    newCommand->add_flag("--force", newForce, "Replace the project file if it exists");

    // tbr_studio autoedit <project> ...
    std::string autoProject, autoOutput, autoProfileText = "trailer", autoHud = "none", autoCut;
    unsigned long long autoSeed = 0;
    double autoLength = 0.0, autoBpm = 0.0;
    int autoBarShift = 0, makeBarShift = 0;
    CLI::App* autoCommand = cli.add_subcommand("autoedit", "Build the edit of a project automatically from its footage and music");
    autoCommand->add_option("project", autoProject, "The .tbrproj file")->required();
    autoCommand->add_option("-o,--output", autoOutput, "Write the result here instead of back to the project");
    autoCommand->add_option("--profile", autoProfileText, "teaser (20 s), trailer (60 s) or loop (12 s)")->capture_default_str();
    autoCommand->add_option("--cut", autoCut,
                            "Which cut to make, by id or name; a cut the project does not have is added (default: the first)");
    autoCommand->add_option("--seed", autoSeed, "Which version to make (default: the project's seed)");
    autoCommand->add_option("--length", autoLength, "Length of the clips part in seconds, however long; -1 for no limit: as long as the footage lasts (default: the profile's)")
        ->check(CLI::Range(tbr::kNoLimit, tbr::kLongestEdit));
    autoCommand->add_option("--bpm", autoBpm, "Use this tempo instead of detecting it");
    bool autoNoHook = false;
    bool autoFights = false;
    double autoSongs = -2.0;
    autoCommand->add_option("--song-seconds", autoSongs, "With several songs, how long each plays: -1 shares the video evenly (the default), 0 plays each to its end")
        ->check(CLI::Range(-1.0, 600.0));
    autoCommand->add_flag("--fights-only", autoFights, "Leave out running and standing about; the edit is shorter if there is not enough fighting");
    autoCommand->add_flag("--no-hook", autoNoHook, "Do not open a teaser or loop on the strongest moment of the footage");
    int autoOpening = -1;
    autoCommand->add_option("--opening", autoOpening, "Which moment a teaser or loop opens on: 0 the strongest, 1 the second, 2 the third")
        ->check(CLI::Range(0, 2));
    std::string autoHookText;
    autoCommand->add_option("--hook-text", autoHookText, "Words shown large over the first two seconds of a teaser or loop");
    int autoImpacts = -1, autoCamera = -1, autoEffects = -1;
    autoCommand->add_option("--camera", autoCamera, "Camera moves around the hero: 0 none, 1 some shots, 2 most (default: the project's, usually 1)")
        ->check(CLI::Range(0, 2));
    autoCommand->add_option("--effects", autoEffects, "Effects over shots: 0 none, 1 a few on hard hits, 2 more (default: the project's, usually 1)")
        ->check(CLI::Range(0, 2));
    autoCommand->add_option("--impacts", autoImpacts, "Impact frames on the hardest hits: 0 none, 1 a few, 2 more (default: the project's, usually 1)")
        ->check(CLI::Range(0, 2));
    double autoDrop = -1.0;
    autoCommand->add_option("--drop", autoDrop,
                            "Where the music's big moment is, in seconds into the song: the fast part starts there (default: found from the music)")
        ->check(CLI::Range(0.0, 36000.0));
    autoCommand->add_option("--bar-shift", autoBarShift, "Start the bars 1, 2 or 3 beats later, if the big moments land off the \"one\"")
        ->check(CLI::Range(0, 3));
    bool autoNoCard = false;
    autoCommand->add_flag("--no-studio-card", autoNoCard, "Do not open a trailer with the studio's logo card");
    bool autoNoNotice = false;
    autoCommand->add_flag("--no-notice", autoNoNotice, "Do not open a trailer with the brand's content notice");
    autoCommand->add_option("--hud", autoHud, "Screen areas to ignore: none, bars or corners")->capture_default_str();

    // tbr_studio spotlight <project> ...
    std::string spotProject, spotCharacter, spotSubtitle, spotPortrait, spotReveal, spotBeatSync, spotColdOpen, spotIntensity, spotLook;
    std::vector<std::string> spotMoves, spotLinks, spotThenMusic;
    double spotCrossfade = -1.0;
    double spotCutSpeed = 0.0, spotOpacity = 0.0, spotEndCard = 0.0;
    bool spotKeepMoves = false;
    CLI::App* spotCommand = cli.add_subcommand(
        "spotlight", "Make a project a character spotlight and set its character and moves; then run autoedit to build it");
    spotCommand->add_option("project", spotProject, "The .tbrproj file")->required();
    spotCommand->add_option("--character", spotCharacter, "The character's name, as shown");
    spotCommand->add_option("--subtitle", spotSubtitle, "A line under the name: a style, a role");
    spotCommand->add_option("--portrait", spotPortrait, "The character's picture: a PNG cut-out, or any picture");
    spotCommand->add_option("--opacity", spotOpacity, "How solid the portrait is, 0.2 to 1 (default 0.85)");
    spotCommand->add_option("--end-card", spotEndCard, "Seconds the end card holds, 1 to 30 (default 8; 7 or more to scan a QR code)");
    spotCommand->add_option("--reveal", spotReveal, "How the character is introduced: slash, strip, freeze or torn");
    spotCommand->add_option("--intensity", spotIntensity, "calm, punchy or wild: which effects, and how often");
    spotCommand->add_option("--look", spotLook, "clean (the game's colors), metal (dark and cold) or arcade (strong color)");
    spotCommand->add_option("--cut-speed", spotCutSpeed, "Cuts per bar: 0.5, 1, 2 or 4 (default 1)");
    spotCommand->add_option("--beat-sync", spotBeatSync, "on: cut on the music's beats; off: cut where clips begin and end");
    spotCommand->add_option("--cold-open", spotColdOpen, "on: open on the strongest moment, before the title");
    spotCommand->add_option("--move", spotMoves,
                            "A move, in order: \"NAME[@SPEED]=VIDEO:IN-OUT[, VIDEO:IN-OUT...]\", times like 12.5 or 1:02.5. "
                            "Replaces the moves already set (repeat for each move)");
    spotCommand->add_flag("--add-moves", spotKeepMoves, "Add the --move moves after those already set, instead of replacing them");
    spotCommand->add_option("--then-music", spotThenMusic, "A song to follow the first (repeat for each, in order; the last loops; replaces those set)");
    spotCommand->add_option("--crossfade", spotCrossfade, "Seconds the songs crossfade where they join, 0 to 4 (default 0.5)");
    spotCommand->add_option("--link", spotLinks, "A link for the end card: \"LABEL=URL\" or a URL (repeat for each; replaces those set)");

    // tbr_studio devlog <project> ...
    std::string logProject, logRecording, logEpisode, logHook, logModel, logWords;
    bool logHear = false;
    std::vector<std::string> logCutaways, logChapters, logOff, logOn, logLinks, logThenMusic;
    double logSilence = 0.0, logDuck = 0.0, logEndCard = 0.0;
    CLI::App* logCommand = cli.add_subcommand("devlog", "Make a project a dev log and set its recording, chapters and polish; then run autoedit to build it");
    logCommand->add_option("project", logProject, "The .tbrproj file")->required();
    logCommand->add_option("--recording", logRecording, "The narrated video: one of the project's videos, by file name or id");
    logCommand->add_option("--cutaway", logCutaways, "A video to cut away to, by file name or id (repeat; default: every other video)");
    logCommand->add_option("--episode", logEpisode, "The episode's name, like \"Devlog #12\": on the title card and as a lower third");
    logCommand->add_option("--chapter", logChapters, "A chapter: \"TITLE@TIME\", the time in the recording like 1:02.5 (repeat; replaces those set)");
    logCommand->add_option("--hook", logHook, "The opening hook in the recording: IN-OUT like 2:10-2:14, or auto");
    logCommand->add_option("--silence", logSilence, "Cut pauses longer than this many seconds, 0.3 to 5 (default 0.8)");
    logCommand->add_option("--duck", logDuck, "How far the music sits under the voice in dB, 6 to 40 (default 18)");
    logCommand->add_option("--end-card", logEndCard, "Seconds the end card holds, 1 to 30 (default 8)");
    logCommand->add_option("--off", logOff,
                           "Turn polish off: hook, title, trim, zoom, cutaways, music, chapters, bar, lowerthird, captions (repeat or separate with commas)")
        ->delimiter(',');
    logCommand->add_option("--on", logOn, "Turn polish back on (the same names)")->delimiter(',');
    logCommand->add_option("--then-music", logThenMusic, "A song to follow the first (repeat for each, in order; the last loops; replaces those set)");
    logCommand->add_option("--link", logLinks, "A link for the end card: \"LABEL=URL\" or a URL (repeat for each; replaces those set)");
    logCommand->add_flag("--hear-words", logHear,
                         "Hear the recording's words on this computer for captions, and turn captions on (needs the speech model: --model, "
                         "or the one the app downloaded)");
    logCommand->add_option("--model", logModel, "A whisper.cpp speech model file (ggml-*.bin) for --hear-words");
    logCommand->add_option("--words", logWords, "Captions from subtitles you have (.srt or .vtt, timed to the recording); turns captions on");

    // tbr_studio render <project> <output> ...
    std::string renderProject, renderOutput, renderPreset = "16x9-1080p", renderCutId, renderEncoder;
    long long renderStill = -1, renderFirst = 0, renderCount = 0;
    int renderQuality = 0;
    bool renderDraft = false, renderProRes = false;
    // tbr_studio make <files...> -o <folder>
    tbr::MakeAllOptions make;
    std::string makeFolder, makePresets, makeSong, makeArtist, makeAlbum, makeHud;
    tbr::EdgeTrim makeTrim;
    unsigned long long makeSeed = 0;
    double makeLength = 0.0, makeBpm = 0.0;
    bool makeNoThumbnail = false, makeNoCard = false;
    CLI::App* makeCommand = cli.add_subcommand(
        "make", "Do everything: make a project from captures and a song, edit it to the music, render every format and the thumbnail");
    makeCommand->add_option("files", make.files, "Gameplay captures and one music file")->required();
    makeCommand->add_option("-o,--output", makeFolder, "Folder to write everything into")->required();
    makeCommand->add_option("--name", make.name, "Project name (default: the folder's name)");
    makeCommand->add_option("--profile", make.profile, "teaser (20 s), trailer (60 s) or loop (12 s)")->capture_default_str();
    makeCommand->add_option("--presets", makePresets, "Formats to render, separated by commas (default: every shape at 1080p)");
    makeCommand->add_flag("--4k", make.fourK, "Render every shape at 4K instead of 1080p");
    makeCommand->add_flag("--draft", make.draft, "Encode fast instead of at master quality");
    makeCommand->add_flag("--no-thumbnail", makeNoThumbnail, "Do not write thumbnails");
    makeCommand->add_option("--headline", make.headline, "Words beside the box on the thumbnail; use | for a new line");
    makeCommand->add_option("--song", makeSong, "Song title for the on-screen music credit (default: from the music file's name)");
    makeCommand->add_option("--artist", makeArtist, "Artist for the music credit");
    makeCommand->add_option("--album", makeAlbum, "Album for the music credit");
    makeCommand->add_option("--trim-top", makeTrim.top, "Cut this fraction (0 to 0.35) off the top of every capture, to hide a HUD");
    makeCommand->add_option("--trim-bottom", makeTrim.bottom, "The same for the bottom");
    makeCommand->add_option("--trim-left", makeTrim.left, "The same for the left");
    makeCommand->add_option("--trim-right", makeTrim.right, "The same for the right");
    std::vector<std::string> makeCovers;
    makeCommand->add_option("--sound", makeSounds, "Use your own sound for an effect: whoosh=FILE, impact=FILE or riser=FILE; repeatable");
    makeCommand->add_option("--cover", makeCovers, "Blur out an area of every capture: left,top,width,height as fractions; repeatable");
    std::vector<std::string> makeIgnore;
    makeCommand->add_option("--ignore", makeIgnore, "An area of every capture that is not action: left,top,width,height as fractions; repeatable");
    bool makeKeepHud = false;
    makeCommand->add_flag("--keep-hud", makeKeepHud, "Leave the game's interface in the picture (by default it is found and trimmed or blurred)");
    makeCommand->add_option("--seed", makeSeed, "Which version of the edit to make");
    makeCommand->add_option("--variations", make.variations, "Make this many different edits of the same material (1 to 20)")
        ->check(CLI::Range(1, 20));
    makeCommand->add_option("--length", makeLength, "Length of the clips part in seconds, however long; -1 for no limit: as long as the footage lasts (default: the profile's)")
        ->check(CLI::Range(tbr::kNoLimit, tbr::kLongestEdit));
    makeCommand->add_option("--bpm", makeBpm, "Use this tempo instead of detecting it");
    makeCommand->add_option("--bar-shift", makeBarShift, "Start the bars 1, 2 or 3 beats later")->check(CLI::Range(0, 3));
    makeCommand->add_option("--hud", makeHud, "Screen areas to ignore when judging footage: none, bars or corners");
    makeCommand->add_flag("--no-studio-card", makeNoCard, "Do not open with the studio's logo card");

    // tbr_studio thumbnail <output.png> ...
    std::string thumbOutput, thumbHeadline, thumbSize = "1280x720";
    double thumbTurn = 32.0;
    CLI::App* thumbCommand = cli.add_subcommand(
        "thumbnail", "Write a promotional thumbnail: the game as a big-box release, from the brand profile");
    thumbCommand->add_option("output", thumbOutput, "PNG file to write")->required();
    thumbCommand->add_option("--size", thumbSize, "Width x height in pixels")->capture_default_str();
    thumbCommand->add_option("--headline", thumbHeadline, "Words beside the box, e.g. \"OUT NOW\"; use | for a new line");
    std::string thumbProject;
    thumbCommand->add_option("--project", thumbProject, "Use this project's own brand values (its game title, colors...) over the profile");
    thumbCommand->add_option("--turn", thumbTurn, "How far the box is turned, in degrees; negative shows the other side")
        ->check(CLI::Range(-60.0, 60.0))
        ->capture_default_str();

    // tbr_studio thumbnails <project> <folder> ...
    std::string setProject, setFolder, setCut, setWords;
    int setNumber = 1;
    std::int64_t setFrame = -1;
    std::vector<std::string> setPlaces;
    CLI::App* setCommand = cli.add_subcommand(
        "thumbnails", "Make a set of thumbnails and covers from a project's best moments: YouTube, TikTok, Reels, Shorts, Instagram, square");
    setCommand->add_option("project", setProject, "The .tbrproj file")->required();
    setCommand->add_option("folder", setFolder, "Folder to write them to")->required();
    setCommand->add_option("--cut", setCut, "Which cut to take them from (default: the first)");
    setCommand->add_option("--words", setWords, "Words for the designs that have them (default: from the brand's callouts); use | for a new line");
    setCommand->add_option("--set", setNumber, "1: the best moments, 2: the next best, and so on")->check(CLI::Range(1, 1000))->capture_default_str();
    setCommand->add_option("--frame", setFrame, "Use this frame of the cut instead of choosing one");
    setCommand->add_option("--place", setPlaces, "Only for: youtube, tiktok-reels-shorts, instagram-post or square (may be given more than once)");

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
    bool background = false;
    for (CLI::App* command : {renderCommand, thumbCommand, setCommand}) {
        command->add_flag("--background", background,
                          "Run at low priority, so the computer stays responsive (the editor's exports use this)");
    }

    CLI11_PARSE(cli, argc, argv);
    if (background) tbr::lowerProcessPriority();
    if (const auto appRoot = tbr::findResourceRoot(tbr::pathFromUtf8(rootText))) tbr::setBrandAppFolder(*appRoot);
    tbr::media::routeLogging();

    // Every run keeps its own log file, so a failed export can be looked
    // into afterward without making it fail again.
    {
        const std::vector<CLI::App*> commands = cli.get_subcommands();
        const std::string kind = !commands.empty() ? commands.front()->get_name() : doctor ? "doctor" : "studio";
        const std::filesystem::path folder = tbr::logFolder();
        if (!folder.empty() && !tbr::log::openSessionFile(folder, kind).empty()) {
            std::string commandLine;
            for (int i = 0; i < argc; ++i) commandLine += (i ? " " : "") + std::string(argv[i]);
            tbr::log::toFile(tbr::log::Level::Info, std::string("tbr_studio ") + tbr::kVersionString + " on " + SDL_GetPlatform());
            tbr::log::toFile(tbr::log::Level::Info, "command: " + commandLine);
            std::error_code ec;
            tbr::log::toFile(tbr::log::Level::Info, "working folder: " + tbr::pathToUtf8(std::filesystem::current_path(ec)));
        }
        tbr::installCrashLog(tbr::log::currentFile());
    }

    // The list of output formats is data: config/formats.json, if it is there.
    if (const auto formatsRoot = tbr::findResourceRoot(tbr::pathFromUtf8(rootText))) {
        const std::filesystem::path formatsFile = *formatsRoot / "config" / "formats.json";
        if (const auto error = tbr::loadOutputFormats(formatsFile)) {
            std::fprintf(stderr, "%s: %s\nUsing the built-in formats instead.\n", tbr::pathToUtf8(formatsFile).c_str(), error->c_str());
        }
    }

    if (*newCommand) {
        const std::filesystem::path file = tbr::pathFromUtf8(newProjectFile);
        std::error_code ec;
        if (std::filesystem::exists(file, ec) && !newForce) {
            std::fprintf(stderr, "%s already exists; use --force to replace it\n", newProjectFile.c_str());
            return 1;
        }
        tbr::EditSession session;
        session.setName(newName.empty() ? tbr::pathToUtf8(file.stem()) : newName);
        int footage = 0;
        bool music = false;
        for (const std::string& text : newFiles) {
            const std::filesystem::path path = tbr::pathFromUtf8(text);
            const tbr::media::ProbeResult probed = tbr::media::probe(path);
            if (!probed.ok()) {
                std::fprintf(stderr, "%s\n", probed.error.c_str());
                return 1;
            }
            if (probed.info->video) {
                if (probed.info->video->hdr) {
                    std::fprintf(stderr, "%s is HDR, which is not supported; record in SDR\n", text.c_str());
                    return 1;
                }
                session.addSource(std::filesystem::absolute(path, ec));
                ++footage;
            } else if (!music) {
                session.setMusic(std::filesystem::absolute(path, ec), 0.0, tbr::Time{});
                music = true;
                tbr::MusicCredit credit;
                credit.title = newSongTitle.empty() ? tbr::songTitleFromFile(path) : newSongTitle;
                credit.artist = newArtist;
                credit.album = newAlbum;
                session.setMusicCredit(credit);
            } else {
                std::fprintf(stderr, "warning: %s ignored; the project already has music\n", text.c_str());
            }
        }
        if (footage == 0) {
            std::fprintf(stderr, "None of the files is a video.\n");
            return 1;
        }
        if (newTrim.any() && !session.setSourceTrim("", newTrim)) {
            std::fprintf(stderr, "The trim values must be between 0 and 0.35.\n");
            return 2;
        }
        if (newDetectHud && !newTrim.any() && newCovers.empty()) {
            std::vector<std::filesystem::path> captures;
            for (const tbr::ProjectSource& source : session.project().sources) captures.push_back(source.file);
            std::fprintf(stderr, "Looking for the game's interface\n");
            const tbr::analysis::HudDetectResult detected = tbr::analysis::detectHud(captures);
            if (!detected.error.empty()) {
                std::fprintf(stderr, "warning: could not look for a HUD: %s\n", detected.error.c_str());
            } else {
                std::printf("HUD: %s\n", detected.suggestion.describe().c_str());
                if (detected.suggestion.trim.any()) session.setSourceTrim("", detected.suggestion.trim);
                if (!detected.suggestion.covers.empty()) session.setSourceCovers("", detected.suggestion.covers);
            }
        }
        for (const std::string& text : newSounds) {
            const std::size_t equals = text.find('=');
            const auto kind = tbr::sfxKindFromName(text.substr(0, equals));
            if (equals == std::string::npos || !kind || equals + 1 >= text.size()) {
                std::fprintf(stderr, "--sound must look like riser=my_riser.wav (whoosh, impact or riser)\n");
                return 2;
            }
            std::error_code soundError;
            const std::filesystem::path soundFile = std::filesystem::absolute(tbr::pathFromUtf8(text.substr(equals + 1)), soundError);
            if (soundError || !std::filesystem::is_regular_file(soundFile, soundError)) {
                std::fprintf(stderr, "--sound: cannot find %s\n", text.substr(equals + 1).c_str());
                return 2;
            }
            session.addSound(*kind, soundFile);
        }
        // Areas given as left,top,width,height; nullopt (after a message) when one is written wrong.
        const auto readAreas = [](const std::vector<std::string>& texts, const char* option) -> std::optional<std::vector<tbr::CoverRect>> {
            std::vector<tbr::CoverRect> areas;
            for (const std::string& text : texts) {
                tbr::CoverRect area;
                char extra = 0;
                if (std::sscanf(text.c_str(), "%lf,%lf,%lf,%lf%c", &area.x, &area.y, &area.width, &area.height, &extra) != 4) {
                    std::fprintf(stderr, "%s must look like 0.9,0.86,0.1,0.12 (left, top, width, height)\n", option);
                    return std::nullopt;
                }
                areas.push_back(area);
            }
            return areas;
        };
        if (!newCovers.empty()) {
            const auto covers = readAreas(newCovers, "--cover");
            if (!covers) return 2;
            if (!session.setSourceCovers("", *covers)) {
                std::fprintf(stderr, "--cover values must be between 0 and 1, and there may be at most %d areas.\n",
                             static_cast<int>(tbr::kMaxCovers));
                return 2;
            }
        }
        if (!newIgnore.empty()) {
            const auto areas = readAreas(newIgnore, "--ignore");
            if (!areas) return 2;
            if (!session.setSourceIgnore("", *areas)) {
                std::fprintf(stderr, "--ignore values must be between 0 and 1, and there may be at most %d areas.\n",
                             static_cast<int>(tbr::kMaxCovers));
                return 2;
            }
        }
        if (const auto error = session.saveAs(file)) {
            std::fprintf(stderr, "%s\n", error->c_str());
            return 1;
        }
        std::printf("Created %s: %d captures, %s\n", newProjectFile.c_str(), footage, music ? "with music" : "no music");
        return 0;
    }

    if (*autoCommand) {
        tbr::EditSession session;
        if (const auto error = session.open(tbr::pathFromUtf8(autoProject))) {
            std::fprintf(stderr, "%s\n", error->c_str());
            return 1;
        }
        tbr::editor::AutoEditJobOptions job;
        // What is not said on the command line is as the project has it. The
        // kind and length are each cut's own: a cut that exists is made again
        // as the kind it is, a new one starts from the defaults. The tempo,
        // bar shift, HUD areas and opening cards are the project's, for every cut.
        const auto given = [&](const char* option) { return autoCommand->get_option(option)->count() > 0; };
        bool existing = autoCut.empty();
        if (!autoCut.empty()) {
            const auto& cuts = session.project().cuts;
            const auto found = std::find_if(cuts.begin(), cuts.end(), [&](const tbr::Cut& c) { return c.id == autoCut || c.name == autoCut; });
            if (found != cuts.end()) {
                session.selectCut(static_cast<std::size_t>(found - cuts.begin()));
                existing = true;
            }
        }
        const tbr::EditChoices stored = session.project().edit;
        if (existing && !session.cut().clips.empty() && !given("--profile")) {
            autoProfileText = stored.kind == 0 ? "teaser" : stored.kind == 2 ? "loop" : "trailer";
            if (!given("--length")) autoLength = stored.seconds;
        }
        if (!given("--bpm")) autoBpm = stored.bpm;
        if (!given("--bar-shift")) autoBarShift = stored.barShift;
        if (!given("--hud")) autoHud = stored.ignoreHud == 1 ? "bars" : stored.ignoreHud == 2 ? "corners" : "none";
        autoNoCard = autoNoCard || !stored.studioCard;
        autoNoNotice = autoNoNotice || !stored.notice;
        int autoKind = 1;
        if (autoProfileText == "teaser") {
            job.profile = tbr::editor::PacingProfile::Teaser;
            autoKind = 0;
        } else if (autoProfileText == "loop") {
            job.profile = tbr::editor::PacingProfile::Loop;
            autoKind = 2;
        } else if (autoProfileText != "trailer") {
            std::fprintf(stderr, "--profile must be teaser, trailer or loop\n");
            return 2;
        }
        if (!autoCut.empty()) {
            // The cut to make: one the project has, or a new one (a 15 s loop beside the trailer).
            const auto& cuts = session.project().cuts;
            const auto found = std::find_if(cuts.begin(), cuts.end(), [&](const tbr::Cut& c) { return c.id == autoCut || c.name == autoCut; });
            if (found != cuts.end()) {
                session.selectCut(static_cast<std::size_t>(found - cuts.begin()));
            } else if (session.addCut(autoCut, false, autoKind, autoLength).empty()) {
                std::fprintf(stderr, "the project already has %zu cuts, the most it may have\n", tbr::kMaxCuts);
                return 1;
            }
        }
        {
            // The kind and length are the project's own, so the editor shows
            // what was made and makes it again as the same kind.
            tbr::EditChoices choices = session.project().edit;
            choices.kind = autoKind;
            if (autoLength < 0.0) autoLength = tbr::kNoLimit;
            choices.seconds = autoLength;
            choices.bpm = autoBpm;
            choices.barShift = autoBarShift;
            choices.ignoreHud = autoHud == "bars" ? 1 : autoHud == "corners" ? 2 : 0;
            if (autoNoCard) choices.studioCard = false;
            if (autoNoNotice) choices.notice = false;
            if (autoNoHook) choices.hook = false;
            if (autoFights) choices.fightsOnly = true;
            if (autoSongs >= -1.0) choices.songSeconds = autoSongs < 0.0 ? -1.0 : autoSongs;
            if (autoOpening >= 0) choices.opening = autoOpening;
            if (!autoHookText.empty()) choices.hookText = autoHookText;
            if (autoDrop >= 0.0) choices.drop = autoDrop;
            if (autoCamera >= 0) choices.camera = autoCamera;
            if (autoEffects >= 0) choices.effects = autoEffects;
            if (autoImpacts >= 0) choices.impacts = autoImpacts;
            session.setEditChoices(choices, false);
        }
        job.project = session.project();
        job.cacheDir = session.file().parent_path() / ".tbr_cache";
        job.seed = autoSeed != 0 ? autoSeed : session.project().seed;
        job.bodySeconds = autoLength;
        job.forcedBpm = autoBpm;
        job.downbeatShift = autoBarShift;
        if (autoHud == "bars") {
            job.masks = tbr::editor::maskPreset(tbr::editor::MaskPreset::TopAndBottomBars);
        } else if (autoHud == "corners") {
            job.masks = tbr::editor::maskPreset(tbr::editor::MaskPreset::Corners);
        } else if (autoHud != "none") {
            std::fprintf(stderr, "--hud must be none, bars or corners\n");
            return 2;
        }
        const auto root = tbr::findResourceRoot(tbr::pathFromUtf8(rootText));
        const std::filesystem::path brandPath = brandFileFor(brandText, root);
        if (const tbr::BrandLoadResult brand = projectBrand(brandPath, &session.project()); brand.ok()) {
            job.callouts = brand.config->featureCallouts;
            std::error_code logoError;
            job.studioCard = !autoNoCard && std::filesystem::is_regular_file(brand.config->studioLogo, logoError);
            job.noticeSeconds = !autoNoNotice && brand.config->hasNotice() ? brand.config->noticeSeconds : 0.0;
        }
        std::string lastStage;
        job.progress = [&](double, const std::string& stage) {
            if (stage != lastStage) {
                std::fprintf(stderr, "%s\n", stage.c_str());
                lastStage = stage;
            }
            return true;
        };
        const tbr::editor::AutoEditJobResult result = tbr::editor::runAutoEdit(job);
        if (!result.error.empty()) {
            std::fprintf(stderr, "%s\n", result.error.c_str());
            return 1;
        }
        for (const std::string& note : result.notes) std::fprintf(stderr, "note: %s\n", note.c_str());
        session.applyAutoEdit(result.cut, result.musicIn, job.seed, result.musicPlan);
        const auto error = autoOutput.empty() ? session.save() : session.saveAs(tbr::pathFromUtf8(autoOutput));
        if (error) {
            std::fprintf(stderr, "%s\n", error->c_str());
            return 1;
        }
        std::printf("%d shots, %.1f s plus the end card", static_cast<int>(result.cut.clips.size()),
                    static_cast<double>(result.cut.bodyFrames()) / session.project().frameRate.perSecond());
        if (result.bpm > 0.0) std::printf(", music at %.1f BPM", result.bpm);
        if (session.project().cuts.size() > 1) std::printf(" (cut \"%s\")", session.cut().id.c_str());
        std::printf("\n");
        if (result.dropFrame >= 0) {
            const double fps = session.project().frameRate.perSecond();
            std::printf("The fast part starts on the music's drop: %.1f s into the edit, %.1f s into the music\n",
                        static_cast<double>(result.dropFrame) / fps, result.musicIn.seconds() + static_cast<double>(result.dropFrame) / fps);
        }
        std::printf("Saved %s\n", autoOutput.empty() ? autoProject.c_str() : autoOutput.c_str());
        if (const std::string chapters = tbr::youtubeChapters(result.chapters, session.project().frameRate); !chapters.empty()) {
            std::printf("YouTube chapters:\n%s", chapters.c_str());
        }
        return 0;
    }

    if (*spotCommand) {
        tbr::EditSession session;
        if (const auto error = session.open(tbr::pathFromUtf8(spotProject))) {
            std::fprintf(stderr, "%s\n", error->c_str());
            return 1;
        }
        tbr::Spotlight spot = session.project().spotlight;
        const auto onOff = [](const std::string& text, bool& to, const char* flag) {
            if (text.empty()) return true;
            if (text == "on" || text == "yes" || text == "true") to = true;
            else if (text == "off" || text == "no" || text == "false") to = false;
            else {
                std::fprintf(stderr, "%s must be on or off\n", flag);
                return false;
            }
            return true;
        };
        if (!onOff(spotBeatSync, spot.beatSync, "--beat-sync") || !onOff(spotColdOpen, spot.coldOpen, "--cold-open")) return 2;
        if (!spotCharacter.empty()) spot.character = spotCharacter;
        if (!spotSubtitle.empty()) spot.subtitle = spotSubtitle;
        if (!spotPortrait.empty()) {
            std::error_code portraitError;
            const std::filesystem::path portrait = std::filesystem::absolute(tbr::pathFromUtf8(spotPortrait), portraitError);
            if (portraitError || !std::filesystem::is_regular_file(portrait, portraitError)) {
                std::fprintf(stderr, "--portrait: cannot find %s\n", spotPortrait.c_str());
                return 2;
            }
            spot.portrait = portrait;
        }
        if (spotOpacity != 0.0) {
            if (!(spotOpacity >= 0.2 && spotOpacity <= 1.0)) {
                std::fprintf(stderr, "--opacity must be between 0.2 and 1\n");
                return 2;
            }
            spot.portraitOpacity = spotOpacity;
        }
        if (spotEndCard != 0.0) {
            if (!(spotEndCard >= 1.0 && spotEndCard <= 30.0)) {
                std::fprintf(stderr, "--end-card must be between 1 and 30 seconds\n");
                return 2;
            }
            spot.endCardSeconds = spotEndCard;
        }
        if (!spotReveal.empty()) {
            const auto reveal = tbr::parseRevealStyle(spotReveal);
            if (!reveal) {
                std::fprintf(stderr, "--reveal must be slash, strip, freeze or torn\n");
                return 2;
            }
            spot.reveal = *reveal;
        }
        if (!spotIntensity.empty()) {
            if (spotIntensity == "calm") spot.intensity = tbr::Intensity::Calm;
            else if (spotIntensity == "punchy") spot.intensity = tbr::Intensity::Punchy;
            else if (spotIntensity == "wild") spot.intensity = tbr::Intensity::Wild;
            else {
                std::fprintf(stderr, "--intensity must be calm, punchy or wild\n");
                return 2;
            }
        }
        if (!spotLook.empty()) {
            if (spotLook == "clean") spot.look = tbr::SpotlightLook::Clean;
            else if (spotLook == "metal") spot.look = tbr::SpotlightLook::Metal;
            else if (spotLook == "arcade") spot.look = tbr::SpotlightLook::Arcade;
            else {
                std::fprintf(stderr, "--look must be clean, metal or arcade\n");
                return 2;
            }
        }
        if (spotCutSpeed != 0.0) {
            if (!tbr::validCutSpeed(spotCutSpeed)) {
                std::fprintf(stderr, "--cut-speed must be 0.5, 1, 2 or 4\n");
                return 2;
            }
            spot.cutSpeed = spotCutSpeed;
        }
        if (!spotMoves.empty()) {
            if (!spotKeepMoves) spot.moves.clear();
            for (const std::string& text : spotMoves) {
                std::string id;
                for (int n = 1;; ++n) {
                    id = "m" + std::to_string(n);
                    if (std::none_of(spot.moves.begin(), spot.moves.end(), [&](const tbr::Move& m) { return m.id == id; })) break;
                }
                const tbr::MoveParse parsed = tbr::parseMoveText(text, session.project(), id);
                if (!parsed.move) {
                    std::fprintf(stderr, "--move: %s\n", parsed.error.c_str());
                    return 2;
                }
                if (spot.moves.size() >= tbr::kMaxMoves) {
                    std::fprintf(stderr, "a spotlight can have at most %d moves\n", static_cast<int>(tbr::kMaxMoves));
                    return 2;
                }
                spot.moves.push_back(*parsed.move);
            }
        }
        if (!spotThenMusic.empty()) {
            std::vector<std::filesystem::path> songs;
            for (const std::string& text : spotThenMusic) {
                std::error_code ec;
                const std::filesystem::path file = std::filesystem::absolute(tbr::pathFromUtf8(text), ec);
                if (ec || !std::filesystem::is_regular_file(file, ec)) {
                    std::fprintf(stderr, "--then-music: no file \"%s\"\n", text.c_str());
                    return 2;
                }
                songs.push_back(file);
            }
            if (session.project().music.empty()) {
                std::fprintf(stderr, "--then-music: the project has no first song\n");
                return 2;
            }
            if (songs.size() > tbr::kMaxMoreMusic || !session.setMoreMusic(songs)) {
                std::fprintf(stderr, "--then-music: at most %d songs after the first\n", static_cast<int>(tbr::kMaxMoreMusic));
                return 2;
            }
        }
        if (spotCrossfade != -1.0 && (!(spotCrossfade >= 0.0 && spotCrossfade <= 4.0) || !session.setMusicCrossfade(spotCrossfade))) {
            std::fprintf(stderr, "--crossfade must be between 0 and 4 seconds\n");
            return 2;
        }
        if (!spotLinks.empty()) {
            std::vector<tbr::Link> links;
            for (const std::string& text : spotLinks) {
                const auto link = tbr::parseLinkText(text);
                if (!link) {
                    std::fprintf(stderr, "--link: \"%s\" is not a web address\n", text.c_str());
                    return 2;
                }
                links.push_back(*link);
            }
            if (links.size() > tbr::kMaxLinks || !session.setLinks(links)) {
                std::fprintf(stderr, "--link: at most %d links\n", static_cast<int>(tbr::kMaxLinks));
                return 2;
            }
        }
        if (!session.setSpotlight(spot) || !session.setMode(tbr::ProjectMode::Spotlight)) {
            std::fprintf(stderr, "%s\n", tbr::validateProject(session.project()).c_str());
            return 1;
        }
        if (const auto error = session.save()) {
            std::fprintf(stderr, "%s\n", error->c_str());
            return 1;
        }
        std::size_t clips = 0;
        for (const tbr::Move& move : spot.moves) clips += move.instances.size();
        std::printf("Spotlight of %s: %d moves, %d clips. Saved %s\n", spot.character.empty() ? "(no name yet)" : spot.character.c_str(),
                    static_cast<int>(spot.moves.size()), static_cast<int>(clips), spotProject.c_str());
        return 0;
    }

    if (*logCommand) {
        tbr::EditSession session;
        if (const auto error = session.open(tbr::pathFromUtf8(logProject))) {
            std::fprintf(stderr, "%s\n", error->c_str());
            return 1;
        }
        tbr::DevLog log = session.project().devlog;
        // A video by its id, its file name or its whole path.
        const auto sourceId = [&](const std::string& text) -> std::string {
            for (const tbr::ProjectSource& source : session.project().sources) {
                if (source.id == text || tbr::pathToUtf8(source.file.filename()) == text || tbr::pathToUtf8(source.file) == text) return source.id;
            }
            std::error_code ec;
            const std::filesystem::path wanted = std::filesystem::absolute(tbr::pathFromUtf8(text), ec);
            for (const tbr::ProjectSource& source : session.project().sources) {
                if (!ec && std::filesystem::equivalent(source.file, wanted, ec)) return source.id;
            }
            return {};
        };
        if (!logRecording.empty()) {
            log.recording = sourceId(logRecording);
            if (log.recording.empty()) {
                std::fprintf(stderr, "--recording: \"%s\" is not one of the project's videos (add it with new, or in the app)\n", logRecording.c_str());
                return 2;
            }
        }
        if (log.recording.empty() && !session.project().sources.empty()) log.recording = session.project().sources.front().id;
        if (!logCutaways.empty()) {
            log.cutaways.clear();
            for (const std::string& text : logCutaways) {
                const std::string id = sourceId(text);
                if (id.empty()) {
                    std::fprintf(stderr, "--cutaway: \"%s\" is not one of the project's videos\n", text.c_str());
                    return 2;
                }
                log.cutaways.push_back(id);
            }
        }
        if (!logEpisode.empty()) log.episode = logEpisode;
        if (!logChapters.empty()) {
            log.chapters.clear();
            for (const std::string& text : logChapters) {
                const std::size_t at = text.rfind('@');
                const auto time = at == std::string::npos ? std::nullopt : tbr::parseClockTime(text.substr(at + 1));
                if (!time) {
                    std::fprintf(stderr, "--chapter: \"%s\" should be TITLE@TIME, like \"Bosses@4:05\"\n", text.c_str());
                    return 2;
                }
                log.chapters.push_back({text.substr(0, at), *time});
            }
            std::stable_sort(log.chapters.begin(), log.chapters.end(), [](const auto& a, const auto& b) { return a.at < b.at; });
            if (log.chapters.size() > tbr::kMaxDevLogChapters) {
                std::fprintf(stderr, "--chapter: at most %d chapters\n", static_cast<int>(tbr::kMaxDevLogChapters));
                return 2;
            }
        }
        if (logHook == "auto") {
            log.hookIn = log.hookOut = tbr::Time{};
        } else if (!logHook.empty()) {
            const std::size_t dash = logHook.find('-');
            const auto in = dash == std::string::npos ? std::nullopt : tbr::parseClockTime(logHook.substr(0, dash));
            const auto out = dash == std::string::npos ? std::nullopt : tbr::parseClockTime(logHook.substr(dash + 1));
            if (!in || !out || *out <= *in) {
                std::fprintf(stderr, "--hook: \"%s\" should be IN-OUT, like 2:10-2:14, or auto\n", logHook.c_str());
                return 2;
            }
            log.hookIn = *in;
            log.hookOut = *out;
        }
        if (logSilence != 0.0) log.silenceSeconds = logSilence;
        if (logDuck != 0.0) log.musicDuckDb = logDuck;
        if (logEndCard != 0.0) log.endCardSeconds = logEndCard;
        const auto setSwitch = [&](const std::string& name, bool value) {
            bool* to = name == "hook" ? &log.hook : name == "title" ? &log.titleCard : name == "trim" ? &log.trimSilences
                     : name == "zoom" ? &log.zoomPunches : name == "cutaways" ? &log.useCutaways : name == "music" ? &log.musicBed
                     : name == "chapters" ? &log.chapterCards : name == "bar" ? &log.progressBar : name == "lowerthird" ? &log.episodeLowerThird
                     : name == "captions" ? &log.captions : nullptr;
            if (!to) {
                std::fprintf(stderr, "--off/--on: no option \"%s\" (hook, title, trim, zoom, cutaways, music, chapters, bar, lowerthird, captions)\n",
                             name.c_str());
                return false;
            }
            *to = value;
            return true;
        };
        // Words first, so that --off captions still wins.
        if (logHear || !logWords.empty()) {
            const tbr::ProjectSource* recording = session.project().findSource(log.recording);
            if (!recording) {
                std::fprintf(stderr, "--hear-words/--words: the dev log has no recording yet (--recording)\n");
                return 2;
            }
            std::vector<tbr::CaptionWord> words;
            if (!logWords.empty()) {
                if (const std::string error = tbr::readSubtitleWords(tbr::pathFromUtf8(logWords), words); !error.empty()) {
                    std::fprintf(stderr, "--words: %s\n", error.c_str());
                    return 2;
                }
            } else {
                const std::filesystem::path model = tbr::speechModelToUse(tbr::pathFromUtf8(logModel));
                if (model.empty()) {
                    std::fprintf(stderr, "--hear-words: no speech model. Download %s from %s and pass it with --model, or download it in the app\n",
                                 tbr::editor::defaultSpeechModel().fileName, tbr::editor::defaultSpeechModel().url);
                    return 2;
                }
                int shown = -1;
                const tbr::editor::Transcript heard = tbr::editor::transcribe(recording->file, model, [&](double done) {
                    const int percent = static_cast<int>(done * 100.0);
                    if (percent / 10 != shown / 10) {
                        std::fprintf(stderr, "%3d %%", percent);
                        shown = percent;
                    }
                    return true;
                });
                std::fprintf(stderr, "\n");
                if (!heard.error.empty()) {
                    std::fprintf(stderr, "--hear-words: %s\n", heard.error.c_str());
                    return 1;
                }
                words = heard.words;
            }
            log.words = std::move(words);
            log.wordsFrom = recording->file;
            log.captions = true;
            std::printf("%d words for the captions\n", static_cast<int>(log.words.size()));
        }
        for (const std::string& name : logOff) {
            if (!setSwitch(name, false)) return 2;
        }
        for (const std::string& name : logOn) {
            if (!setSwitch(name, true)) return 2;
        }
        if (!logThenMusic.empty()) {
            std::vector<std::filesystem::path> songs;
            for (const std::string& text : logThenMusic) {
                std::error_code ec;
                const std::filesystem::path file = std::filesystem::absolute(tbr::pathFromUtf8(text), ec);
                if (ec || !std::filesystem::is_regular_file(file, ec)) {
                    std::fprintf(stderr, "--then-music: no file \"%s\"\n", text.c_str());
                    return 2;
                }
                songs.push_back(file);
            }
            if (session.project().music.empty() || songs.size() > tbr::kMaxMoreMusic || !session.setMoreMusic(songs)) {
                std::fprintf(stderr, "--then-music: needs a first song, and at most %d after it\n", static_cast<int>(tbr::kMaxMoreMusic));
                return 2;
            }
        }
        if (!logLinks.empty()) {
            std::vector<tbr::Link> links;
            for (const std::string& text : logLinks) {
                const auto link = tbr::parseLinkText(text);
                if (!link) {
                    std::fprintf(stderr, "--link: \"%s\" is not a web address\n", text.c_str());
                    return 2;
                }
                links.push_back(*link);
            }
            if (links.size() > tbr::kMaxLinks || !session.setLinks(links)) {
                std::fprintf(stderr, "--link: at most %d links\n", static_cast<int>(tbr::kMaxLinks));
                return 2;
            }
        }
        if (!session.setDevLog(log) || !session.setMode(tbr::ProjectMode::DevLog)) {
            std::fprintf(stderr, "%s\n", tbr::validateProject(session.project()).c_str());
            return 1;
        }
        if (const auto error = session.save()) {
            std::fprintf(stderr, "%s\n", error->c_str());
            return 1;
        }
        const tbr::ProjectSource* recording = session.project().findSource(log.recording);
        std::printf("Dev log%s%s from %s, %d chapters. Saved %s\n", log.episode.empty() ? "" : " ", log.episode.c_str(),
                    recording ? tbr::pathToUtf8(recording->file.filename()).c_str() : "(no recording yet)", static_cast<int>(log.chapters.size()),
                    logProject.c_str());
        return 0;
    }

    if (*makeCommand) {
        make.folder = tbr::pathFromUtf8(makeFolder);
        make.thumbnail = !makeNoThumbnail;
        for (std::size_t start = 0; start <= makePresets.size() && !makePresets.empty();) {
            const std::size_t comma = std::min(makePresets.find(',', start), makePresets.size());
            if (comma > start) make.presetIds.push_back(makePresets.substr(start, comma - start));
            start = comma + 1;
        }
        const auto pass = [](std::vector<std::string>& to, const char* flag, const std::string& value) {
            if (!value.empty()) to.insert(to.end(), {flag, value});
        };
        const auto number = [](double value) { return value > 0.0 ? std::to_string(value) : std::string(); };
        pass(make.newArgs, "--song", makeSong);
        pass(make.newArgs, "--artist", makeArtist);
        pass(make.newArgs, "--album", makeAlbum);
        pass(make.newArgs, "--trim-top", number(makeTrim.top));
        pass(make.newArgs, "--trim-bottom", number(makeTrim.bottom));
        pass(make.newArgs, "--trim-left", number(makeTrim.left));
        pass(make.newArgs, "--trim-right", number(makeTrim.right));
        for (const std::string& cover : makeCovers) pass(make.newArgs, "--cover", cover);
        for (const std::string& area : makeIgnore) pass(make.newArgs, "--ignore", area);
        for (const std::string& sound : makeSounds) pass(make.newArgs, "--sound", sound);
        if (!makeKeepHud) make.newArgs.emplace_back("--detect-hud");
        make.seed = makeSeed;
        pass(make.autoArgs, "--length", makeLength < 0.0 ? std::string("-1") : number(makeLength));
        pass(make.autoArgs, "--bpm", number(makeBpm));
        if (makeBarShift > 0) pass(make.autoArgs, "--bar-shift", std::to_string(makeBarShift));
        pass(make.autoArgs, "--hud", makeHud);
        if (makeNoCard) make.autoArgs.emplace_back("--no-studio-card");
        {
            const auto makeRoot = tbr::findResourceRoot(tbr::pathFromUtf8(rootText));
            const std::filesystem::path makeBrand = brandFileFor(brandText, makeRoot);
            if (const tbr::BrandLoadResult brand = tbr::loadBrandConfig(makeBrand); brand.ok()) make.filePrefix = tbr::exportPrefix(*brand.config);
        }
        pass(make.commonArgs, "--root", rootText);
        pass(make.commonArgs, "--brand", brandText);
        if (backend != "auto") pass(make.commonArgs, "--backend", backend);
        return tbr::makeAll(make);
    }

    if (*thumbCommand) {
        const auto resourceRoot = tbr::findResourceRoot(tbr::pathFromUtf8(rootText));
        const std::filesystem::path brandPath =
            brandFileFor(brandText, resourceRoot);
        std::optional<tbr::Project> thumbFor;
        if (!thumbProject.empty()) {
            tbr::ProjectLoadResult loaded = tbr::loadProject(tbr::pathFromUtf8(thumbProject));
            if (!loaded.ok()) {
                std::fprintf(stderr, "%s\n", loaded.error.c_str());
                return 1;
            }
            thumbFor = std::move(*loaded.project);
        }
        const tbr::BrandLoadResult brand = projectBrand(brandPath, thumbFor ? &*thumbFor : nullptr);
        if (!brand.ok()) {
            std::fprintf(stderr, "%s\n", brand.error.c_str());
            return 1;
        }
        tbr::graphics::BoxArtOptions options;
        options.turnDegrees = thumbTurn;
        char separator = 0;
        if (std::sscanf(thumbSize.c_str(), "%d%c%d", &options.width, &separator, &options.height) != 3 ||
            (separator != 'x' && separator != 'X')) {
            std::fprintf(stderr, "--size must look like 1280x720\n");
            return 1;
        }
        options.headline = thumbHeadline;
        std::replace(options.headline.begin(), options.headline.end(), '|', '\n');
        std::string error;
        const tbr::media::Image image = tbr::graphics::renderBoxArt(*brand.config, options, error);
        if (image.empty()) {
            std::fprintf(stderr, "%s\n", error.c_str());
            return 1;
        }
        if (error = tbr::media::savePng(image, tbr::pathFromUtf8(thumbOutput)); !error.empty()) {
            std::fprintf(stderr, "%s\n", error.c_str());
            return 1;
        }
        std::printf("Wrote %s (%d x %d)\n", thumbOutput.c_str(), image.width, image.height);
        return 0;
    }

    if (*setCommand) {
        const auto resourceRoot = tbr::findResourceRoot(tbr::pathFromUtf8(rootText));
        const tbr::ProjectLoadResult loaded = tbr::loadProject(tbr::pathFromUtf8(setProject));
        if (!loaded.ok()) {
            std::fprintf(stderr, "%s\n", loaded.error.c_str());
            return 1;
        }
        const tbr::BrandLoadResult brand = projectBrand(brandFileFor(brandText, resourceRoot), &*loaded.project);
        if (!brand.ok()) {
            std::fprintf(stderr, "%s\n", brand.error.c_str());
            return 1;
        }
        tbr::HeadlessGpu headless;
        if (const std::string error = headless.start(backend); !error.empty()) {
            std::fprintf(stderr, "%s\n", error.c_str());
            return 1;
        }
        tbr::ThumbnailOptions options;
        options.cutId = setCut;
        options.folder = tbr::pathFromUtf8(setFolder);
        options.words = setWords;
        std::replace(options.words.begin(), options.words.end(), '|', '\n');
        options.set = setNumber - 1;
        options.frame = setFrame;
        options.places = setPlaces;
        options.progress = [](double done) {
            std::printf("progress %.2f\n", done);
            std::fflush(stdout);
            return true;
        };
        const tbr::ThumbnailSet made = tbr::makeThumbnails(*loaded.project, *brand.config, options);
        for (const std::string& warning : made.warnings) std::fprintf(stderr, "warning: %s\n", warning.c_str());
        if (!made.error.empty()) {
            std::fprintf(stderr, "%s\n", made.error.c_str());
            tbr::log::toFile(tbr::log::Level::Error, "thumbnails failed: " + made.error);
            return 1;
        }
        for (const tbr::ThumbnailFile& file : made.files) std::printf("Wrote %s\n", tbr::pathToUtf8(file.file).c_str());
        return 0;
    }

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
            brandFileFor(brandText, resourceRoot);
        const tbr::BrandLoadResult brand = projectBrand(brandPath, &*loaded.project);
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
        if (const auto zonesFile = resourceRoot.value_or(std::filesystem::path{}) / "config" / "safe_zones.json";
            std::filesystem::exists(zonesFile)) {
            tbr::SafeZonesResult zones = tbr::loadSafeZones(zonesFile);
            if (!zones.warning.empty()) std::fprintf(stderr, "warning: %s\n", zones.warning.c_str());
            options.safeZones = std::move(zones.zones);
        }
        if (resourceRoot) options.soundFolder = *resourceRoot / "assets" / "sfx";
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
        {
            using tbr::log::Level;
            tbr::log::toFile(Level::Info, std::format("render: project {}, cut \"{}\", format {}, {}, {}, quality {}, encoder \"{}\"",
                                                      renderProject, renderCutId, renderPreset, renderProRes ? "ProRes" : "H.264",
                                                      renderDraft ? "draft" : "master", renderQuality, renderEncoder));
            tbr::log::toFile(Level::Info, std::format("render: to {}, GPU {}, brand {}", renderOutput,
                                                      headless.device().rendererName(), tbr::pathToUtf8(brandPath)));
            if (renderStill >= 0) {
                tbr::log::toFile(Level::Info, std::format("render: still frame {}", renderStill));
            } else if (renderFirst > 0 || renderCount > 0) {
                tbr::log::toFile(Level::Info, std::format("render: frames from {}, count {}", renderFirst, renderCount));
            }
        }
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
        for (const std::string& warning : report.warnings) {
            std::fprintf(stderr, "warning: %s\n", warning.c_str());
            tbr::log::toFile(tbr::log::Level::Warning, warning);
        }
        if (!error.empty()) {
            std::fprintf(stderr, "%s\n", error.c_str());
            tbr::log::toFile(tbr::log::Level::Error, "render failed: " + error);
            return 1;
        }
        tbr::log::toFile(tbr::log::Level::Info,
                         std::format("render: done, {} frames, {} audio samples, encoder {}, {:.1f} LUFS, true peak {:.1f} dBTP",
                                     report.framesWritten, report.audioFramesWritten, report.videoEncoder,
                                     report.loudnessLufs, report.truePeakDb));
        if (renderStill >= 0) {
            std::printf("Wrote %s (%s, %s)\n", renderOutput.c_str(), renderPreset.c_str(), headless.device().rendererName());
        } else {
            std::printf("Wrote %s\n  %lld frames, %lld audio samples, %s, encoder %s, GPU %s\n", renderOutput.c_str(),
                        static_cast<long long>(report.framesWritten), static_cast<long long>(report.audioFramesWritten),
                        renderPreset.c_str(), report.videoEncoder.c_str(), headless.device().rendererName());
            if (report.loudnessMeasured) {
                std::printf("  sound: %.1f LUFS, true peak %.1f dBTP\n", report.loudnessLufs, report.truePeakDb);
            } else {
                std::printf("  sound: silent\n");
            }
            // The report beside the movie: which version this is and how it was made.
            const std::filesystem::path moviePath = tbr::pathFromUtf8(renderOutput);
            const tbr::Cut* cut = renderCutId.empty() ? &loaded.project->cuts.front() : loaded.project->findCut(renderCutId);
            tbr::ExportReport summary;
            summary.programVersion = tbr::kVersionString;
            summary.writtenUtc = tbr::utcNow();
            summary.file = tbr::pathToUtf8(moviePath.filename());
            summary.project = loaded.project->name;
            summary.cut = cut ? cut->id : renderCutId;
            summary.seed = cut ? loaded.project->timingOf(*cut).seed : loaded.project->seed;
            summary.preset = std::string(preset->id);
            summary.width = preset->width;
            summary.height = preset->height;
            summary.framesPerSecond = loaded.project->frameRate.perSecond();
            summary.frames = report.framesWritten;
            summary.seconds = static_cast<double>(report.framesWritten) / summary.framesPerSecond;
            summary.container = renderProRes ? "mov" : "mp4";
            summary.videoEncoder = report.videoEncoder;
            summary.draft = renderDraft;
            summary.gpu = headless.device().rendererName();
            summary.hasSound = report.loudnessMeasured;
            summary.loudnessLufs = report.loudnessLufs;
            summary.truePeakDb = report.truePeakDb;
            summary.warnings = report.warnings;
            if (cut) {
                for (const tbr::Chapter& chapter : cut->chapters) {
                    summary.chapters.push_back({chapter.title, static_cast<double>(chapter.frame) / loaded.project->frameRate.perSecond()});
                }
                summary.youtubeChapters = tbr::youtubeChapters(cut->chapters, loaded.project->frameRate);
                summary.description = tbr::videoDescription(*loaded.project, *cut);
            }
            std::filesystem::path reportPath = moviePath;
            reportPath.replace_extension(".json");
            if (std::ofstream stream(reportPath, std::ios::binary); !(stream << tbr::exportReportToJson(summary))) {
                std::fprintf(stderr, "warning: could not write the report %s\n", tbr::pathToUtf8(reportPath).c_str());
            }
            // The description beside it, ready to paste into YouTube.
            if (!summary.description.empty()) {
                std::filesystem::path descriptionPath = moviePath;
                descriptionPath.replace_extension(".txt");
                if (std::ofstream stream(descriptionPath, std::ios::binary); !(stream << summary.description)) {
                    std::fprintf(stderr, "warning: could not write the description %s\n", tbr::pathToUtf8(descriptionPath).c_str());
                }
            }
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

    if (*momentsCommand) {
        const tbr::analysis::AnalyzeResult analyzed = tbr::analysis::analyzeFootage(tbr::pathFromUtf8(momentsFile));
        if (!analyzed.ok()) {
            std::fprintf(stderr, "%s\n", analyzed.error.c_str());
            return 1;
        }
        const tbr::analysis::FootageAnalysis& footage = *analyzed.analysis;
        std::printf("Best moments (the automatic editor cuts to these):\n");
        int shown = 0;
        for (const tbr::analysis::Moment& moment : tbr::analysis::findMoments(footage, tbr::Time::fromSecondsRounded(1.0))) {
            std::printf("  %7.2f s   score %.2f\n", moment.peak.seconds(), moment.score);
            if (++shown == 12) break;
        }
        {
            // Where the movement is, left to right, over the whole capture.
            std::array<double, 16> strips{};
            for (const tbr::analysis::FootageWindow& w : footage.windows) {
                if (!w.usable) continue;
                for (std::size_t i = 0; i < strips.size(); ++i) strips[i] += static_cast<double>(w.columns[i]);
            }
            double total = 0;
            for (const double v : strips) total += v;
            std::printf("\nWhere the movement is, left to right (percent):\n ");
            for (const double v : strips) std::printf(" %2.0f", total > 0 ? 100.0 * v / total : 0.0);
            std::printf("\n");
            if (const auto hero = footage.heroPosition()) {
                std::printf("The hero is usually %.0f%% of the way across; vertical crops stay close to that.\n", 100.0 * *hero);
            } else {
                std::printf("No part of the picture stands out as the hero's place; crops follow the action.\n");
            }
        }
        std::printf("\n   time  score  movement  travel  flash  sound   hero\n");
        for (std::size_t i = 0; i < footage.windows.size(); ++i) {
            const tbr::analysis::FootageWindow& w = footage.windows[i];
            std::printf("%7.2f  %5.2f  %8.2f  %6.2f  %5.2f  %5.2f  %5.2f%s\n", static_cast<double>(i) * footage.windowLength.seconds(),
                        static_cast<double>(w.intensity), static_cast<double>(w.motion), static_cast<double>(w.travel),
                        static_cast<double>(w.flash), static_cast<double>(w.sound), static_cast<double>(w.heroX),
                        w.usable ? "" : "   (not used: still or black)");
        }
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
        brandFileFor(brandText, root);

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
    options.screenshotPanel = screenshotPanel;
    options.screenshotTimelineZoom = screenshotTimelineZoom;
    options.screenshotPictureZoom = screenshotPictureZoom;
    options.screenshotTextSize = screenshotTextSize;
    options.autoPlay = autoPlay;
    return tbr::runStudio(options);
}
