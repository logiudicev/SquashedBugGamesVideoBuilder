#include "editor/AutoEditJob.hpp"

#include "core/PathText.hpp"
#include "editor/DevLogEditor.hpp"
#include "editor/MusicPlan.hpp"
#include "media/AudioReader.hpp"
#include "media/MediaInfo.hpp"

#include "core/SpeedRamp.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>

namespace tbr::editor {

std::optional<std::size_t> sharpestRise(std::span<const float> mono) {
    constexpr std::size_t kBlock = 480;  // 10 ms
    const std::size_t blocks = mono.size() / kBlock;
    if (blocks < 3) return std::nullopt;
    std::vector<double> level(blocks);
    double loudest = 0.0;
    for (std::size_t b = 0; b < blocks; ++b) {
        double squares = 0.0;
        for (std::size_t i = 0; i < kBlock; ++i) squares += static_cast<double>(mono[b * kBlock + i]) * mono[b * kBlock + i];
        level[b] = std::sqrt(squares / static_cast<double>(kBlock));
        loudest = std::max(loudest, level[b]);
    }
    double biggest = 0.0;
    std::size_t at = 0;
    for (std::size_t b = 1; b < blocks; ++b) {
        if (level[b] - level[b - 1] > biggest) biggest = level[b] - level[b - 1], at = b;
    }
    // A hit is a real step up: a good part of the loudest level here, and not near silence.
    if (loudest < 0.01 || biggest < 0.25 * loudest) return std::nullopt;
    return at * kBlock;
}

void aimImpacts(Cut& cut, const Project& project) {
    const Rate rate = project.frameRate;
    if (!rate.exact()) return;
    struct Listener {
        std::unique_ptr<media::AudioReader> reader;  // null: the capture has no sound to hear
    };
    std::map<std::string, Listener> listeners;
    constexpr std::int64_t kReach = 9600;  // a fifth of a second either way
    std::vector<float> stereo(static_cast<std::size_t>(kReach) * 4), mono(static_cast<std::size_t>(kReach) * 2);
    for (Clip& clip : cut.clips) {
        const ImpactTiming timing = impactTiming(clip);
        // The freeze if there is one, else the blow the capture's sound is opened up for.
        const std::int64_t guess = timing.hold > 0 ? timing.at : clip.hitFrame;
        if (clip.locked || guess < 0 || guess >= clip.durationFrames || clip.ramp.enabled || clip.speed != 1.0) continue;
        const ProjectSource* source = project.findSource(clip.source);
        if (!source) continue;
        auto found = listeners.find(source->id);
        if (found == listeners.end()) {
            Listener listener;
            if (const media::ProbeResult probed = media::probe(source->file); probed.ok() && probed.info->audio) {
                std::string error;
                listener.reader = media::AudioReader::open(*probed.info, error);
            }
            found = listeners.emplace(source->id, std::move(listener)).first;
        }
        media::AudioReader* reader = found->second.reader.get();
        if (!reader) continue;
        const Time aimed = clip.sourceIn + rate.timeOf(guess);
        const std::int64_t from = std::max<std::int64_t>(0, rates::audio48k.indexAt(aimed) - kReach);
        if (!reader->seek(from)) continue;
        const std::size_t got = reader->read(stereo.data(), static_cast<std::size_t>(kReach) * 2);
        for (std::size_t i = 0; i < got; ++i) mono[i] = 0.5f * (stereo[i * 2] + stereo[i * 2 + 1]);
        const std::optional<std::size_t> rise = sharpestRise(std::span<const float>(mono.data(), got));
        if (!rise) continue;
        const Time hit = rates::audio48k.timeOf(from + static_cast<std::int64_t>(*rise));
        const std::int64_t at = rate.indexAt(rate.snapNearest(hit - clip.sourceIn));
        if (at < 0 || at >= clip.durationFrames) continue;
        clip.hitFrame = at;
        if (timing.hold <= 0) continue;
        // The freeze moves there too, while it stays clear of the cut into the shot and has room to catch up.
        const std::int64_t earliest = clip.transition.frames - clip.transition.frames / 2 + 2;
        if (at == timing.at || at < earliest || at + 2 * clip.impact.holdFrames >= clip.durationFrames) {
            clip.hitFrame = timing.at;
            continue;
        }
        const std::int64_t was = clip.timelineFrame + timing.at, now = clip.timelineFrame + at;
        clip.impact.atFrame = at;
        for (SoundEffect& effect : cut.soundEffects) {
            if (!effect.locked && effect.kind == SfxKind::Impact && effect.timelineFrame == was) effect.timelineFrame = now;
        }
    }
}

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

/// Joined music is made this long (or as long as the edit, if that is longer),
/// then trimmed to the edit.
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
    {
        // The captures compete for the same shots, so they are scored on one
        // scale. (A dev log's recording is no game: it does not set it.)
        std::vector<analysis::FootageAnalysis*> together;
        for (std::size_t i = 0; i < analyses.size(); ++i) {
            if (project.mode != ProjectMode::DevLog || sources[i].id != project.devlog.recording) together.push_back(analyses[i].get());
        }
        analysis::scoreTogether(together);
    }

