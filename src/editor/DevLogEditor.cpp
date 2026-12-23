#include "editor/DevLogEditor.hpp"

#include "core/Random.hpp"
#include "core/VideoDescription.hpp"
#include "media/AudioReader.hpp"
#include "media/MediaInfo.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>

namespace tbr::editor {
namespace {

using analysis::FootageAnalysis;

constexpr double kStep = VoiceLevels::kStep;

Time timeAt(std::size_t index) { return Time::fromSecondsRounded(static_cast<double>(index) * kStep); }

/// Runs of speech as index ranges [first, last) into the levels, found
/// against a threshold between the recording's quiet and loud levels.
/// Empty with `clear` false when speech and quiet cannot be told apart.
struct SpeechRuns {
    std::vector<std::pair<std::size_t, std::size_t>> runs;
    bool clear = false;
};

SpeechRuns speechRuns(const VoiceLevels& levels) {
    SpeechRuns result;
    const std::size_t n = levels.db.size();
    if (n == 0) return result;
    std::vector<float> sorted = levels.db;
    const auto percentile = [&](double p) {
        const auto k = static_cast<std::size_t>(p * static_cast<double>(n - 1));
        std::nth_element(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(k), sorted.end());
        return sorted[k];
    };
    // The room: the quietest few percent (a talk can be nearly all speech),
    // but not digital silence, which would make every breath count as a word.
    const float quiet = std::max(percentile(0.02), -80.0f);
    const float loud = percentile(0.95);
    // Under 12 dB between the room and the voice there is no telling them apart.
    if (loud - quiet < 12.0f) return result;
    result.clear = true;
    // Soft syllables sit well under the loud ones, but not 30 dB under.
    const float threshold = std::max({quiet + 8.0f, quiet + 0.3f * (loud - quiet), loud - 30.0f});
    // A run shorter than 60 ms is a click or a knock, not a word.
    constexpr std::size_t kShortest = 6;
    std::size_t i = 0;
    while (i < n) {
        if (levels.db[i] <= threshold) {
            ++i;
            continue;
        }
        const std::size_t first = i;
        while (i < n && levels.db[i] > threshold) ++i;
        if (i - first >= kShortest) result.runs.emplace_back(first, i);
    }
    return result;
}

/// The liveliest stretches of each cut-away video, best first.
struct Highlight {
    const AutoEditSource* source = nullptr;
    Time in{};
    double score = 0.0;
};

std::vector<Highlight> findHighlights(const std::vector<AutoEditSource>& sources, Time length) {
    std::vector<Highlight> found;
    for (const AutoEditSource& source : sources) {
        const FootageAnalysis* footage = source.analysis;
        if (!footage || footage->windows.empty() || footage->duration() < length) continue;
        // Never what is marked never, nor a menu or a still screen unless it is marked "allow".
        const auto may = [&](Time in) {
            const auto marked = [&](MarkKind kind, bool whole) {
                return std::any_of(source.marks.begin(), source.marks.end(), [&](const SourceMark& mark) {
                    return mark.kind == kind && (whole ? mark.in <= in && in + length <= mark.out : mark.in < in + length && in < mark.out);
                });
            };
            return !marked(MarkKind::Never, false) && (footage->usableOver(in, length) || marked(MarkKind::Allow, true));
        };
        for (Time in{}; in + length <= footage->duration();) {
            if (!may(in)) {
                in = in + footage->windowLength;
                continue;
            }
            found.push_back({&source, in, footage->intensityOver(in, length)});
            in = in + length;
        }
    }
    std::stable_sort(found.begin(), found.end(), [](const Highlight& a, const Highlight& b) { return a.score > b.score; });
    constexpr std::size_t kMost = 200;
    if (found.size() > kMost) found.resize(kMost);
    // Take turns between the videos: the best of another video comes before
    // the second best of the same one.
    std::vector<Highlight> turns;
    while (!found.empty()) {
        auto pick = found.begin();
        if (!turns.empty()) {
            const auto other = std::find_if(found.begin(), found.end(), [&](const Highlight& h) { return h.source != turns.back().source; });
            if (other != found.end()) pick = other;
        }
        turns.push_back(*pick);
        found.erase(pick);
    }
    return turns;
}

}  // namespace

std::string measureVoice(const std::filesystem::path& file, VoiceLevels& levels, const std::function<bool(double)>& progress) {
    levels.db.clear();
    const media::ProbeResult probed = media::probe(file);
    if (!probed.ok()) return probed.error;
    if (!probed.info->audio) return "the recording has no sound";
    std::string error;
    std::unique_ptr<media::AudioReader> reader = media::AudioReader::open(*probed.info, error);
    if (!reader) return error;
    constexpr std::size_t kWindow = 480;  // 10 ms at 48 kHz
    constexpr std::size_t kChunk = kWindow * 100;
    std::vector<float> chunk(kChunk * 2);
    const double total = std::max(1.0, probed.info->duration.seconds() * 48000.0);
    double sum = 0.0;
    std::size_t inWindow = 0, read = 0;
    for (;;) {
        const std::size_t got = reader->read(chunk.data(), kChunk);
        for (std::size_t i = 0; i < got; ++i) {
            const double mono = 0.5 * (static_cast<double>(chunk[i * 2]) + static_cast<double>(chunk[i * 2 + 1]));
            sum += mono * mono;
            if (++inWindow == kWindow) {
                levels.db.push_back(static_cast<float>(10.0 * std::log10(sum / kWindow + 1e-12)));
                sum = 0.0;
                inWindow = 0;
            }
        }
        read += got;
        if (got < kChunk) break;
        if (progress && !progress(std::min(1.0, static_cast<double>(read) / total))) return "canceled";
    }
    if (inWindow > 0) levels.db.push_back(static_cast<float>(10.0 * std::log10(sum / static_cast<double>(inWindow) + 1e-12)));
    return reader->error();
}

std::vector<TimeSpan> findSpeech(const VoiceLevels& levels, double silenceSeconds) {
    const Time whole = levels.length();
    if (levels.db.empty()) return {};
    const SpeechRuns speech = speechRuns(levels);
    if (!speech.clear) return {{Time{}, whole}};
    if (speech.runs.empty()) return {};
    // Pauses up to the set length stay as they are; longer ones are cut,
    // leaving this much room after the last word and before the next.
    const double pad = std::min(0.25, silenceSeconds * 0.4);
    const auto padSteps = static_cast<std::size_t>(std::llround(pad / kStep));
    const auto longest = static_cast<std::size_t>(std::llround(silenceSeconds / kStep));
    std::vector<std::pair<std::size_t, std::size_t>> kept;
    for (const auto& run : speech.runs) {
        if (!kept.empty() && run.first - kept.back().second <= longest) {
            kept.back().second = run.second;
        } else {
            kept.push_back(run);
        }
    }
    std::vector<TimeSpan> spans;
    const std::size_t n = levels.db.size();
    for (const auto& [first, last] : kept) {
        const std::size_t from = first > padSteps ? first - padSteps : 0;
        const std::size_t to = std::min(n, last + padSteps);
        if (!spans.empty() && timeAt(from) <= spans.back().out) {
            spans.back().out = timeAt(to);
        } else {
            spans.push_back({timeAt(from), timeAt(to)});
        }
    }
    if (!spans.empty()) spans.back().out = std::min(spans.back().out, whole);
    return spans;
}

std::vector<DevLogChapter> suggestChapters(const VoiceLevels& levels, Time minimumGap) {
    const SpeechRuns speech = speechRuns(levels);
    struct Pause {
        Time at;
        std::size_t length;
    };
    std::vector<Pause> pauses;
    constexpr std::size_t kLongPause = 120;  // 1.2 s
    for (std::size_t i = 1; i < speech.runs.size(); ++i) {
        const std::size_t gap = speech.runs[i].first - speech.runs[i - 1].second;
        // The chapter starts a little before the speech comes back.
        if (gap >= kLongPause) pauses.push_back({timeAt(speech.runs[i].first - std::min<std::size_t>(20, gap / 2)), gap});
    }
    // The longest pauses win; each keeps its neighbors at a distance.
    std::stable_sort(pauses.begin(), pauses.end(), [](const Pause& a, const Pause& b) { return a.length > b.length; });
    const Time end = levels.length();
    std::vector<Time> chosen;
    for (const Pause& pause : pauses) {
        if (pause.at < minimumGap || end - pause.at < Time{minimumGap.ticks() / 2}) continue;
        const bool crowded = std::any_of(chosen.begin(), chosen.end(), [&](Time other) {
            return (pause.at > other ? pause.at - other : other - pause.at) < minimumGap;
        });
        if (!crowded) chosen.push_back(pause.at);
        if (chosen.size() + 1 >= kMaxDevLogChapters) break;
    }
    std::sort(chosen.begin(), chosen.end());
    std::vector<DevLogChapter> chapters;
    for (std::size_t i = 0; i < chosen.size(); ++i) chapters.push_back({"Part " + std::to_string(i + 2), chosen[i]});
    return chapters;
}

TimeSpan suggestHook(const VoiceLevels& levels, const std::vector<TimeSpan>& speech) {
    const SpeechRuns words = speechRuns(levels);
    const Time whole = levels.length();
    const Time fallback = std::min(whole, Time::fromSeconds(4));
    if (!words.clear || words.runs.empty()) return {Time{}, fallback};
    // Word groups: runs with less than a quarter second between them.
    std::vector<std::pair<std::size_t, std::size_t>> groups;
    for (const auto& run : words.runs) {
        if (!groups.empty() && run.first - groups.back().second < 25) {
            groups.back().second = run.second;
        } else {
            groups.push_back(run);
        }
    }
    const auto inSpeech = [&](Time t) {
        return speech.empty() || std::any_of(speech.begin(), speech.end(), [&](const TimeSpan& s) { return t >= s.in && t <= s.out; });
    };
    // Away from the opening of a longer recording, which plays again straight after.
    const std::size_t notBefore = whole > Time::fromSeconds(60) ? 1500 : 0;
    double bestScore = -1e9;
    TimeSpan best{Time{}, fallback};
    for (std::size_t g = 0; g < groups.size(); ++g) {
        if (groups[g].first < notBefore) continue;
        const std::size_t start = groups[g].first >= 10 ? groups[g].first - 10 : 0;
        // The furthest group end that keeps the hook within three to five seconds.
        std::optional<std::size_t> stop;
        for (std::size_t h = g; h < groups.size(); ++h) {
            const std::size_t end = groups[h].second + 10;
            if (end - start > 500) break;
            if (end - start >= 300) stop = end;
        }
        if (!stop) continue;
        double sum = 0.0;
        for (std::size_t i = start; i < std::min(*stop, levels.db.size()); ++i) sum += levels.db[i];
        const double score = sum / static_cast<double>(*stop - start);
        if (score > bestScore && inSpeech(timeAt(start)) && inSpeech(timeAt(*stop))) {
            bestScore = score;
            best = {timeAt(start), std::min(whole, timeAt(*stop))};
        }
    }
    return best;
}

DevLogResult devlogEdit(const DevLog& devlog, const VoiceLevels& levels, const AutoEditSource& recording,
                        const std::vector<AutoEditSource>& cutaways, const DevLogOptions& options) {
    DevLogResult result;
    const Rate rate = options.frameRate;
    const double fps = rate.perSecond();
    Random random(options.seed);
    const auto framesOf = [&](double seconds) { return std::max<std::int64_t>(1, std::llround(seconds * fps)); };
    if (levels.db.empty()) {
        result.error = "the recording has no sound to follow";
        return result;
    }
    const Time length = levels.length();

    // --- what of the recording is kept ---------------------------------------------------
    std::vector<TimeSpan> kept;
    if (devlog.trimSilences) kept = findSpeech(levels, devlog.silenceSeconds);
    if (kept.empty()) {
        if (devlog.trimSilences) result.notes.push_back("No speech was heard in the recording, so it is kept whole.");
        kept = {{Time{}, length}};
    }
    if (devlog.trimSilences && speechRuns(levels).clear == false) {
        result.notes.push_back("The voice could not be told apart from the background, so no pauses were cut.");
    }

    // --- chapters, moved to the nearest pause so no word is cut -------------------------
    std::vector<DevLogChapter> chapters;
    for (const DevLogChapter& chapter : devlog.chapters) {
        if (chapter.at < length) chapters.push_back(chapter);
    }
    if (chapters.empty() && devlog.chapterCards) {
        chapters = suggestChapters(levels);
        if (!chapters.empty()) {
            result.notes.push_back("Chapters were suggested at " + std::to_string(chapters.size()) +
                                   " long pauses. Name them (or mark your own with C) in the Dev log panel.");
        }
    }
    for (std::size_t c = 0; c < chapters.size(); ++c) {
        DevLogChapter& chapter = chapters[c];
        // Never onto (or before) the chapter before, which would swallow it.
        const std::optional<Time> previous = c > 0 ? std::optional<Time>(chapters[c - 1].at) : std::nullopt;
        const auto distanceTo = [&](Time t) { return t > chapter.at ? t - chapter.at : chapter.at - t; };
        // The start of a kept stretch (where speech comes back after a cut
        // pause) within two seconds is the cleanest place.
        std::optional<Time> best;
        for (const TimeSpan& span : kept) {
            if (previous && span.in <= *previous) continue;
            if (distanceTo(span.in) <= Time::fromSeconds(2) && (!best || distanceTo(span.in) < distanceTo(*best))) best = span.in;
        }
        if (!best) {
            // Otherwise the quietest moment within a second and a half.
            const auto count = static_cast<std::ptrdiff_t>(levels.db.size());
            const std::ptrdiff_t center = std::clamp<std::ptrdiff_t>(std::llround(chapter.at.seconds() / kStep), 0, count - 1);
            std::ptrdiff_t quietest = center;
            for (std::ptrdiff_t i = std::max<std::ptrdiff_t>(0, center - 150); i <= std::min(count - 1, center + 150); ++i) {
                if (previous && timeAt(static_cast<std::size_t>(i)) <= *previous) continue;
                if (levels.db[static_cast<std::size_t>(i)] < levels.db[static_cast<std::size_t>(quietest)]) quietest = i;
            }
            best = timeAt(static_cast<std::size_t>(quietest));
        }
        chapter.at = *best;
        // Before the first kept stretch means at its start.
        if (chapter.at < kept.front().in) chapter.at = kept.front().in;
    }
    // Two chapters landing together: the later one's title stays.
    for (std::size_t i = 1; i < chapters.size();) {
        if (chapters[i].at <= chapters[i - 1].at) {
            chapters[i].at = chapters[i - 1].at;
            chapters.erase(chapters.begin() + static_cast<std::ptrdiff_t>(i - 1));
        } else {
            ++i;
        }
    }
    // Split kept stretches at chapters that fall inside them.
    for (const DevLogChapter& chapter : chapters) {
        for (std::size_t i = 0; i < kept.size(); ++i) {
            if (kept[i].in < chapter.at && chapter.at < kept[i].out) {
                const TimeSpan second{chapter.at, kept[i].out};
                kept[i].out = chapter.at;
                kept.insert(kept.begin() + static_cast<std::ptrdiff_t>(i + 1), second);
                break;
            }
        }
    }
    result.usedChapters = chapters;

    // --- the timeline ---------------------------------------------------------------------
    struct Piece {
        enum class Kind { Recording, Hold, Gameplay } kind = Kind::Recording;
        std::int64_t start = 0, frames = 0;
        Time in{};
        const AutoEditSource* source = nullptr;
        double zoom = 1.0;
    };
    std::vector<Piece> pieces;
    const std::vector<Highlight> highlights = devlog.useCutaways ? findHighlights(cutaways, Time::fromSeconds(5)) : std::vector<Highlight>{};
    std::size_t nextHighlight = 0;
    const auto takeHighlight = [&]() -> const Highlight* {
        if (highlights.empty()) return nullptr;
        return &highlights[nextHighlight++ % highlights.size()];
    };
    int voiceNumber = 0, effectNumber = 0;
    const auto addVoice = [&](Time in, std::int64_t start, std::int64_t frames) {
        AudioClip voice;
        voice.id = "v" + std::to_string(++voiceNumber);
        voice.file = options.recordingFile;
        voice.timelineFrame = start;
        voice.durationFrames = frames;
        voice.sourceIn = in;
        voice.gainDb = 0.0;
        voice.duckMusic = true;
        voice.duckDb = devlog.musicDuckDb;
        result.cut.audioClips.push_back(std::move(voice));
    };
    const auto addSound = [&](SfxKind kind, std::int64_t at, double gainDb) {
        result.cut.soundEffects.push_back({"fx" + std::to_string(++effectNumber), kind, at, gainDb, false});
    };
    // The picture under a card: gameplay when cut-aways are on, else the
    // recording all but still, arriving at `next` as the card ends.
    const auto cardPicture = [&](std::int64_t start, std::int64_t frames, Time next) {
        if (const Highlight* pick = takeHighlight()) {
            pieces.push_back({Piece::Kind::Gameplay, start, frames, pick->in, pick->source, 1.0});
        } else {
            const Time travel = Time::fromSecondsRounded(0.1 * static_cast<double>(frames) / fps);
            pieces.push_back({Piece::Kind::Hold, start, frames, next > travel ? next - travel : Time{}, &recording, 1.0});
        }
    };

    std::int64_t frame = 0;
    // The hook.
    if (devlog.hook) {
        TimeSpan hook = devlog.hookOut > devlog.hookIn ? TimeSpan{devlog.hookIn, devlog.hookOut} : suggestHook(levels, kept);
        hook.out = std::min(hook.out, length);
        if (hook.out > hook.in) {
            const std::int64_t frames = framesOf(hook.length().seconds());
            pieces.push_back({Piece::Kind::Recording, frame, frames, hook.in, &recording, 1.0});
            addVoice(hook.in, frame, frames);
            result.hook = hook;
            frame += frames;
        }
    }
    // The title card.
    if (devlog.titleCard) {
        const std::int64_t frames = framesOf(2.0);
        Overlay card;
        card.id = "title_card";
        card.kind = OverlayKind::TitleCard;
        card.anchor = Anchor::Center;
        card.text = devlog.episode;
        card.timelineFrame = frame;
        card.durationFrames = frames;
        result.cut.overlays.push_back(card);
        cardPicture(frame, frames, kept.front().in);
        addSound(SfxKind::Impact, frame, -3.0);
        frame += frames;
    }
    // The recording, with a card at each chapter.
    struct Run {
        std::int64_t start = 0, end = 0;
    };
    std::vector<Run> runs;  // stretches of recording between cards
    struct Placed {
        std::int64_t start = 0, frames = 0;
        Time in{};
    };
    std::vector<Placed> placed;
    const std::int64_t bodyStart = frame;
    std::int64_t firstWords = frame;
    std::size_t nextChapter = 0;
    for (std::size_t i = 0; i < kept.size(); ++i) {
        const TimeSpan& span = kept[i];
        while (nextChapter < chapters.size() && chapters[nextChapter].at <= span.in) {
            const DevLogChapter& chapter = chapters[nextChapter];
            const std::string title = chapter.title.empty() ? "Part " + std::to_string(nextChapter + 1) : chapter.title;
            if (devlog.chapterCards) {
                const std::int64_t frames = framesOf(1.75);
                Overlay card;
                card.id = "chapter" + std::to_string(nextChapter + 1);
                card.kind = OverlayKind::ChapterCard;
                card.anchor = Anchor::Center;
                card.text = title;
                card.timelineFrame = frame;
                card.durationFrames = frames;
                result.cut.overlays.push_back(card);
                cardPicture(frame, frames, span.in);
                addSound(SfxKind::Whoosh, frame, -8.0);
                result.chapters.push_back({title, frame});
                frame += frames;
            } else {
                result.chapters.push_back({title, frame});
            }
            ++nextChapter;
        }
        if (i == 0) firstWords = frame;
        const std::int64_t frames = framesOf(span.length().seconds());
        if (runs.empty() || runs.back().end != frame) runs.push_back({frame, frame});
        runs.back().end = frame + frames;
        placed.push_back({frame, frames, span.in});
        addVoice(span.in, frame, frames);
        frame += frames;
    }
    const std::int64_t bodyEnd = frame;

    // --- cut-aways: gameplay over the voice, about every half minute ------------------------
    std::vector<std::pair<std::int64_t, std::int64_t>> covered;  // [start, end) frames shown as gameplay
    if (devlog.useCutaways && !highlights.empty()) {
        for (const Run& run : runs) {
            std::int64_t at = run.start + framesOf(random.range(10.0, 16.0));
            while (at + framesOf(3.0) < run.end - framesOf(2.0)) {
                // Starting on a jump cut hides it.
                std::int64_t start = at;
                std::int64_t nearest = framesOf(3.0) + 1;
                for (const Placed& p : placed) {
                    if (p.start <= run.start || p.start >= run.end) continue;
                    if (std::llabs(p.start - at) < nearest) {
                        nearest = std::llabs(p.start - at);
                        start = p.start;
                    }
                }
                const std::int64_t end = std::min(start + framesOf(random.range(3.0, 5.0)), run.end - framesOf(1.0));
                if (end - start >= framesOf(2.5)) {
                    const Highlight* pick = takeHighlight();
                    pieces.push_back({Piece::Kind::Gameplay, start, end - start, pick->in, pick->source, 1.0});
                    covered.emplace_back(start, end);
                }
                at = std::max(end, start) + framesOf(random.range(24.0, 36.0));
            }
        }
    }
    const auto coveredAt = [&](std::int64_t f) {
        return std::any_of(covered.begin(), covered.end(), [&](const auto& c) { return f >= c.first && f < c.second; });
    };
    const auto nextCover = [&](std::int64_t f) {
        std::int64_t next = INT64_MAX;
        for (const auto& c : covered) {
            if (c.first >= f) next = std::min(next, c.first);
        }
        return next;
    };

    // --- zoom punches: at jump cuts, or every ten seconds of unbroken talk -----------------
    struct Punch {
        std::int64_t start, end;
        double zoom;
    };
    std::vector<Punch> punches;
    if (devlog.zoomPunches) {
        std::vector<std::int64_t> candidates;
        for (const Placed& p : placed) {
            candidates.push_back(p.start);
            for (std::int64_t f = p.start + framesOf(10.0); f < p.start + p.frames - framesOf(2.0); f += framesOf(10.0)) candidates.push_back(f);
        }
        std::sort(candidates.begin(), candidates.end());
        std::int64_t last = INT64_MIN / 2;
        std::int64_t gap = framesOf(8.0);
        for (const std::int64_t c : candidates) {
            if (c - last < gap || c < firstWords + framesOf(2.0) || coveredAt(c)) continue;
            std::int64_t runEnd = c;
            for (const Run& run : runs) {
                if (c >= run.start && c < run.end) runEnd = run.end;
            }
            const std::int64_t end = std::min({c + framesOf(2.5), runEnd, nextCover(c)});
            if (end - c < framesOf(1.0)) continue;
            punches.push_back({c, end, std::round(random.range(1.10, 1.15) * 100.0) / 100.0});
            last = c;
            gap = framesOf(random.range(8.0, 14.0));
        }
    }

    // --- the recording's picture, around the cut-aways and with the punches ---------------
    for (const Placed& p : placed) {
        std::vector<std::int64_t> marks{p.start, p.start + p.frames};
        for (const auto& c : covered) marks.insert(marks.end(), {c.first, c.second});
        for (const Punch& punch : punches) marks.insert(marks.end(), {punch.start, punch.end});
        std::sort(marks.begin(), marks.end());
        marks.erase(std::unique(marks.begin(), marks.end()), marks.end());
        for (std::size_t m = 0; m + 1 < marks.size(); ++m) {
            const std::int64_t a = marks[m], b = marks[m + 1];
            if (a < p.start || b > p.start + p.frames || a >= b || coveredAt(a)) continue;
            double zoom = 1.0;
            for (const Punch& punch : punches) {
                if (a >= punch.start && a < punch.end) zoom = punch.zoom;
            }
            pieces.push_back({Piece::Kind::Recording, a, b - a, p.in + rate.timeOf(a - p.start), &recording, zoom});
        }
    }

    // --- clips from the pieces, in order --------------------------------------------------
    std::stable_sort(pieces.begin(), pieces.end(), [](const Piece& a, const Piece& b) { return a.start < b.start; });
    std::int64_t clipNumber = 0;
    for (const Piece& piece : pieces) {
        Clip clip;
        clip.id = "auto" + std::to_string(++clipNumber);  // "auto": made by the editor, so remade when settings change
        clip.source = piece.source->id;
        clip.sourceIn = piece.in;
        clip.timelineFrame = piece.start;
        clip.durationFrames = piece.frames;
        // The voice is placed separately, so the picture is silent.
        clip.gameAudioMuted = true;
        clip.speed = piece.kind == Piece::Kind::Hold ? 0.1 : 1.0;
        if (piece.kind == Piece::Kind::Gameplay && piece.source->analysis) aimCrops(clip, *piece.source->analysis, rate);
        if (piece.zoom != 1.0) {
            for (const char* key : {"16:9", "9:16", "1:1", "4:5"}) clip.framing[key].zoom = piece.zoom;
        }
        result.cut.clips.push_back(std::move(clip));
    }

    // --- the progress bar, the episode's name, the end card --------------------------------
    if (devlog.progressBar && bodyEnd > bodyStart) {
        Overlay bar;
        bar.id = "progress";
        bar.kind = OverlayKind::ProgressBar;
        bar.anchor = Anchor::Bottom;
        bar.timelineFrame = bodyStart;
        bar.durationFrames = bodyEnd - bodyStart;
        result.cut.overlays.push_back(bar);
    }
    // Captions run the whole way; the renderer shows words only while the voice plays.
    const bool captions = devlog.captions && !devlog.words.empty() && (devlog.wordsFrom.empty() || devlog.wordsFrom == options.recordingFile);
    if (captions && bodyEnd > 0) {
        Overlay words;
        words.id = "captions";
        words.kind = OverlayKind::Captions;
        words.anchor = Anchor::Bottom;
        words.timelineFrame = 0;
        words.durationFrames = bodyEnd;
        result.cut.overlays.push_back(words);
    } else if (devlog.captions) {
        result.notes.push_back(devlog.words.empty() ? "Captions are on, but the recording's words have not been heard yet: choose Hear the words."
                                                    : "Captions are on, but the words were heard in another recording: hear this one's words.");
    }
    if (devlog.episodeLowerThird && !devlog.episode.empty() && bodyEnd > firstWords + framesOf(1.0)) {
        Overlay name;
        name.id = "episode";
        name.kind = OverlayKind::MoveName;
        name.text = devlog.episode;
        // Above the captions when there are any, so the two never cross.
        name.anchor = captions ? Anchor::TopLeft : Anchor::BottomLeft;
        name.style = "callout";
        name.animation = TextAnimation::Rise;
        name.timelineFrame = firstWords + framesOf(0.5);
        // It leaves before the next card arrives.
        std::int64_t until = bodyEnd;
        for (const Overlay& card : result.cut.overlays) {
            if (card.kind == OverlayKind::ChapterCard && card.timelineFrame > name.timelineFrame) until = std::min(until, card.timelineFrame);
        }
        name.durationFrames = std::min(framesOf(4.0), until - name.timelineFrame);
        if (name.durationFrames >= framesOf(1.5)) result.cut.overlays.push_back(name);
    }
    std::stable_sort(result.cut.overlays.begin(), result.cut.overlays.end(),
                     [](const Overlay& a, const Overlay& b) { return a.timelineFrame < b.timelineFrame; });
    result.cut.endCard.durationFrames = framesOf(devlog.endCardSeconds);
    addSound(SfxKind::Impact, bodyEnd, -4.0);

    // YouTube wants the first chapter at 0:00.
    if (result.chapters.empty() || result.chapters.front().frame > 0) result.chapters.insert(result.chapters.begin(), {"Intro", 0});
    if (result.chapters.size() > kMaxChapters) result.chapters.resize(kMaxChapters);
    result.cut.chapters = result.chapters;

    if (devlog.trimSilences) {
        const double before = length.seconds();
        double after = 0.0;
        for (const TimeSpan& span : kept) after += span.length().seconds();
        if (before - after >= 1.0) {
            result.notes.push_back("Pauses cut: " + clockText(before - after) + " (the recording runs " + clockText(after) + " instead of " +
                                   clockText(before) + ").");
        }
    }
    if (devlog.useCutaways && highlights.empty()) {
        result.notes.push_back("Add gameplay videos to the project for cut-aways over the voice.");
    }
    return result;
}

}  // namespace tbr::editor
