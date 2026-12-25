#include "core/EditSession.hpp"

#include "core/PathText.hpp"
#include "core/SpeedRamp.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <system_error>

namespace tbr {
namespace {

namespace fs = std::filesystem;
constexpr std::size_t kUndoLimit = 200;

Project emptyProject() {
    Project project;
    Cut cut;
    cut.id = "main";
    cut.name = "Main cut";
    project.cuts.push_back(std::move(cut));
    return project;
}

fs::path autosavePath(const fs::path& file) {
    fs::path path = file;
    path += ".autosave";
    return path;
}

/// The project's file as an absolute path, so "the project's folder" means
/// something even when the program was started with a relative path.
fs::path absoluteFile(const fs::path& file) {
    if (file.empty()) return file;
    std::error_code ec;
    fs::path absolute = fs::absolute(file, ec);
    return ec ? file : absolute.lexically_normal();
}

}  // namespace

EditSession::EditSession() : project_(emptyProject()) {}

void EditSession::reset(Project project, fs::path file) {
    project_ = std::move(project);
    if (project_.cuts.empty()) project_.cuts = emptyProject().cuts;
    file_ = absoluteFile(file);
    cutIndex_ = 0;
    undo_.clear();
    redo_.clear();
    lastCoalescable_ = false;
    ++revision_;
    savedRevision_ = autosavedRevision_ = revision_;
}

void EditSession::newProject() { reset(emptyProject(), {}); }

std::optional<std::string> EditSession::open(const fs::path& file) {
    ProjectLoadResult loaded = loadProject(file);
    if (!loaded.ok()) return loaded.error;
    reset(std::move(*loaded.project), file);
    return std::nullopt;
}

std::optional<std::string> EditSession::openRecovered(const fs::path& file, const fs::path& autosave) {
    ProjectLoadResult loaded = loadProject(autosave);
    if (!loaded.ok()) return loaded.error;
    reset(std::move(*loaded.project), file);
    ++revision_;  // differs from what is on disk under `file`
    return std::nullopt;
}

std::optional<std::string> EditSession::save() {
    if (file_.empty()) return "the project has no file name yet";
    if (auto error = saveProject(project_, file_)) return error;
    savedRevision_ = autosavedRevision_ = revision_;
    std::error_code ec;
    fs::remove(autosavePath(file_), ec);  // the real file is now the newest copy
    return std::nullopt;
}

std::optional<std::string> EditSession::saveAs(const fs::path& file) {
    const fs::path previous = file_;
    const std::string previousName = project_.name;
    file_ = absoluteFile(file);
    // A project nobody has named yet takes the name it was saved under: it
    // titles the window and names the exported files.
    if (const std::string stem = pathToUtf8(file_.stem()); !stem.empty() && (project_.name.empty() || project_.name == Project{}.name)) {
        project_.name = stem;
    }
    if (auto error = save()) {
        file_ = previous;
        project_.name = previousName;
        return error;
    }
    return std::nullopt;
}

void EditSession::discardAutosave() {
    if (file_.empty()) return;
    std::error_code ec;
    fs::remove(autosavePath(file_), ec);
    autosavedRevision_ = revision_;
}

std::optional<std::string> EditSession::autosave() {
    if (file_.empty() || revision_ == autosavedRevision_ || !modified()) return std::nullopt;
    // Paths in the autosave are relative to the same folder as the project,
    // so it can simply be renamed over the project to recover.
    if (auto error = saveProject(project_, autosavePath(file_))) return error;
    autosavedRevision_ = revision_;
    return std::nullopt;
}

std::optional<std::string> EditSession::backupUnsaved(const fs::path& backup) {
    if (!file_.empty() || revision_ == autosavedRevision_ || !modified()) return std::nullopt;
    std::error_code ec;
    if (backup.has_parent_path()) fs::create_directories(backup.parent_path(), ec);
    if (auto error = saveProject(project_, backup)) return error;
    autosavedRevision_ = revision_;
    return std::nullopt;
}

std::optional<std::string> EditSession::openUnsaved(const fs::path& backup) {
    ProjectLoadResult loaded = loadProject(backup);
    if (!loaded.ok()) return loaded.error;
    reset(std::move(*loaded.project), {});
    ++revision_;  // nothing on disk holds it yet
    autosavedRevision_ = revision_;  // the backup it came from already does
    return std::nullopt;
}

std::optional<fs::path> EditSession::newerAutosave(const fs::path& file) {
    std::error_code ec;
    const fs::path candidate = autosavePath(file);
    if (!fs::is_regular_file(candidate, ec)) return std::nullopt;
    const auto autosaveTime = fs::last_write_time(candidate, ec);
    if (ec) return std::nullopt;
    const auto fileTime = fs::last_write_time(file, ec);
    // Saving removes the backup, so one that exists was written after the
    // last save. It is stale only if the project file was replaced since
    // (restored from version control, say), which makes the file strictly newer.
    if (ec || autosaveTime >= fileTime) return candidate;
    return std::nullopt;
}

void EditSession::selectCut(std::size_t index) {
    if (index >= project_.cuts.size() || index == cutIndex_) return;
    endGesture();
    // The project's music start, version and kind of edit are the cut's own.
    project_.cuts[cutIndex_].timing = project_.timing();
    cutIndex_ = index;
    project_.useTiming(project_.cuts[cutIndex_].timing);
    // Looking at another cut changes nothing to save.
    const bool clean = !modified();
    const bool autosaved = revision_ == autosavedRevision_;
    ++revision_;
    if (clean) savedRevision_ = revision_;
    if (autosaved) autosavedRevision_ = revision_;
}

std::string EditSession::addCut(const std::string& name, bool copyShown, int kind, double seconds) {
    if (project_.cuts.size() >= kMaxCuts) return {};
    // The id is in exported file names: made from the name ("Loop 2" is loop-2).
    std::string base;
    for (const char c : name) {
        if (std::isalnum(static_cast<unsigned char>(c))) base += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        else if (!base.empty() && base.back() != '-') base += '-';
        if (base.size() >= 24) break;
    }
    while (!base.empty() && base.back() == '-') base.pop_back();
    if (base.empty()) base = "cut";
    std::string id = base;
    for (int n = 2; project_.findCut(id); ++n) id = base + "-" + std::to_string(n);
    begin("Add a cut", false);
    project_.cuts[cutIndex_].timing = project_.timing();
    Cut cut;
    if (copyShown) {
        cut = project_.cuts[cutIndex_];
    } else {
        cut.timing = project_.timing();
        cut.timing.musicPlan.clear();
        cut.timing.seed = 1;
    }
    cut.id = id;
    cut.name = name.empty() ? "Cut " + std::to_string(project_.cuts.size() + 1) : name;
    if (kind >= 0) cut.timing.kind = kind;
    if (seconds >= 0.0) cut.timing.seconds = seconds;
    project_.cuts.push_back(std::move(cut));
    cutIndex_ = project_.cuts.size() - 1;
    project_.useTiming(project_.cuts[cutIndex_].timing);
    if (!commit()) return {};
    return id;
}

bool EditSession::renameCut(std::size_t index, const std::string& name) {
    if (index >= project_.cuts.size() || name.empty() || project_.cuts[index].name == name) return false;
    begin("Rename the cut", true);
    project_.cuts[index].name = name;
    return commit();
}

bool EditSession::removeCut(std::size_t index) {
    if (index >= project_.cuts.size() || project_.cuts.size() <= 1) return false;
    begin("Remove the cut", false);
    project_.cuts[cutIndex_].timing = project_.timing();
    project_.cuts.erase(project_.cuts.begin() + static_cast<std::ptrdiff_t>(index));
    if (cutIndex_ > index || cutIndex_ >= project_.cuts.size()) cutIndex_ = cutIndex_ > 0 ? cutIndex_ - 1 : 0;
    project_.useTiming(project_.cuts[cutIndex_].timing);
    if (project_.cuts.size() == 1) project_.cuts.front().timing = {};
    return commit();
}

void EditSession::begin(const std::string& label, bool coalesce, const std::string& item) {
    const bool join = coalesce && lastCoalescable_ && !undo_.empty() && undo_.back().label == label && lastItem_ == item;
    lastItem_ = item;
    joined_ = join;
    if (join) {
        beforeJoined_ = project_;
    } else {
        undo_.push_back({label, project_, cutIndex_});
        if (undo_.size() > kUndoLimit) undo_.erase(undo_.begin());
    }
    redo_.clear();
    lastCoalescable_ = coalesce;
}

bool EditSession::commit() {
    // Magnetic timeline: clips sit end to end from frame 0.
    std::int64_t frame = 0;
    for (Clip& clip : editCut().clips) {
        clip.timelineFrame = frame;
        frame += clip.durationFrames;
    }
    // The cut shown keeps its own music start, version and kind of edit
    // (with one cut the project's are used, and the cut's stays empty).
    if (project_.cuts.size() > 1) project_.cuts[cutIndex_].timing = project_.timing();
    if (!validateProject(project_).empty()) {
        // Refuse the change: put back what begin() recorded.
        if (joined_) {
            project_ = std::move(beforeJoined_);
        } else {
            project_ = std::move(undo_.back().project);
            cutIndex_ = undo_.back().cutIndex;
            undo_.pop_back();
            lastCoalescable_ = false;
        }
        return false;
    }
    ++revision_;
    return true;
}

/// A shot changed by hand is the user's: a new automatic edit keeps it.
void EditSession::keepAsOwn(Clip& clip) {
    clip.locked = true;
    editCut().handEdited = true;
}

void EditSession::soundForTransition(std::size_t index) {
    Cut& cut = editCut();
    const Clip& clip = cut.clips[index];
    // The start of the end-to-end timeline as it is now.
    const std::int64_t frame = clip.timelineFrame;
    const bool hitHere = clip.impact.enabled && clip.impact.atFrame == 0;
    std::erase_if(cut.soundEffects, [&](const SoundEffect& e) {
        return !e.locked && e.timelineFrame == frame && (e.kind == SfxKind::Whoosh || (e.kind == SfxKind::Impact && !hitHere));
    });
    const std::optional<TransitionSound> sound = transitionSound(clip.transition.type);
    if (!sound || !project_.edit.transitionSounds) return;
    if (std::any_of(cut.soundEffects.begin(), cut.soundEffects.end(), [&](const SoundEffect& e) { return e.kind == sound->kind && e.timelineFrame == frame; })) return;
    cut.soundEffects.push_back({freshId("sfx"), sound->kind, frame, sound->gainDb, false, sound->motion});
}

void EditSession::carryAlong(const Cut& before, bool reordered) {
    Cut& cut = editCut();
    const Rate rate = project_.frameRate;
    // Where each shot starts now (commit() writes the same into the clips).
    struct Place {
        std::int64_t start = 0, length = 0;
        const Clip* clip = nullptr;
    };
    std::map<std::string, Place> places;
    std::int64_t body = 0;
    for (const Clip& clip : cut.clips) {
        places[clip.id] = {body, clip.durationFrames, &clip};
        body += clip.durationFrames;
    }
    const std::int64_t oldBody = before.bodyFrames(), oldTotal = before.totalFrames();
    // A transition fits the shots on both sides of its cut, as when it was
    // chosen, and the first shot has none. Measured from the cut as it was, so
    // a shot dragged shorter and longer again gets its transition back.
    std::set<std::string> silenced;  // shots whose transition is gone, and so its sound
    for (std::size_t i = 0; i < cut.clips.size(); ++i) {
        Clip& clip = cut.clips[i];
        const auto old = std::find_if(before.clips.begin(), before.clips.end(), [&](const Clip& c) { return c.id == clip.id; });
        if (old == before.clips.end() || old->transition.type == TransitionType::Cut) continue;
        const std::int64_t room = i == 0 ? 0 : std::min(clip.durationFrames, cut.clips[i - 1].durationFrames);
        clip.transition = old->transition;
        clip.transition.frames = std::min(clip.transition.frames, room);
        if (clip.transition.frames < 2) clip.transition = {}, silenced.insert(clip.id);
    }
    // Where a moment of the old cut is now. `gone` is set when the part of
    // the shot it was in is no longer there; it is then at the next shot.
    const auto moved = [&](std::int64_t frame, bool& gone) {
        gone = false;
        if (frame >= oldBody) return std::max<std::int64_t>(frame + body - oldBody, 0);
        const auto clip = std::find_if(before.clips.begin(), before.clips.end(), [&](const Clip& c) { return frame < c.endFrame(); });
        if (clip == before.clips.end()) return frame;
        if (const auto place = places.find(clip->id); place != places.end()) {
            const std::int64_t offset = std::max<std::int64_t>(frame - clip->timelineFrame, 0);
            gone = offset >= place->second.length;
            return place->second.start + std::min(offset, std::max<std::int64_t>(place->second.length - 1, 0));
        }
        gone = true;
        for (auto next = clip; next != before.clips.end(); ++next) {
            if (const auto place = places.find(next->id); place != places.end()) return place->second.start;
        }
        return body;
    };
    bool gone = false;
    // Everything is placed from the cut as it was, so a drag can be taken back.
    cut.soundEffects.clear();
    for (SoundEffect effect : before.soundEffects) {
        const bool ofLostTransition = !effect.locked && std::any_of(before.clips.begin(), before.clips.end(), [&](const Clip& c) {
            return c.timelineFrame == effect.timelineFrame && silenced.contains(c.id) && !(c.impact.enabled && c.impact.atFrame == 0);
        });
        effect.timelineFrame = moved(effect.timelineFrame, gone);
        if (ofLostTransition && effect.kind != SfxKind::Riser) continue;
        // A sound of a part that is gone goes with it, unless the user put it there.
        if (!gone || effect.locked) cut.soundEffects.push_back(std::move(effect));
    }
    cut.overlays = before.overlays;
    for (Overlay& overlay : cut.overlays) {
        const std::int64_t oldEnd = overlay.endFrame();
        const bool whole = overlay.timelineFrame == 0 && oldEnd == oldBody;  // over all the shots, and no further
        // To the very end of the video (a watermark over the end card too), or
        // on the end card (a badge). A text that only runs a little past the
        // last shot is neither: it keeps its length. Without an end card
        // there is no "very end" to reach across: only what covers the video
        // from its first frame follows its end.
        // (Not when shots changed places: what started in a shot that moved to the front would then cover the whole video.)
        const bool toVeryEnd = oldTotal > oldBody ? oldEnd >= oldTotal : overlay.timelineFrame == 0;
        const bool past = !reordered && oldEnd > oldBody && (toVeryEnd || overlay.timelineFrame >= oldBody);
        // A progress bar or captions that ended with the last shot still do.
        const bool toTheEnd = oldEnd == oldBody && (overlay.kind == OverlayKind::ProgressBar || overlay.kind == OverlayKind::Captions);
        // What opens the video still opens it.
        if (overlay.timelineFrame > 0) overlay.timelineFrame = moved(overlay.timelineFrame, gone);
        if (body <= 0) continue;
        // What reached past the shots reaches as far past them as it did, wherever it starts.
        if (past) overlay.durationFrames = std::max<std::int64_t>(oldEnd + body - oldBody - overlay.timelineFrame, 1);
        else if (whole) overlay.durationFrames = body;
        else if (toTheEnd && body > overlay.timelineFrame) overlay.durationFrames = body - overlay.timelineFrame;
        else if (oldEnd <= oldBody && overlay.endFrame() > body) {  // what lay inside the shots stays inside them
            overlay.timelineFrame = std::min(overlay.timelineFrame, body - 1);
            overlay.durationFrames = std::max<std::int64_t>(body - overlay.timelineFrame, 1);
        }
    }
    cut.chapters = before.chapters;
    for (Chapter& chapter : cut.chapters) {
        if (chapter.frame > 0) chapter.frame = moved(chapter.frame, gone);
    }
    std::stable_sort(cut.chapters.begin(), cut.chapters.end(), [](const Chapter& a, const Chapter& b) { return a.frame < b.frame; });

    // A dev log's voice is the recording's own sound: it is cut with the picture.
    const ProjectSource* recording = project_.mode == ProjectMode::DevLog && !project_.sources.empty()
                                         ? (project_.findSource(project_.devlog.recording) ? project_.findSource(project_.devlog.recording) : &project_.sources.front())
                                         : nullptr;
    cut.audioClips.clear();
    std::vector<AudioClip> voice;
    for (const AudioClip& sound : before.audioClips) {
        if (recording && sound.file == recording->file) {
            voice.push_back(sound);
            continue;
        }
        AudioClip kept = sound;
        // The user's own sounds move up with what follows a cut, but stay where they are when shots change places.
        if (!reordered && kept.timelineFrame > 0) kept.timelineFrame = moved(kept.timelineFrame, gone);
        cut.audioClips.push_back(std::move(kept));
    }
    if (voice.empty()) return;
    std::set<std::string> used;
    for (const AudioClip& sound : cut.audioClips) used.insert(sound.id);
    for (const AudioClip& sound : voice) used.insert(sound.id);
    std::set<std::string> taken;
    int number = 0;
    const auto add = [&](AudioClip piece, std::int64_t from, std::int64_t to, std::int64_t at) {
        // `from` to `to` of the old timeline, now starting at `at`.
        piece.sourceIn = piece.sourceIn + rate.timeOf(from - piece.timelineFrame);
        piece.timelineFrame = at;
        piece.durationFrames = to - from;
        if (piece.sourceIn < Time{} || piece.durationFrames < 1) return;
        if (!cut.audioClips.empty()) {
            // Cut by a shot's edge and straight on again: one piece, as it was.
            AudioClip& last = cut.audioClips.back();
            if (last.file == piece.file && last.endFrame() == piece.timelineFrame && last.gainDb == piece.gainDb && last.duckMusic == piece.duckMusic &&
                last.duckDb == piece.duckDb && last.sourceIn + rate.timeOf(last.durationFrames) == piece.sourceIn && taken.contains(piece.id)) {
                last.durationFrames += piece.durationFrames;
                return;
            }
        }
        if (!taken.insert(piece.id).second) {
            do piece.id = "voicecut" + std::to_string(++number);
            while (!used.insert(piece.id).second);
        }
        if (cut.audioClips.size() < kMaxAudioClips) cut.audioClips.push_back(std::move(piece));
    };
    for (const Clip& clip : cut.clips) {
        const std::int64_t start = places[clip.id].start;
        const auto old = std::find_if(before.clips.begin(), before.clips.end(), [&](const Clip& c) { return c.id == clip.id; });
        if (old == before.clips.end()) continue;
        // Only a shot that plays the recording as it was spoken has its voice: not a card held on one picture.
        const bool talking = clip.source == recording->id && clip.speed == 1.0 && !clip.ramp.enabled && old->speed == 1.0;
        // A shot of the recording that starts later in it has lost its first words.
        const std::int64_t head = talking ? rate.indexAt(rate.snapNearest(clip.sourceIn - old->sourceIn + rate.timeOf(1000000))) - 1000000 : 0;
        const std::int64_t from = old->timelineFrame + head, to = from + clip.durationFrames;
        const std::int64_t inFrom = std::clamp(from, old->timelineFrame, old->endFrame()), inTo = std::clamp(to, old->timelineFrame, old->endFrame());
        // What the shot shows beyond its old ends is heard from the recording itself.
        const auto beyond = [&](std::int64_t a, std::int64_t b) {
            if (!talking || b <= a) return;
            AudioClip piece = voice.front();
            piece.id = "voicecut" + std::to_string(++number);
            while (!used.insert(piece.id).second) piece.id = "voicecut" + std::to_string(++number);
            piece.timelineFrame = a;
            piece.sourceIn = clip.sourceIn + rate.timeOf(a - from);
            add(piece, a, b, start + a - from);
        };
        beyond(from, std::min(inFrom, to));
        for (const AudioClip& piece : voice) {
            const std::int64_t a = std::max(piece.timelineFrame, inFrom), b = std::min(piece.endFrame(), inTo);
            if (a < b) add(piece, a, b, start + a - from);
        }
        beyond(std::max(inTo, from), to);
    }
}

void EditSession::undo() {
    if (undo_.empty()) return;
    redo_.push_back({undo_.back().label, std::move(project_), cutIndex_});
    project_ = std::move(undo_.back().project);
    cutIndex_ = undo_.back().cutIndex;
    undo_.pop_back();
    lastCoalescable_ = false;
    ++revision_;
}

void EditSession::redo() {
    if (redo_.empty()) return;
    undo_.push_back({redo_.back().label, std::move(project_), cutIndex_});
    project_ = std::move(redo_.back().project);
    cutIndex_ = redo_.back().cutIndex;
    redo_.pop_back();
    lastCoalescable_ = false;
    ++revision_;
}

Clip* EditSession::findClip(const std::string& id) {
    for (Clip& clip : editCut().clips) {
        if (clip.id == id) return &clip;
    }
    return nullptr;
}

std::string EditSession::freshId(const char* prefix) const {
    for (int n = 1;; ++n) {
        const std::string id = prefix + std::to_string(n);
        bool used = project_.findSource(id) != nullptr;
        for (const Cut& cut : project_.cuts) {
            for (const Clip& clip : cut.clips) used = used || clip.id == id;
            for (const Overlay& overlay : cut.overlays) used = used || overlay.id == id;
            for (const AudioClip& clip : cut.audioClips) used = used || clip.id == id;
            for (const SoundEffect& effect : cut.soundEffects) used = used || effect.id == id;
        }
        if (!used) return id;
    }
}

std::string EditSession::addSource(const fs::path& file) {
    std::error_code ec;
    fs::path absolute = fs::absolute(file, ec);
    if (ec) absolute = file;
    absolute = absolute.lexically_normal();
    for (const ProjectSource& source : project_.sources) {
        if (source.file == absolute) return source.id;
    }
    begin("Add footage", false);
    ProjectSource source;
    source.id = freshId("source");
    source.file = absolute;
    const std::string id = source.id;
    project_.sources.push_back(std::move(source));
    return commit() ? id : std::string{};
}

bool EditSession::setSourceOptions(const std::string& sourceId, bool pixelArt, double hudCrop, bool coalesce) {
    for (ProjectSource& source : project_.sources) {
        if (source.id != sourceId) continue;
        begin("Change footage options", coalesce, sourceId);
        source.pixelArt = pixelArt;
        source.hudCrop = hudCrop;
        return commit();
    }
    return false;
}

bool EditSession::setSourceTrim(const std::string& sourceId, const EdgeTrim& trim, bool coalesce) {
    if (!sourceId.empty() && !project_.findSource(sourceId)) return false;
    begin("Trim footage edges", coalesce, sourceId);
    for (ProjectSource& source : project_.sources) {
        if (sourceId.empty() || source.id == sourceId) source.trim = trim;
    }
    return commit();
}

RelinkResult EditSession::relink(const std::vector<fs::path>& folders) {
    Project updated = project_;
    const RelinkResult result = relinkMissing(updated, folders);
    if (result.found > 0) {
        begin("Find missing files", false);
        project_ = std::move(updated);
        commit();
    }
    return result;
}

bool EditSession::setSourceCovers(const std::string& sourceId, const std::vector<CoverRect>& covers, bool coalesce) {
    if (!sourceId.empty() && !project_.findSource(sourceId)) return false;
    begin("Cover part of the footage", coalesce, sourceId);
    for (ProjectSource& source : project_.sources) {
        if (sourceId.empty() || source.id == sourceId) source.covers = covers;
    }
    return commit();
}

bool EditSession::setSourceIgnore(const std::string& sourceId, const std::vector<CoverRect>& areas) {
    if (!sourceId.empty() && !project_.findSource(sourceId)) return false;
    begin("Mark areas that are not action", false);
    for (ProjectSource& source : project_.sources) {
        if (sourceId.empty() || source.id == sourceId) source.ignore = areas;
    }
    return commit();
}

bool EditSession::setBrandOverrides(const std::string& overrides) {
    if (overrides == project_.brandOverrides) return false;
    begin(overrides.empty() ? "Use the brand profile" : "Change this project's brand", false);
    project_.brandOverrides = overrides;
    return commit();
}

bool EditSession::setSourceMarks(const std::string& sourceId, std::vector<SourceMark> marks) {
    if (!project_.findSource(sourceId)) return false;
    if (marks.size() > kMaxSourceMarks) return false;
    for (const SourceMark& mark : marks) {
        if (mark.in < Time{} || mark.out <= mark.in) return false;
    }
    std::stable_sort(marks.begin(), marks.end(), [](const SourceMark& a, const SourceMark& b) { return a.in < b.in; });
    begin("Mark part of the footage", false);
    for (ProjectSource& source : project_.sources) {
        if (source.id == sourceId) source.marks = std::move(marks);
    }
    return commit();
}

std::string EditSession::appendClip(const std::string& sourceId, Time sourceIn, std::int64_t durationFrames) {
    if (!project_.findSource(sourceId)) return {};
    begin("Add clip", false);
    Clip clip;
    clip.id = freshId("clip");
    clip.source = sourceId;
    clip.sourceIn = sourceIn;
    clip.durationFrames = durationFrames;
    const std::string id = clip.id;
    editCut().clips.push_back(std::move(clip));
    return commit() ? id : std::string{};
}

bool EditSession::removeClip(const std::string& clipId) {
    if (!findClip(clipId)) return false;
    begin("Remove clip", false);
    std::erase_if(editCut().clips, [&](const Clip& clip) { return clip.id == clipId; });
    carryAlong(cutBeforeGesture(), false);
    editCut().handEdited = true;
    return commit();
}

bool EditSession::moveClip(const std::string& clipId, std::size_t newIndex) {
    std::vector<Clip>& clips = editCut().clips;
    const auto it = std::find_if(clips.begin(), clips.end(), [&](const Clip& clip) { return clip.id == clipId; });
    if (it == clips.end() || newIndex >= clips.size()) return false;
    if (static_cast<std::size_t>(it - clips.begin()) == newIndex) return true;
    begin("Move clip", false);
    Clip moved = std::move(*it);
    clips.erase(it);
    clips.insert(clips.begin() + static_cast<std::ptrdiff_t>(newIndex), std::move(moved));
    carryAlong(cutBeforeGesture(), true);
    editCut().handEdited = true;
    return commit();
}

bool EditSession::trimClip(const std::string& clipId, Time sourceIn, std::int64_t durationFrames, bool coalesce) {
    if (!findClip(clipId)) return false;
    begin("Trim clip", coalesce, clipId);
    Clip* clip = findClip(clipId);
    clip->sourceIn = sourceIn;
    clip->durationFrames = durationFrames;
    // Measured from where the drag began, so that a shot made shorter than
    // its hit and longer again in one go gets its sound back.
    const Cut& before = cutBeforeGesture();
    carryAlong(before, false);
    clip = findClip(clipId);
    if (const auto was = std::find_if(before.clips.begin(), before.clips.end(), [&](const Clip& c) { return c.id == clipId; }); was != before.clips.end()) {
        // The blow is a moment of the footage: starting later in it brings the
        // blow sooner in the shot, and the freeze and its boom with it. They
        // run on two clocks. Where the blow is HEARD is counted in the shot's
        // own sound, which always plays at normal speed from the start. Where
        // the picture freezes is counted in the picture, at the shot's speed
        // and through its slow motion.
        const Rate rate = project_.frameRate;
        const double shift = static_cast<double>((sourceIn - was->sourceIn).ticks()) / static_cast<double>(rate.period().ticks());
        const auto heard = [&](std::int64_t place) { return place - std::llround(shift); };
        const auto seen = [&](std::int64_t place) { return shift == 0.0 ? place : clipFrameAtSource(*clip, clipSourceAt(*was, place) - shift); };
        // The crop's path follows the hero through the footage too: each point
        // is where the crop was at that moment before (held at its ends).
        for (auto& [shape, framing] : clip->framing) {
            const auto old = was->framing.find(shape);
            if (old == was->framing.end()) continue;
            framing = old->second;
            if (shift == 0.0) continue;
            for (std::size_t k = 0; k < framing.follow.size(); ++k) {
                const std::int64_t then = clipFrameAtSource(*was, clipSourceAt(*clip, static_cast<std::int64_t>(k) * Framing::kFollowStep) + shift);
                Framing path = old->second;
                path.keys.clear();
                framing.follow[k] = std::round(path.centerXAt(std::max<std::int64_t>(then, 0)) * 1000.0) / 1000.0;  // as a project file keeps it
            }
            for (FramingKey& key : framing.keys) key.frame = seen(key.frame);
            framing.keys.erase(std::unique(framing.keys.begin(), framing.keys.end(), [](const FramingKey& a, const FramingKey& b) { return a.frame == b.frame; }), framing.keys.end());
            // Places set by hand outside the shot go, but the last one stays, at the edge.
            const auto inside = [&](const FramingKey& key) { return key.frame >= 0 && key.frame < durationFrames; };
            if (std::any_of(framing.keys.begin(), framing.keys.end(), inside)) {
                std::erase_if(framing.keys, [&](const FramingKey& key) { return !inside(key); });
            } else if (!framing.keys.empty()) {
                FramingKey nearest = framing.keys.back().frame < 0 ? framing.keys.back() : framing.keys.front();
                nearest.frame = std::clamp<std::int64_t>(nearest.frame, 0, std::max<std::int64_t>(durationFrames - 1, 0));
                framing.keys = {nearest};
            }
        }
        // (Before the new start, or past the end, it is kept all the same: the
        // shot's sound then stays low, and the blow is there again if the shot is made to reach it.)
        const std::optional<std::int64_t> blow = hitPlace(was->hitFrame);
        clip->hitFrame = blow ? hitFrameAt(heard(*blow)) : was->hitFrame;
        clip->impact = was->impact;
        if (was->impact.enabled) {
            const std::int64_t at = seen(was->impact.atFrame);
            clip->impact.atFrame = at;
            // A freeze that is no longer in the shot is gone, not waiting to come back without its sound.
            if (at < 0 || at >= durationFrames) {
                clip->impact = {};
                // If the freeze was all that marked the blow, its place (in the
                // shot's sound) is kept: the sound stays low, as it was.
                if (!blow) clip->hitFrame = hitFrameAt(std::llround(clipSourceAt(*was, was->impact.atFrame) - shift));
            }
            // Its boom: the automatic one, or the one the user adjusted (which is still the freeze's).
            const std::int64_t boomWas = was->timelineFrame + was->impact.atFrame;
            const auto onTheFreeze = [&](const SoundEffect& e) { return e.kind == SfxKind::Impact && e.timelineFrame == boomWas; };
            auto boom = std::find_if(before.soundEffects.begin(), before.soundEffects.end(), [&](const SoundEffect& e) { return !e.locked && onTheFreeze(e); });
            if (boom == before.soundEffects.end()) boom = std::find_if(before.soundEffects.begin(), before.soundEffects.end(), onTheFreeze);
            // With the freeze gone, the automatic boom goes too; one the user made their own is left where trimming puts it.
            if (boom != before.soundEffects.end() && (clip->impact.enabled || !boom->locked)) {
                // Put where it belongs now, in the place it had in the list (a drag back gives the cut exactly as it was).
                std::vector<SoundEffect>& effects = editCut().soundEffects;
                std::erase_if(effects, [&](const SoundEffect& e) { return e.id == boom->id; });
                if (clip->impact.enabled) {
                    std::int64_t start = 0;
                    for (const Clip& each : editCut().clips) {
                        if (each.id == clipId) break;
                        start += each.durationFrames;
                    }
                    SoundEffect moved = *boom;
                    moved.timelineFrame = start + clip->impact.atFrame;
                    // After the last effect that came before it in the cut as it was.
                    auto place = effects.begin();
                    for (auto earlier = before.soundEffects.begin(); earlier != boom; ++earlier) {
                        const auto kept = std::find_if(effects.begin(), effects.end(), [&](const SoundEffect& e) { return e.id == earlier->id; });
                        if (kept != effects.end()) place = std::max(place, kept + 1);
                    }
                    effects.insert(place, std::move(moved));
                }
            }
        }
    }
    keepAsOwn(*clip);
    return commit();
}

bool EditSession::setClipFraming(const std::string& clipId, AspectClass aspect, const Framing& framing, bool coalesce) {
    if (!findClip(clipId)) return false;
    begin("Change framing", coalesce, clipId);
    findClip(clipId)->framing[aspectKey(aspect)] = framing;
    keepAsOwn(*findClip(clipId));
    return commit();
}

bool EditSession::setClipAudio(const std::string& clipId, double gainDb, bool muted, bool coalesce) {
    if (!findClip(clipId)) return false;
    begin("Change clip sound", coalesce, clipId);
    Clip* clip = findClip(clipId);
    clip->gameAudioGainDb = gainDb;
    if (clip->gameAudioMuted != muted) clip->mutedForSpeed = false;  // the user's own choice from here on
    clip->gameAudioMuted = muted;
    keepAsOwn(*clip);
    return commit();
}

bool EditSession::setClipSpeed(const std::string& clipId, double speed, bool coalesce) {
    if (!findClip(clipId)) return false;
    begin("Change clip speed", coalesce, clipId);
    Clip* clip = findClip(clipId);
    clip->speed = speed;
    // Its own sound cannot follow another speed: a hit would be heard away
    // from where it is seen. Back at normal speed it is heard again, if the
    // speed is what muted it (not the user, and not a dev log's voice shot).
    if (std::fabs(speed - 1.0) > 0.03) {
        if (!clip->gameAudioMuted) clip->mutedForSpeed = true;
        clip->gameAudioMuted = true;
    } else if (clip->mutedForSpeed && !clip->ramp.enabled) {
        clip->gameAudioMuted = false;
        clip->mutedForSpeed = false;
    }
    keepAsOwn(*findClip(clipId));
    return commit();
}

bool EditSession::setClipRamp(const std::string& clipId, const SpeedRamp& ramp, bool coalesce) {
    if (!findClip(clipId)) return false;
    begin("Change speed ramp", coalesce, clipId);
    Clip* clip = findClip(clipId);
    // The shot is muted for the ramp, and heard again when the ramp goes, but
    // only if the ramp (or the speed) is what muted it: a mute the user
    // chose, or a dev log's (whose voice is a sound of its own), stays.
    clip->ramp = ramp;
    if (ramp.enabled) {
        if (!clip->gameAudioMuted) clip->mutedForSpeed = true;
        clip->gameAudioMuted = true;
    } else if (clip->mutedForSpeed && std::fabs(clip->speed - 1.0) <= 0.03) {
        clip->gameAudioMuted = false;
        clip->mutedForSpeed = false;
    }
    keepAsOwn(*clip);
    return commit();
}

bool EditSession::setClipCamera(const std::string& clipId, const Camera& camera, bool coalesce) {
    if (!findClip(clipId) || !(camera.strength >= 0.25 && camera.strength <= 2.0)) return false;
    begin("Change camera move", coalesce, clipId);
    Clip& clip = *findClip(clipId);
    clip.camera = camera;
    keepAsOwn(clip);
    return commit();
}

bool EditSession::setClipLook(const std::string& clipId, const ShotLook& look, bool coalesce) {
    if (!findClip(clipId) || !(look.strength >= 0.25 && look.strength <= 2.0)) return false;
    begin("Change shot effect", coalesce, clipId);
    Clip& clip = *findClip(clipId);
    clip.look = look;
    keepAsOwn(clip);
    return commit();
}

bool EditSession::setClipImpact(const std::string& clipId, const ImpactFrame& impact, bool coalesce) {
    if (!findClip(clipId)) return false;
    if (impact.enabled && (impact.atFrame < 0 || impact.holdFrames < 1 || impact.holdFrames > 120 || !(impact.strength >= 0.25 && impact.strength <= 2.0))) {
        return false;
    }
    begin("Change impact frame", coalesce, clipId);
    Clip& clip = *findClip(clipId);
    // Its boom goes with it: the one at the old hit is moved, or a new one is
    // made. One the user placed there is left alone.
    std::vector<SoundEffect>& effects = editCut().soundEffects;
    const std::int64_t was = clip.impact.enabled ? clip.timelineFrame + clip.impact.atFrame : -1;
    std::int64_t now = impact.enabled && impact.atFrame < clip.durationFrames ? clip.timelineFrame + impact.atFrame : -1;
    const auto boom = std::find_if(effects.begin(), effects.end(), [&](const SoundEffect& e) { return !e.locked && e.kind == SfxKind::Impact && e.timelineFrame == was; });
    if (now >= 0 && std::any_of(effects.begin(), effects.end(), [&](const SoundEffect& e) { return e.locked && e.kind == SfxKind::Impact && e.timelineFrame == now; })) now = -1;
    if (boom != effects.end()) {
        if (now >= 0) boom->timelineFrame = now;
        else effects.erase(boom);
    } else if (now >= 0 && was != now) {
        effects.push_back({freshId("sfx"), SfxKind::Impact, now, kImpactFrameGainDb, false, SfxMotion::Auto});
    }
    findClip(clipId)->impact = impact;
    keepAsOwn(*findClip(clipId));
    return commit();
}

bool EditSession::setClipLocked(const std::string& clipId, bool locked) {
    if (!findClip(clipId)) return false;
    begin(locked ? "Lock clip" : "Unlock clip", false);
    findClip(clipId)->locked = locked;
    return commit();
}

bool EditSession::releaseClips() {
    Cut& cut = editCut();
    if (!cut.handEdited && std::none_of(cut.clips.begin(), cut.clips.end(), [](const Clip& clip) { return clip.locked; })) return false;
    begin("Hand the shots back", false);
    for (Clip& clip : editCut().clips) clip.locked = false;
    editCut().handEdited = false;
    return commit();
}

bool EditSession::setClipTransition(const std::string& clipId, TransitionType type, std::int64_t wanted, bool coalesce) {
    std::vector<Clip>& clips = editCut().clips;
    const auto it = std::find_if(clips.begin(), clips.end(), [&](const Clip& clip) { return clip.id == clipId; });
    if (it == clips.end()) return false;
    const std::size_t index = static_cast<std::size_t>(it - clips.begin());
    Transition transition;
    if (type != TransitionType::Cut && index > 0) {
        auto frames = wanted > 0 ? wanted : static_cast<std::int64_t>(std::llround(defaultTransitionSeconds(type) * project_.frameRate.perSecond()));
        frames = std::min(frames, std::min(clips[index].durationFrames, clips[index - 1].durationFrames));
        if (frames >= 2) transition = {type, frames};
    }
    if (it->transition == transition) return true;
    begin("Change transition", coalesce, clipId);
    editCut().clips[index].transition = transition;
    soundForTransition(index);
    keepAsOwn(editCut().clips[index]);
    return commit();
}

namespace {

/// The first of bottom, top and middle where no other text stands during these frames; the bottom when all are taken.
Anchor freeRow(const Cut& cut, std::int64_t from, std::int64_t length) {
    for (const Anchor row : {Anchor::Bottom, Anchor::Top, Anchor::Center}) {
        const bool taken = std::any_of(cut.overlays.begin(), cut.overlays.end(), [&](const Overlay& o) {
            return (o.kind == OverlayKind::Text || o.kind == OverlayKind::MoveName) && static_cast<int>(o.anchor) / 3 == static_cast<int>(row) / 3 &&
                   o.timelineFrame < from + length && from < o.endFrame();
        });
        if (!taken) return row;
    }
    return Anchor::Bottom;
}

}  // namespace

std::string EditSession::addTextOverlay(const std::string& text, std::int64_t timelineFrame, std::int64_t durationFrames) {
    begin("Add text", false);
    Overlay overlay;
    overlay.id = freshId("text");
    overlay.locked = true;  // made by hand: a new edit keeps it
    overlay.text = text;
    overlay.timelineFrame = timelineFrame;
    overlay.durationFrames = durationFrames;
    overlay.anchor = freeRow(editCut(), timelineFrame, durationFrames);
    const std::string id = overlay.id;
    editCut().overlays.push_back(std::move(overlay));
    return commit() ? id : std::string{};
}

std::string EditSession::textCardId(std::size_t index) { return "callout" + std::to_string(index + 1); }

std::string EditSession::placeTextCard(std::size_t index, const std::string& text, bool own) {
    const std::string id = textCardId(index);
    const auto& overlays = editCut().overlays;
    const std::int64_t body = editCut().bodyFrames();
    if (text.empty() || body < 1 || std::any_of(overlays.begin(), overlays.end(), [&](const Overlay& o) { return o.id == id; })) return {};
    // The stretches taken: every text and full-screen card, in order of time.
    std::vector<std::pair<std::int64_t, std::int64_t>> taken;
    for (const Overlay& o : overlays) {
        if (o.kind == OverlayKind::ProgressBar || o.kind == OverlayKind::Captions || o.kind == OverlayKind::StudioLogo ||
            o.kind == OverlayKind::GameLogo || o.kind == OverlayKind::Picture) continue;
        taken.emplace_back(o.timelineFrame, o.endFrame());
    }
    taken.emplace_back(body, body);
    std::sort(taken.begin(), taken.end());
    std::int64_t from = 0, widest = -1, start = 0;
    for (const auto& [begins, ends] : taken) {
        if (std::min(begins, body) - from > widest) widest = std::min(begins, body) - from, start = from;
        from = std::max(from, ends);
    }
    const std::int64_t wanted = std::max<std::int64_t>(project_.frameRate.indexAt(Time::fromSeconds(2)), 1);
    begin("Add a text card", false);
    Overlay overlay;
    overlay.id = id;
    overlay.locked = own;
    overlay.text = text;
    // In the middle of the gap; with no real gap, as long as it should be all the same, on a free row.
    overlay.durationFrames = std::min(wanted, body);
    overlay.timelineFrame = std::clamp<std::int64_t>(start + (std::max<std::int64_t>(widest, 0) - overlay.durationFrames) / 2, 0, body - overlay.durationFrames);
    // Shots change on the beat: from the nearest cut that leaves it inside the gap.
    std::int64_t nearest = -1;
    for (const Clip& clip : editCut().clips) {
        const std::int64_t at = clip.timelineFrame;
        if (at < start || at + overlay.durationFrames > start + widest) continue;
        if (nearest < 0 || std::abs(at - overlay.timelineFrame) < std::abs(nearest - overlay.timelineFrame)) nearest = at;
    }
    if (nearest >= 0) overlay.timelineFrame = nearest;
    overlay.anchor = freeRow(editCut(), overlay.timelineFrame, overlay.durationFrames);
    editCut().overlays.push_back(std::move(overlay));
    return commit() ? id : std::string{};
}

bool EditSession::setTextCardWords(std::size_t index, const std::string& text) {
    if (text.empty()) return false;
    const std::string id = textCardId(index);
    const auto find = [&] {
        auto& overlays = editCut().overlays;
        return std::find_if(overlays.begin(), overlays.end(), [&](const Overlay& o) { return o.id == id; });
    };
    if (find() == editCut().overlays.end()) return false;
    if (find()->text == text) return true;
    begin("Change text", true, id);
    find()->text = text;
    return commit();
}

bool EditSession::removeTextCard(std::size_t index) {
    const auto& now = editCut().overlays;
    // The later ones, up to the last there is (the numbers may have gaps: a card that did not fit).
    const auto numberOf = [](const Overlay& o) -> std::size_t {
        constexpr std::string_view prefix = "callout";
        if (!o.id.starts_with(prefix) || o.id.size() == prefix.size() || o.id.size() > prefix.size() + 6) return 0;
        std::size_t number = 0;
        for (const char c : std::string_view(o.id).substr(prefix.size())) {
            if (c < '0' || c > '9') return 0;
            number = number * 10 + static_cast<std::size_t>(c - '0');
        }
        return number;
    };
    if (std::none_of(now.begin(), now.end(), [&](const Overlay& o) { return numberOf(o) > index; })) return false;
    begin("Remove a text card", false);
    std::erase_if(editCut().overlays, [&](const Overlay& o) { return numberOf(o) == index + 1; });
    for (Overlay& o : editCut().overlays) {
        if (const std::size_t number = numberOf(o); number > index + 1) o.id = textCardId(number - 2);
    }
    return commit();
}

std::string EditSession::addPictureOverlay(const fs::path& file, std::int64_t timelineFrame, std::int64_t durationFrames) {
    if (file.empty()) return {};
    begin("Add a picture", false);
    Overlay overlay;
    overlay.id = freshId("picture");
    overlay.locked = true;  // made by hand: a new edit keeps it
    overlay.kind = OverlayKind::Picture;
    overlay.file = absoluteFile(file);
    overlay.anchor = Anchor::Center;
    overlay.animation = TextAnimation::Fade;
    overlay.timelineFrame = timelineFrame;
    overlay.durationFrames = durationFrames;
    const std::string id = overlay.id;
    editCut().overlays.push_back(std::move(overlay));
    return commit() ? id : std::string{};
}

std::string EditSession::addAudioClip(const fs::path& file, std::int64_t timelineFrame, std::int64_t durationFrames) {
    if (file.empty() || durationFrames < 1 || timelineFrame < 0 || editCut().audioClips.size() >= kMaxAudioClips) return {};
    begin("Add a sound", false);
    AudioClip clip;
    clip.id = freshId("sound");
    clip.file = absoluteFile(file);  // as footage is: the same file after a save, wherever the program was started
    clip.timelineFrame = timelineFrame;
    clip.durationFrames = durationFrames;
    clip.duckDb = 12.0;  // a voice is kept well over the music
    const std::string id = clip.id;
    editCut().audioClips.push_back(std::move(clip));
    return commit() ? id : std::string{};
}

bool EditSession::updateAudioClip(const AudioClip& clip, bool coalesce) {
    for (AudioClip& existing : editCut().audioClips) {
        if (existing.id != clip.id) continue;
        if (existing == clip) return true;
        begin("Change a sound", coalesce, clip.id);
        existing = clip;
        return commit();
    }
    return false;
}

bool EditSession::removeAudioClip(const std::string& clipId) {
    const auto& clips = editCut().audioClips;
    if (std::none_of(clips.begin(), clips.end(), [&](const AudioClip& c) { return c.id == clipId; })) return false;
    begin("Remove a sound", false);
    std::erase_if(editCut().audioClips, [&](const AudioClip& c) { return c.id == clipId; });
    return commit();
}

std::string EditSession::addSoundEffect(SfxKind kind, std::int64_t timelineFrame) {
    if (timelineFrame < 0) return {};
    begin("Add a sound effect", false);
    SoundEffect effect;
    effect.id = freshId("sfx");
    effect.kind = kind;
    effect.timelineFrame = timelineFrame;
    effect.locked = true;
    const std::string id = effect.id;
    editCut().soundEffects.push_back(std::move(effect));
    return commit() ? id : std::string{};
}

bool EditSession::updateSoundEffect(const SoundEffect& effect, bool coalesce) {
    for (SoundEffect& existing : editCut().soundEffects) {
        if (existing.id != effect.id) continue;
        if (existing == effect) return true;
        SoundEffect changed = effect;
        // Moving or changing an effect makes it the user's: keep it on a re-roll.
        if (changed.locked == existing.locked) changed.locked = true;
        begin("Change a sound effect", coalesce, effect.id);
        for (SoundEffect& target : editCut().soundEffects) {
            if (target.id == changed.id) target = changed;
        }
        return commit();
    }
    return false;
}

bool EditSession::removeSoundEffect(const std::string& effectId) {
    const auto& effects = editCut().soundEffects;
    if (std::none_of(effects.begin(), effects.end(), [&](const SoundEffect& e) { return e.id == effectId; })) return false;
    begin("Remove a sound effect", false);
    std::erase_if(editCut().soundEffects, [&](const SoundEffect& e) { return e.id == effectId; });
    return commit();
}

bool EditSession::updateOverlay(const Overlay& overlay, bool coalesce) {
    for (Overlay& existing : editCut().overlays) {
        if (existing.id != overlay.id) continue;
        if (existing == overlay) return true;
        Overlay changed = overlay;
        // Changing a text or card makes it the user's: a new edit keeps it as it is
        // (unless the change was to let it go).
        if (changed.locked == existing.locked) changed.locked = true;
        begin(overlay.kind == OverlayKind::Text ? "Change text" : "Change picture or card", coalesce, overlay.id);
        // begin() may have reallocated nothing, but look the overlay up again
        // rather than rely on that.
        for (Overlay& target : editCut().overlays) {
            if (target.id == changed.id) target = changed;
        }
        return commit();
    }
    return false;
}

bool EditSession::removeOverlay(const std::string& overlayId) {
    const auto& overlays = editCut().overlays;
    const auto found = std::find_if(overlays.begin(), overlays.end(), [&](const Overlay& o) { return o.id == overlayId; });
    if (found == overlays.end()) return false;
    begin(found->kind == OverlayKind::Text ? "Remove text" : "Remove picture or card", false);
    std::erase_if(editCut().overlays, [&](const Overlay& overlay) { return overlay.id == overlayId; });
    return commit();
}

void EditSession::keepOwn(Cut& cut, const std::vector<Overlay>& overlays, const std::vector<SoundEffect>& effects, std::int64_t oldBody,
                          std::int64_t oldTotal) {
    const std::int64_t body = cut.bodyFrames();
    if (body <= 0) return;
    const std::int64_t total = cut.totalFrames();
    for (Overlay overlay : overlays) {
        const std::int64_t oldEnd = overlay.endFrame();
        const std::int64_t card = total - body;  // how long the end card is now; 0 when it is off
        // (Without an end card there is no "very end" to reach across: only what covered the video from its first frame follows its end.)
        const bool toVeryEnd = oldEnd > oldBody && (oldTotal > oldBody ? oldEnd >= oldTotal : overlay.timelineFrame == 0);
        if (oldBody > 0 && overlay.timelineFrame >= oldBody) {
            // On the end card (a badge): as far into it as it was, and as long,
            // fitted into a shorter card. With the card off it keeps its place
            // past the end, unseen, and is there again when the card is back.
            const std::int64_t into = overlay.timelineFrame - oldBody;
            if (card > 0) overlay.durationFrames = std::clamp<std::int64_t>(overlay.durationFrames, 1, card);
            overlay.timelineFrame = body + (card > 0 ? std::min(into, card - overlay.durationFrames) : into);
            overlay.durationFrames = std::max<std::int64_t>(overlay.durationFrames, 1);
        } else if (oldBody > 0 && toVeryEnd) {
            // Over the shots and on to the very end of the video: still to the
            // very end. A watermark keeps its start; what began in the later
            // half of the shots (a call to action over the last seconds)
            // begins as long before their end as it did.
            if (overlay.timelineFrame * 2 >= oldBody) overlay.timelineFrame += body - oldBody;
            overlay.timelineFrame = std::clamp<std::int64_t>(overlay.timelineFrame, 0, body - 1);
            overlay.durationFrames = std::max<std::int64_t>(std::max(total, body + oldEnd - oldBody) - overlay.timelineFrame, 1);
        } else {
            // Fitted inside the new edit: as long as it was if there is room, ending with the edit if it ran past it.
            overlay.durationFrames = std::clamp<std::int64_t>(overlay.durationFrames, 1, body);
            overlay.timelineFrame = std::clamp<std::int64_t>(overlay.timelineFrame, 0, body - overlay.durationFrames);
        }
        // The user's version of an overlay replaces the new edit's own of the same name.
        const auto same = std::find_if(cut.overlays.begin(), cut.overlays.end(), [&](const Overlay& o) {
            return o.id == overlay.id || (overlay.kind != OverlayKind::Text && overlay.kind != OverlayKind::Picture && o.kind == overlay.kind &&
                                          (o.kind == OverlayKind::Notice || o.kind == OverlayKind::StudioCard || o.kind == OverlayKind::TitleCard ||
                                           o.kind == OverlayKind::CharacterCard || o.kind == OverlayKind::ProgressBar || o.kind == OverlayKind::Captions));
        });
        if (same != cut.overlays.end()) {
            *same = std::move(overlay);
        } else {
            cut.overlays.push_back(std::move(overlay));
        }
    }
    for (SoundEffect effect : effects) {
        // One on the end card stays as far into it as it was.
        if (oldBody > 0 && effect.timelineFrame >= oldBody) effect.timelineFrame += body - oldBody;
        effect.timelineFrame = std::clamp<std::int64_t>(effect.timelineFrame, 0, std::max<std::int64_t>(total - 1, 0));
        const auto same = std::find_if(cut.soundEffects.begin(), cut.soundEffects.end(), [&](const SoundEffect& e) { return e.id == effect.id; });
        if (same != cut.soundEffects.end()) {
            *same = std::move(effect);
        } else {
            cut.soundEffects.push_back(std::move(effect));
        }
    }
}

bool EditSession::applyAutoEdit(const Cut& cut, Time musicIn, std::uint64_t seed, const std::vector<MusicPiece>& musicPlan) {
    begin("Automatic edit", false);
    const std::string id = editCut().id, name = editCut().name;
    // Texts, pictures, cards and sound effects the user made or changed are
    // theirs: a new edit, of whatever length, keeps them.
    std::vector<Overlay> ownOverlays;
    for (const Overlay& overlay : editCut().overlays) {
        if (overlay.locked) ownOverlays.push_back(overlay);
    }
    std::vector<SoundEffect> ownEffects;
    for (const SoundEffect& effect : editCut().soundEffects) {
        if (effect.locked) ownEffects.push_back(effect);
    }
    const EndCard endCard = editCut().endCard;
    const std::int64_t oldBody = editCut().bodyFrames(), oldTotal = editCut().totalFrames();
    // The user's own sounds on the timeline are theirs: a new edit keeps them.
    std::vector<AudioClip> audioClips = editCut().audioClips;
    if (project_.mode == ProjectMode::DevLog) {
        // A dev log's voice is part of the edit: the old pieces of the
        // recording go, the new ones come in; the user's other sounds stay.
        std::erase_if(audioClips, [&](const AudioClip& clip) {
            return std::any_of(project_.sources.begin(), project_.sources.end(), [&](const ProjectSource& s) { return s.file == clip.file; });
        });
        for (AudioClip voice : cut.audioClips) {
            if (audioClips.size() >= kMaxAudioClips) break;
            const bool taken = std::any_of(audioClips.begin(), audioClips.end(), [&](const AudioClip& c) { return c.id == voice.id; });
            if (taken) voice.id += "_voice";
            audioClips.push_back(std::move(voice));
        }
    }
    editCut() = cut;
    editCut().handEdited = false;
    editCut().audioClips = std::move(audioClips);
    // The cut keeps its identity and its end card; only its contents are new.
    editCut().id = id;
    editCut().name = name;
    editCut().endCard = endCard;
    // A spotlight's or dev log's end card is as long as its settings say (long enough to scan a code).
    if (project_.mode != ProjectMode::Trailer) editCut().endCard.durationFrames = cut.endCard.durationFrames;
    keepOwn(editCut(), ownOverlays, ownEffects, oldBody, oldTotal);
    project_.musicIn = musicIn;
    project_.musicPlan = musicPlan;
    project_.seed = seed;
    return commit();
}

bool EditSession::setEndCard(const EndCard& endCard, bool coalesce) {
    if (editCut().endCard == endCard) return true;
    begin("Change end card", coalesce);
    editCut().endCard = endCard;
    return commit();
}

bool EditSession::addSound(SfxKind kind, const fs::path& file) {
    if (file.empty() || project_.sounds.size() >= kMaxProjectSounds) return false;
    for (const ProjectSound& sound : project_.sounds) {
        if (sound.kind == kind && sound.file == file) return false;
    }
    begin("Add a sound", false);
    project_.sounds.push_back({kind, file});
    return commit();
}

bool EditSession::removeSound(std::size_t index) {
    if (index >= project_.sounds.size()) return false;
    begin("Remove a sound", false);
    project_.sounds.erase(project_.sounds.begin() + static_cast<std::ptrdiff_t>(index));
    return commit();
}

bool EditSession::setMix(double gameSoundGainDb, double effectsGainDb, bool coalesce) {
    begin("Change levels", coalesce);
    project_.gameSoundGainDb = gameSoundGainDb;
    project_.effectsGainDb = effectsGainDb;
    return commit();
}

bool EditSession::setGameHitsOnly(bool hitsOnly) {
    if (project_.gameHitsOnly == hitsOnly) return true;
    begin("Change the game sound", false);
    project_.gameHitsOnly = hitsOnly;
    return commit();
}

bool EditSession::setSoundsGain(double gainDb, bool coalesce) {
    begin("Change levels", coalesce);
    project_.soundsGainDb = gainDb;
    return commit();
}

bool EditSession::setMuted(const MixMutes& muted) {
    if (project_.muted == muted) return true;
    begin("Mute or unmute", false);
    project_.muted = muted;
    return commit();
}

bool EditSession::setMusic(const fs::path& file, double gainDb, Time musicIn, bool coalesce) {
    begin("Change music", coalesce);
    // A different song makes the joined music meaningless until the next automatic edit.
    if (file != project_.music) {
        project_.musicPlan.clear();
        // The other cuts' places in the old song mean nothing in the new one.
        for (Cut& cut : project_.cuts) cut.timing.musicPlan.clear(), cut.timing.musicIn = Time{};
    }
    if (file.empty()) project_.moreMusic.clear(), project_.moreCredits.clear();
    project_.music = file;
    project_.musicGainDb = gainDb;
    project_.musicIn = musicIn;
    return commit();
}

bool EditSession::setDevLog(const DevLog& devlog, bool coalesce) {
    if (project_.devlog == devlog) return true;
    begin("Change the dev log", coalesce);
    project_.devlog = devlog;
    return commit();
}

bool EditSession::setMoreMusic(const std::vector<fs::path>& files) {
    if (project_.moreMusic == files) return true;
    begin("Change the songs", false);
    // Each song keeps what was written about it, wherever it is in the list now.
    std::vector<MusicCredit> credits(files.size());
    std::vector<bool> taken(project_.moreMusic.size(), false);
    for (std::size_t i = 0; i < files.size(); ++i) {
        for (std::size_t was = 0; was < std::min(taken.size(), project_.moreCredits.size()); ++was) {
            if (taken[was] || project_.moreMusic[was] != files[i]) continue;
            credits[i] = project_.moreCredits[was];
            taken[was] = true;
            break;
        }
    }
    project_.moreMusic = files;
    project_.moreCredits = std::move(credits);
    project_.musicPlan.clear();
    for (Cut& cut : project_.cuts) cut.timing.musicPlan.clear();
    return commit();
}

bool EditSession::setThumbnailWords(const std::string& words, bool coalesce) {
    if (project_.thumbnailWords == words) return true;
    begin("Change the thumbnail words", coalesce);
    project_.thumbnailWords = words;
    return commit();
}

bool EditSession::setClickbaitWords(const std::string& words, bool coalesce) {
    if (project_.clickbaitWords == words) return true;
    begin("Change the clickbait words", coalesce);
    project_.clickbaitWords = words;
    return commit();
}

bool EditSession::setMusicCrossfade(double seconds, bool coalesce) {
    if (project_.musicCrossfadeSeconds == seconds) return true;
    begin("Change the crossfade", coalesce);
    project_.musicCrossfadeSeconds = seconds;
    return commit();
}

bool EditSession::setMusicCredit(const MusicCredit& credit, bool coalesce) {
    if (project_.musicCredit == credit) return true;
    begin("Change music credit", coalesce);
    project_.musicCredit = credit;
    return commit();
}

bool EditSession::setSongCredit(std::size_t track, const MusicCredit& credit, bool coalesce) {
    if (track == 0) return setMusicCredit(credit, coalesce);
    if (track > project_.moreMusic.size()) return false;
    if (track <= project_.moreCredits.size() && project_.moreCredits[track - 1] == credit) return true;
    begin("Change the credit of song " + std::to_string(track + 1), coalesce);
    project_.moreCredits.resize(project_.moreMusic.size());
    project_.moreCredits[track - 1] = credit;
    return commit();
}

int EditSession::applyHudFix(const EdgeTrim& trim, const std::vector<CoverRect>& covers, const std::string& except) {
    const auto untouched = [&](const ProjectSource& source) { return source.id != except && !source.trim.any() && source.covers.empty(); };
    if ((!trim.any() && covers.empty()) || std::none_of(project_.sources.begin(), project_.sources.end(), untouched)) return 0;
    begin("Hide the HUD", false);
    int changed = 0;
    for (ProjectSource& source : project_.sources) {
        if (!untouched(source)) continue;  // what the user set by hand stays
        source.trim = trim;
        source.covers = covers;
        ++changed;
    }
    return commit() ? changed : 0;
}

bool EditSession::clearHudFix() {
    if (std::none_of(project_.sources.begin(), project_.sources.end(),
                     [](const ProjectSource& source) { return source.trim.any() || !source.covers.empty(); })) {
        return true;
    }
    begin("Show the HUD", false);
    for (ProjectSource& source : project_.sources) {
        source.trim = {};
        source.covers.clear();
    }
    return commit();
}

bool EditSession::setEditChoices(const EditChoices& choices, bool coalesce) {
    if (project_.edit == choices) return true;
    if (choices.kind < 0 || choices.kind > 2 || choices.ignoreHud < 0 || choices.ignoreHud > 2 || choices.barShift < 0 ||
        choices.barShift > 3 || !validEditSeconds(choices.seconds) || choices.camera < 0 || choices.camera > 2 || choices.effects < 0 || choices.effects > 2 || !(choices.bpm >= 0.0 && choices.bpm <= 400.0) ||
        !(choices.drop <= 36000.0) || choices.impacts < 0 || choices.impacts > 2 ||
        choices.opening < 0 || choices.opening > 2 || choices.hookText.size() > 200) {
        return false;
    }
    begin("Change the automatic edit", coalesce);
    project_.edit = choices;
    return commit();
}

bool EditSession::setMode(ProjectMode mode) {
    if (project_.mode == mode) return true;
    begin(std::string("Switch to ") + projectModeLabel(mode), false);
    project_.mode = mode;
    return commit();
}

bool EditSession::setSpotlight(const Spotlight& spotlight, bool coalesce) {
    if (project_.spotlight == spotlight) return true;
    begin("Change the spotlight", coalesce);
    project_.spotlight = spotlight;
    return commit();
}

bool EditSession::setLinks(const std::vector<Link>& links, bool coalesce) {
    if (project_.links == links) return true;
    begin("Change the links", coalesce);
    project_.links = links;
    return commit();
}

bool EditSession::setName(const std::string& name) {
    begin("Rename project", true);
    project_.name = name;
    return commit();
}

}  // namespace tbr