    AutoEditOptions edit;
    edit.profile = options.profile;
    edit.seed = options.seed;
    edit.frameRate = project.frameRate;
    edit.bodySeconds = options.bodySeconds;
    const bool noLimit = options.bodySeconds < 0.0 && !spotlight && !devlog;
    if (noLimit) {
        edit.bodySeconds = std::clamp(footageSeconds(sources, project.edit.fightsOnly), 6.0, kLongestEdit);
        edit.allFootage = true;
    }
    edit.cameraAmount = project.edit.camera;
    edit.effectAmount = project.edit.effects;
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
    edit.fightsOnly = project.edit.fightsOnly;
    edit.dropSeconds = project.edit.drop;
    edit.impactAmount = project.edit.impacts;
    edit.hook = project.edit.hook;
    edit.hookRank = project.edit.opening;
    edit.hookText = project.edit.hookText;
    // The song credit occupies the bottom of the frame for the first six seconds.
    if (!project.music.empty() && project.musicCredit.visible()) edit.calloutsNotBeforeSeconds = 6.0;
    if (options.keepLocked && options.cutIndex < project.cuts.size()) edit.keepLockedFrom = &project.cuts[options.cutIndex];

    Time musicLength{};
    // Several songs, or a spotlight (which can outlast one song), are joined
    // on bar lines into one long piece; the last song loops.
    if (options.cutIndex < project.cuts.size()) {
        const EndCard& card = project.cuts[options.cutIndex].endCard;
        edit.endCardSeconds = card.enabled ? project.frameRate.timeOf(card.durationFrames).seconds() : 0.0;
    }
    // A song that ends before the video does loops too, instead of stopping under the title.
    bool tooShort = false;
    if (!project.music.empty() && !spotlight && !devlog) {
        const double body = edit.bodySeconds > 0.0 ? edit.bodySeconds : profileSeconds(edit.profile);
        if (const media::ProbeResult probed = media::probe(project.music); probed.ok()) tooShort = probed.info->duration.seconds() < body + edit.endCardSeconds + 4.0;
    }
    const bool joinSongs = !project.music.empty() && (!project.moreMusic.empty() || spotlight || devlog || tooShort);
    // A trailer with several songs changes song as it goes.
    const bool mixSongs = joinSongs && !spotlight && !devlog && !project.moreMusic.empty() && project.edit.songSeconds != 0.0;
    const Time songFade = Time::fromSecondsRounded(project.musicCrossfadeSeconds), songTurn = Time::fromSecondsRounded(std::max(project.edit.songSeconds, 0.0));
    const auto videoFor = [&](double body) { return Time::fromSecondsRounded(body + edit.endCardSeconds); };
    std::vector<SongBeats> songs;
    JoinedMusic joined;
    // A dev log without its music bed has no music to listen to.
    if (!project.music.empty() && !(devlog && !project.devlog.musicBed)) {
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
        if (mixSongs) {
            joined = mixMusic(songs, songFade, videoFor(edit.bodySeconds > 0.0 ? edit.bodySeconds : profileSeconds(edit.profile)), songTurn);
            edit.beats = joined.beats;
            edit.musicFromStart = true;
            if (edit.dropSeconds >= 0.0) {
                edit.dropSeconds = -1.0;
                result.notes.push_back("The big moment you set belongs to one song played through, so it is not used while the songs change.");
            }
            musicLength = joined.length;
        } else if (joinSongs) {
            joined = joinMusic(songs, Time::fromSecondsRounded(project.musicCrossfadeSeconds), std::max(Time::fromSeconds(kLongestJoinedSeconds), videoFor(std::max(edit.bodySeconds, 0.0)) + Time::fromSeconds(60)));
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
    if (mixSongs && edited.error.empty()) {
        // Made shorter than asked for (not enough footage): the songs are
        // shared out over the video there is, so that all of them are heard.
        const double asked = edit.bodySeconds > 0.0 ? edit.bodySeconds : profileSeconds(edit.profile);
        const double made = project.frameRate.timeOf(edited.cut.bodyFrames()).seconds();
        if (made < asked * 0.9 && project.edit.songSeconds < 0.0) {
            const JoinedMusic again = mixMusic(songs, songFade, videoFor(made), songTurn);
            AutoEditOptions shorter = edit;
            shorter.beats = again.beats;
            shorter.bodySeconds = made;
            AutoEditResult better = autoEdit(sources, shorter);
            if (better.error.empty()) {
                // One word about the length: the first try's, with the length it is now.
                const auto aboutLength = [](const std::string& note) { return note.rfind("There is enough", 0) == 0; };
                std::erase_if(better.notes, aboutLength);
                if (const auto note = std::find_if(edited.notes.begin(), edited.notes.end(), aboutLength); note != edited.notes.end()) {
                    std::string text = *note;
                    const std::size_t from = text.find_first_of("0123456789"), to = text.find_first_not_of("0123456789", from);
                    text.replace(from, to - from, std::to_string(std::lround(project.frameRate.timeOf(better.cut.bodyFrames()).seconds())));
                    better.notes.insert(better.notes.begin(), std::move(text));
                }
                edited = std::move(better);
                joined = again;
            }
        }
    }
    if (!edited.error.empty()) {
        result.error = edited.error;
        return result;
    }
    result.cut = std::move(edited.cut);
    aimImpacts(result.cut, project);
    if (noLimit) {
        const auto whole = std::lround(project.frameRate.timeOf(result.cut.bodyFrames()).seconds());
        char length[32];
        std::snprintf(length, sizeof length, "%ld:%02ld", whole / 60, whole % 60);
        result.notes.push_back(std::string("No limit: the video runs for as long as the ") + (project.edit.fightsOnly ? "fights last" : "footage lasts") + ", " + length + ".");
    }
    result.musicIn = edited.musicIn;
    result.dropFrame = edited.dropFrame;
    result.musicPlan = finishPlan(joined, result.musicIn, result.cut, project.frameRate);
    result.notes.insert(result.notes.end(), edited.notes.begin(), edited.notes.end());
    (void)report(1.0, "Done");
    return result;
}

}  // namespace tbr::editor
