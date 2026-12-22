#include "editor/AutoEditJob.hpp"

#include "core/PathText.hpp"
#include "editor/DevLogEditor.hpp"
#include "editor/MusicPlan.hpp"
#include "media/AudioReader.hpp"
#include "media/MediaInfo.hpp"

#include <algorithm>
#include <memory>

namespace tbr::editor {

std::vector<analysis::MaskRect> maskPreset(MaskPreset preset) {
    switch (preset) {
        case MaskPreset::TopAndBottomBars: return {{0.0, 0.0, 1.0, 0.12}, {0.0, 0.88, 1.0, 0.12}};
        case MaskPreset::Corners:
            return {{0.0, 0.0, 0.28, 0.16}, {0.72, 0.0, 0.28, 0.16}, {0.0, 0.84, 0.28, 0.16}, {0.72, 0.84, 0.28, 0.16}};
        case MaskPreset::None:
        default: return {};
    }
}

namespace {

namespace fs = std::filesystem;

/// Joined music is made this long, then trimmed to the edit: far more than
/// any video here needs.
constexpr std::int64_t kLongestJoinedSeconds = 30 * 60;

/// Reads a song and finds its beats. Up to ten minutes of it are heard,
/// which bounds the memory; a longer song is joined (or looped) sooner.
std::string listenToSong(const fs::path& file, double forcedBpm, int downbeatShift, SongBeats& song) {
    const media::ProbeResult probed = media::probe(file);
    if (!probed.ok()) return probed.error;
    std::string error;
    std::unique_ptr<media::AudioReader> reader = media::AudioReader::open(*probed.info, error);
    if (!reader) return error;
    constexpr std::size_t kMaxFrames = 48000u * 600u;
    std::vector<float> mono, chunk(8192 * 2);
    for (;;) {
        const std::size_t got = reader->read(chunk.data(), 8192);
        for (std::size_t i = 0; i < got; ++i) mono.push_back(0.5f * (chunk[i * 2] + chunk[i * 2 + 1]));
        if (got < 8192 || mono.size() >= kMaxFrames) break;
    }
    if (!reader->error().empty()) return reader->error();
    analysis::BeatOptions beatOptions;
    beatOptions.forcedBpm = forcedBpm;
    song.beats = analysis::trackBeats(mono, beatOptions);
    analysis::shiftDownbeat(song.beats, downbeatShift);
    song.length = std::min(probed.info->duration, Time::fromSeconds(600));
    return {};
}

/// The joined music, trimmed to the edit; empty when it is just the first song as it is.
std::vector<MusicPiece> finishPlan(const JoinedMusic& joined, Time musicIn, const Cut& cut, Rate rate) {
    std::vector<MusicPiece> plan = joined.pieces;
    const Time videoEnd = musicIn + rate.timeOf(cut.totalFrames());
    trimMusicPlan(plan, videoEnd);
    if (isPlainPlan(plan)) plan.clear();
    return plan;
}

}  // namespace

AutoEditJobResult runAutoEdit(const AutoEditJobOptions& options) {
    AutoEditJobResult result;
    const Project& project = options.project;
    const auto report = [&](double progress, const std::string& stage) {
        return !options.progress || options.progress(progress, stage);
    };
    if (project.sources.empty()) {
        result.error = "add some footage first";
        return result;
    }

    // Footage takes nearly all the time, so it gets 85 % of the progress bar.
    std::vector<std::unique_ptr<analysis::FootageAnalysis>> analyses;
    std::vector<AutoEditSource> sources;
    const auto count = static_cast<double>(project.sources.size());
    const bool spotlight = project.mode == ProjectMode::Spotlight;
    const bool devlog = project.mode == ProjectMode::DevLog;
    std::string recordingId = project.devlog.recording;
    if (devlog && recordingId.empty()) recordingId = project.sources.front().id;
    // A spotlight shows only the clips marked for its moves: only their videos need watching.
    // A dev log watches its cut-aways (the recording is followed by its sound).
    const auto needed = [&](const std::string& id) {
        if (devlog) {
            if (!project.devlog.useCutaways || id == recordingId) return false;
            const auto& chosen = project.devlog.cutaways;
            return chosen.empty() || std::find(chosen.begin(), chosen.end(), id) != chosen.end();
        }
        if (!spotlight) return true;
        for (const Move& move : project.spotlight.moves) {
            for (const MoveInstance& instance : move.instances) {
                if (instance.source == id) return true;
            }
        }
        return false;
    };
    for (std::size_t i = 0; i < project.sources.size(); ++i) {
        const ProjectSource& source = project.sources[i];
        if (!needed(source.id)) continue;
        const std::string stage = "Watching " + pathToUtf8(source.file.filename());
        if (!report(0.85 * static_cast<double>(i) / count, stage)) {
            result.error = "canceled";
            return result;
        }
        analysis::AnalyzeOptions analyze;
        analyze.masks = options.masks;
        // Whatever is trimmed away will never be seen, so it must not count as action either.
        const EdgeTrim& trim = source.trim;
        if (trim.top > 0) analyze.masks.push_back({0.0, 0.0, 1.0, trim.top});
        if (trim.bottom > 0) analyze.masks.push_back({0.0, 1.0 - trim.bottom, 1.0, trim.bottom});
        if (trim.left > 0) analyze.masks.push_back({0.0, 0.0, trim.left, 1.0});
        if (trim.right > 0) analyze.masks.push_back({1.0 - trim.right, 0.0, trim.right, 1.0});
        // Blurred areas cannot show action, and the areas marked as not action are not judged.
        for (const CoverRect& area : source.covers) analyze.masks.push_back({area.x, area.y, area.width, area.height});
        for (const CoverRect& area : source.ignore) analyze.masks.push_back({area.x, area.y, area.width, area.height});
        analyze.progress = [&](double p) { return report(0.85 * (static_cast<double>(i) + p) / count, stage); };
        analysis::AnalyzeResult analyzed = analysis::analyzeFootageCached(source.file, options.cacheDir, analyze);
        if (!analyzed.ok()) {
            result.error = analyzed.error;
            return result;
        }
        analyses.push_back(std::make_unique<analysis::FootageAnalysis>(std::move(*analyzed.analysis)));
        sources.push_back({source.id, analyses.back().get(), source.marks});
        result.skipped[source.id] = analyses.back()->unusableRanges();
    }

    AutoEditOptions edit;
    edit.profile = options.profile;
    edit.seed = options.seed;
    edit.frameRate = project.frameRate;
    edit.bodySeconds = options.bodySeconds;
    edit.callouts = options.callouts;
    edit.studioCard = options.studioCard;
    edit.noticeSeconds = options.noticeSeconds;
    // The transition choices are the project's own (Auto Edit: Transitions).
    edit.transitionAmount = project.edit.transitions;
    edit.transitionKinds = transitionPool(static_cast<TransitionStyle>(std::clamp(project.edit.transitionStyle, 0, kTransitionStyleCount - 1)),
                                          project.edit.transitionPick);
    edit.transitionLength = project.edit.transitionLength;
    edit.transitionSounds = project.edit.transitionSounds;
    edit.transitionAtDrop = project.edit.transitionAtDrop;
    edit.dropSeconds = project.edit.drop;
    // The song credit occupies the bottom of the frame for the first six seconds.
    if (!project.music.empty() && project.musicCredit.visible()) edit.calloutsNotBeforeSeconds = 6.0;
    if (options.keepLocked && options.cutIndex < project.cuts.size()) edit.keepLockedFrom = &project.cuts[options.cutIndex];

    Time musicLength{};
    // Several songs, or a spotlight (which can outlast one song), are joined
    // on bar lines into one long piece; the last song loops.
    const bool joinSongs = !project.music.empty() && (!project.moreMusic.empty() || spotlight || devlog);
    JoinedMusic joined;
    // A dev log without its music bed has no music to listen to.
    if (!project.music.empty() && !(devlog && !project.devlog.musicBed)) {
        std::vector<SongBeats> songs;
        const std::size_t songCount = 1 + (joinSongs ? project.moreMusic.size() : 0);
        for (std::size_t i = 0; i < songCount; ++i) {
            const fs::path& file = i == 0 ? project.music : project.moreMusic[i - 1];
            if (!report(0.86 + 0.08 * static_cast<double>(i) / static_cast<double>(songCount), "Listening to the music")) {
                result.error = "canceled";
                return result;
            }
            // The tempo typed by hand and the bar shift are the first song's.
            SongBeats song;
            if (std::string error = listenToSong(file, i == 0 ? options.forcedBpm : 0.0, i == 0 ? options.downbeatShift : 0, song);
                !error.empty()) {
                result.error = error;
                return result;
            }
            songs.push_back(std::move(song));
        }
        const analysis::BeatGrid& first = songs.front().beats;
        result.bpm = first.bpm;
        result.beatConfidence = first.confidence;
        if (first.beats.size() < 8) {
            result.notes.push_back("No steady beat was found in the music, so cuts follow an even 120 BPM pulse instead.");
        } else if (first.confidence < 0.3 && options.forcedBpm <= 0.0) {
            result.notes.push_back("The tempo of the music is uncertain. If cuts feel off the beat, enter the tempo by hand.");
        }
        if (joinSongs) {
            joined = joinMusic(songs, Time::fromSecondsRounded(project.musicCrossfadeSeconds), Time::fromSeconds(kLongestJoinedSeconds));
            edit.beats = joined.beats;
            musicLength = joined.length;
        } else {
            edit.beats = first;
            musicLength = songs.front().length;
        }
    }
    if (!report(0.95, "Cutting")) {
        result.error = "canceled";
        return result;
    }
    if (devlog) {
        const ProjectSource* source = project.findSource(recordingId);
        if (!source) {
            result.error = "choose the recording for the dev log";
            return result;
        }
        VoiceLevels levels;
        const std::string stage = "Listening to " + pathToUtf8(source->file.filename());
        if (std::string error = measureVoice(source->file, levels, [&](double p) { return report(0.95 + 0.04 * p, stage); });
            !error.empty()) {
            result.error = error;
            return result;
        }
        DevLogOptions look;
        look.seed = edit.seed;
        look.frameRate = edit.frameRate;
        look.recordingFile = source->file;
        const AutoEditSource recording{recordingId, nullptr, {}};
        DevLogResult made = devlogEdit(project.devlog, levels, recording, sources, look);
        if (!made.error.empty()) {
            result.error = made.error;
            return result;
        }
        result.cut = std::move(made.cut);
        result.musicIn = Time{};
        result.chapters = std::move(made.chapters);
        result.musicPlan = finishPlan(joined, result.musicIn, result.cut, project.frameRate);
        result.notes.insert(result.notes.end(), made.notes.begin(), made.notes.end());
        (void)report(1.0, "Done");
        return result;
    }
    if (spotlight) {
        SpotlightOptions look;
        look.seed = edit.seed;
        look.frameRate = edit.frameRate;
        look.beats = edit.beats;
        look.musicLength = musicLength;
        look.studioCard = edit.studioCard;
        look.endCardSeconds = project.spotlight.endCardSeconds;
        SpotlightResult made = spotlightEdit(project.spotlight, sources, look);
        if (!made.error.empty()) {
            result.error = made.error;
            return result;
        }
        result.cut = std::move(made.cut);
        result.musicIn = made.musicIn;
        result.chapters = std::move(made.chapters);
        result.musicPlan = finishPlan(joined, result.musicIn, result.cut, project.frameRate);
        result.notes.insert(result.notes.end(), made.notes.begin(), made.notes.end());
        (void)report(1.0, "Done");
        return result;
    }
    AutoEditResult edited = autoEdit(sources, edit);
    if (!edited.error.empty()) {
        result.error = edited.error;
        return result;
    }
    result.cut = std::move(edited.cut);
    result.musicIn = edited.musicIn;
    result.dropFrame = edited.dropFrame;
    result.musicPlan = finishPlan(joined, result.musicIn, result.cut, project.frameRate);
    result.notes.insert(result.notes.end(), edited.notes.begin(), edited.notes.end());
    (void)report(1.0, "Done");
    return result;
}

}  // namespace tbr::editor
