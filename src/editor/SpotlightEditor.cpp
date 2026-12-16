#include "editor/SpotlightEditor.hpp"

#include "core/Random.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>

namespace tbr::editor {
namespace {

using analysis::BeatGrid;
using analysis::FootageAnalysis;

/// The beats of the music from its first bar line on, as times in the music,
/// carried on past the end of the track at the closing tempo.
class Beats {
public:
    explicit Beats(const BeatGrid& grid) {
        if (grid.beats.size() >= static_cast<std::size_t>(grid.firstDownbeat) + 8 && grid.bpm > 0) {
            beats_.assign(grid.beats.begin() + grid.firstDownbeat, grid.beats.end());
        } else {
            beats_.clear();
            for (int i = 0; i < 8; ++i) beats_.push_back(Time{kTicksPerSecond / 2 * i});  // 120 BPM
        }
        // The closing tempo: the average of the last sixteen beats or fewer.
        const std::size_t n = std::min<std::size_t>(16, beats_.size() - 1);
        step_ = (beats_.back() - beats_[beats_.size() - 1 - n]).seconds() / static_cast<double>(n);
        // The overall beat, for turning seconds into beats.
        beatSeconds_ = (beats_.back() - beats_.front()).seconds() / static_cast<double>(beats_.size() - 1);
    }
    [[nodiscard]] Time start() const { return beats_.front(); }
    /// Beat `k` from the first bar line, in the music's time.
    [[nodiscard]] Time at(std::int64_t k) const {
        if (k < static_cast<std::int64_t>(beats_.size())) return beats_[static_cast<std::size_t>(k)];
        const double extra = static_cast<double>(k - static_cast<std::int64_t>(beats_.size()) + 1) * step_;
        return beats_.back() + Time::fromSecondsRounded(extra);
    }
    [[nodiscard]] double beatSeconds() const { return beatSeconds_; }

private:
    std::vector<Time> beats_;
    double step_ = 0.5;
    double beatSeconds_ = 0.5;
};

/// A stretch of footage to show, and for how many beats.
struct Piece {
    const MoveInstance* instance = nullptr;
    Time in{};
    Time length{};  ///< Of footage.
    int beats = 4;
};

/// Splits one instance into the shots it takes at `beatsPerShot` beats a
/// shot, played at normal speed where possible. What does not fill a whole
/// shot is folded into the last one (played a little fast), or becomes a
/// shorter shot, or is held with slow motion, whichever keeps closest to
/// normal speed.
std::vector<Piece> splitInstance(const MoveInstance& instance, int beatsPerShot, double beatSeconds) {
    std::vector<Piece> pieces;
    const double shotSeconds = beatsPerShot * beatSeconds;
    const double total = instance.length().seconds();
    const auto whole = static_cast<std::int64_t>(std::floor(total / shotSeconds + 1e-9));
    const Time shot = Time::fromSecondsRounded(shotSeconds);
    for (std::int64_t i = 0; i < whole; ++i) pieces.push_back({&instance, instance.in + shot * i, shot, beatsPerShot});
    const Time used = shot * whole;
    const Time rest = instance.length() - used;
    if (rest <= Time{}) return pieces;
    double share = rest.seconds() / shotSeconds;  // of a shot, 0 to 1
    if (share < 0.25 && !pieces.empty()) {
        pieces.back().length = pieces.back().length + rest;  // a little faster
        return pieces;
    }
    // A short leftover gets a shorter shot (still on the beat) rather than
    // crawling through a long one.
    int beats = beatsPerShot;
    while (beats > 1 && share < 0.6) {
        beats /= 2;
        share *= 2;
    }
    pieces.push_back({&instance, instance.in + used, rest, beats});
    return pieces;
}

/// The best stretch of `length` inside an instance, and how exciting it is.
struct Highlight {
    const MoveInstance* instance = nullptr;
    Time in{};
    double score = 0;
};

Highlight bestStretch(const MoveInstance& instance, const FootageAnalysis* footage, Time length) {
    Highlight best{&instance, instance.in, -1.0};
    if (instance.length() <= length || !footage || footage->windows.empty()) {
        // No analysis to go by: the middle.
        best.in = instance.length() <= length ? instance.in : instance.in + Time{(instance.length() - length).ticks() / 2};
        best.score = footage && !footage->windows.empty() ? footage->intensityOver(instance.in, instance.length()) : 0.0;
        return best;
    }
    for (Time in = instance.in; in + length <= instance.out; in = in + footage->windowLength) {
        const double score = footage->intensityOver(in, length);
        if (score > best.score) best = {&instance, in, score};
    }
    return best;
}

std::string clockText(double seconds) {
    const auto whole = static_cast<long long>(seconds);
    char text[32];
    if (whole >= 3600) {
        std::snprintf(text, sizeof text, "%lld:%02lld:%02lld", whole / 3600, whole / 60 % 60, whole % 60);
    } else {
        std::snprintf(text, sizeof text, "%lld:%02lld", whole / 60, whole % 60);
    }
    return text;
}

}  // namespace

SpotlightResult spotlightEdit(const Spotlight& spotlight, const std::vector<AutoEditSource>& sources, const SpotlightOptions& options) {
    SpotlightResult result;
    const Rate rate = options.frameRate;
    const double fps = rate.perSecond();
    Random random(options.seed);

    const auto findSource = [&](const std::string& id) -> const AutoEditSource* {
        for (const AutoEditSource& source : sources) {
            if (source.id == id) return &source;
        }
        return nullptr;
    };
    std::size_t instanceCount = 0;
    for (const Move& move : spotlight.moves) {
        for (const MoveInstance& instance : move.instances) {
            if (!findSource(instance.source)) {
                result.error = "the move \"" + move.name + "\" uses a video that is not in the project";
                return result;
            }
            if (instance.length() <= Time{}) {
                result.error = "a clip of the move \"" + move.name + "\" ends before it starts";
                return result;
            }
            ++instanceCount;
        }
    }
    if (instanceCount == 0) {
        result.error = "add a move and mark at least one clip of it";
        return result;
    }

    const Beats beats(options.beats);
    result.musicIn = beats.start();
    const double beatSeconds = beats.beatSeconds();
    const double barSeconds = 4 * beatSeconds;
    const auto frameAt = [&](std::int64_t beat) { return rate.indexAt(rate.snapNearest(beats.at(beat) - result.musicIn)); };
    const auto analysisOf = [&](const MoveInstance& instance) { return findSource(instance.source)->analysis; };

    // Puts footage on the timeline from frame `start` to `end`: `length` of it
    // from `in`, sped up or slowed down to fit exactly.
    std::int64_t clipNumber = 0;
    const auto place = [&](const MoveInstance& instance, Time in, Time length, std::int64_t start, std::int64_t end) -> Clip& {
        Clip clip;
        clip.id = "s" + std::to_string(++clipNumber);
        clip.source = instance.source;
        clip.sourceIn = in;
        clip.timelineFrame = start;
        clip.durationFrames = std::max<std::int64_t>(1, end - start);
        const double seconds = static_cast<double>(clip.durationFrames) / fps;
        clip.speed = std::clamp(length.seconds() / seconds, 0.1, 8.0);
        // The clip's own sound plays at normal speed from its start, so it
        // would drift away from a sped-up or slowed picture: the music carries it.
        clip.gameAudioMuted = std::abs(clip.speed - 1.0) > 0.03;
        if (const FootageAnalysis* footage = analysisOf(instance)) {
            // Keep slow motion inside the capture.
            const Time travel = Time::fromSecondsRounded(clip.speed * seconds);
            if (footage->duration() > Time{} && clip.sourceIn + travel > footage->duration()) {
                clip.sourceIn = std::max(Time{}, footage->duration() - travel);
            }
            aimCrops(clip, *footage, rate);
        }
        result.cut.clips.push_back(std::move(clip));
        return result.cut.clips.back();
    };

    // --- the highlights: the most exciting bar of each clip, for the opening --------------
    std::vector<Highlight> highlights;
    for (const Move& move : spotlight.moves) {
        for (const MoveInstance& instance : move.instances) {
            highlights.push_back(bestStretch(instance, analysisOf(instance), Time::fromSecondsRounded(barSeconds)));
        }
    }
    std::stable_sort(highlights.begin(), highlights.end(), [](const Highlight& a, const Highlight& b) { return a.score > b.score; });
    std::size_t nextHighlight = 0;
    // Footage for `beatsLong` beats from beat `at`: the next highlight in turn.
    const auto fillWithHighlight = [&](std::int64_t at, std::int64_t beatsLong) {
        const Highlight& pick = highlights[nextHighlight++ % highlights.size()];
        const Time wanted = beats.at(at + beatsLong) - beats.at(at);
        const Time available = pick.instance->out - pick.in;
        // Played at normal speed if the clip is long enough, else held with slow motion.
        place(*pick.instance, pick.in, std::min(wanted, available), frameAt(at), frameAt(at + beatsLong));
    };

    std::int64_t beat = 0;
    Overlay titleCard, characterCard;
    // --- cold open: the strongest moment, before anything else ---------------------------
    if (spotlight.coldOpen) {
        const std::int64_t bars = barSeconds >= 2.0 ? 1 : 2;
        fillWithHighlight(beat, bars * 4);
        beat += bars * 4;
    }
    // --- the studio's card --------------------------------------------------------------
    if (options.studioCard) {
        Overlay card;
        card.id = "studio_card";
        card.kind = OverlayKind::StudioCard;
        card.timelineFrame = frameAt(beat);
        card.durationFrames = frameAt(beat + 4) - card.timelineFrame;
        result.cut.overlays.push_back(card);
        fillWithHighlight(beat, 4);
        beat += 4;
    }
    // --- the game's title, slamming in on a downbeat -------------------------------------
    {
        const std::int64_t bars = barSeconds < 1.5 ? 2 : 1;
        titleCard.id = "title_card";
        titleCard.kind = OverlayKind::TitleCard;
        titleCard.anchor = Anchor::Center;
        titleCard.timelineFrame = frameAt(beat);
        titleCard.durationFrames = frameAt(beat + bars * 4) - titleCard.timelineFrame;
        result.cut.overlays.push_back(titleCard);
        for (std::int64_t b = 0; b < bars; ++b) fillWithHighlight(beat + b * 4, 4);
        beat += bars * 4;
    }
    // --- the character's reveal: two to five seconds --------------------------------------
    {
        std::int64_t bars = 2;
        if (2 * barSeconds < 2.0) bars = 4;
        if (2 * barSeconds > 5.0) bars = 1;
        characterCard.id = "character_card";
        characterCard.kind = OverlayKind::CharacterCard;
        characterCard.text = spotlight.character;
        characterCard.file = spotlight.portrait;
        characterCard.anchor = Anchor::Center;
        characterCard.timelineFrame = frameAt(beat);
        characterCard.durationFrames = frameAt(beat + bars * 4) - characterCard.timelineFrame;
        result.cut.overlays.push_back(characterCard);
        for (std::int64_t b = 0; b < bars; ++b) fillWithHighlight(beat + b * 4, 4);
        beat += bars * 4;
    }
    result.chapters.push_back({"Intro", 0});

    // --- the moves, in order --------------------------------------------------------------
    std::vector<std::int64_t> moveStarts;
    std::int64_t frame = frameAt(beat);
    for (std::size_t m = 0; m < spotlight.moves.size(); ++m) {
        const Move& move = spotlight.moves[m];
        if (move.instances.empty()) continue;
        const std::string title = move.name.empty() ? "Move " + std::to_string(m + 1) : move.name;
        moveStarts.push_back(frame);
        result.chapters.push_back({title, frame});
        const std::size_t firstClip = result.cut.clips.size();
        if (spotlight.beatSync) {
            const int beatsPerShot = beatsPerShotAt(move.cutSpeed > 0 ? move.cutSpeed : spotlight.cutSpeed);
            // Each clip's shots, then taken in turn: one shot of each clip, round and round.
            std::vector<std::vector<Piece>> queues;
            for (const MoveInstance& instance : move.instances) queues.push_back(splitInstance(instance, beatsPerShot, beatSeconds));
            std::vector<Piece> order;
            for (std::size_t round = 0;; ++round) {
                bool any = false;
                for (const auto& queue : queues) {
                    if (round < queue.size()) {
                        order.push_back(queue[round]);
                        any = true;
                    }
                }
                if (!any) break;
            }
            // Whole bars: the shots played fastest give up the extra beats.
            std::int64_t total = 0;
            for (const Piece& piece : order) total += piece.beats;
            for (std::int64_t pad = (4 - total % 4) % 4; pad > 0; --pad) {
                const auto fastest = std::max_element(order.begin(), order.end(), [&](const Piece& a, const Piece& b) {
                    return a.length.seconds() / a.beats < b.length.seconds() / b.beats;
                });
                ++fastest->beats;
            }
            const std::int64_t moveBeat = beat;
            for (std::size_t p = 0; p < order.size(); ++p) {
                const Piece& piece = order[p];
                Clip& clip = place(*piece.instance, piece.in, piece.length, frameAt(beat), frameAt(beat + piece.beats));
                // Wild: a jolt on every other bar line inside the move as well.
                if (spotlight.intensity == Intensity::Wild && p > 0 && (beat - moveBeat) % 8 == 0) {
                    const TransitionType kick = random.below(2) == 0 ? TransitionType::Shake : TransitionType::RgbSplit;
                    const auto frames = static_cast<std::int64_t>(std::llround(defaultTransitionSeconds(kick) * fps));
                    if (frames >= 4 && frames <= 2 * clip.durationFrames) clip.transition = {kick, frames};
                }
                beat += piece.beats;
            }
            frame = frameAt(beat);
        } else {
            // Off the beat: each clip whole, at normal speed, one after another.
            for (const MoveInstance& instance : move.instances) {
                const auto frames = std::max<std::int64_t>(1, std::llround(instance.length().seconds() * fps));
                place(instance, instance.in, instance.length(), frame, frame + frames);
                frame += frames;
            }
            // The next move starts on the next bar line... of the music still playing.
            std::int64_t bar = beat;
            while (frameAt(bar) < frame) bar += 4;
            // Rather than leave a gap, the last clip of the move runs on to it in slow motion.
            Clip& last = result.cut.clips.back();
            const std::int64_t gap = frameAt(bar) - frame;
            if (gap > 0) {
                const double travel = last.speed * static_cast<double>(last.durationFrames);
                last.durationFrames += gap;
                last.speed = std::clamp(travel / static_cast<double>(last.durationFrames), 0.1, 8.0);
                last.gameAudioMuted = std::abs(last.speed - 1.0) > 0.03;
            }
            beat = bar;
            frame = frameAt(beat);
        }

        // The move's name, as it begins: two bars, or the whole move if shorter.
        Overlay name;
        name.id = "move_name" + std::to_string(m + 1);
        name.kind = OverlayKind::MoveName;
        name.text = title;
        name.anchor = Anchor::BottomLeft;
        name.style = "callout";
        name.scale = (m == 0 || m + 1 == spotlight.moves.size()) ? 1.4 : 1.0;
        switch (spotlight.look) {
            case SpotlightLook::Clean: name.animation = TextAnimation::Rise; break;
            case SpotlightLook::Metal: name.animation = TextAnimation::Slam; break;
            case SpotlightLook::Arcade: name.animation = TextAnimation::Glitch; break;
        }
        name.timelineFrame = result.cut.clips[firstClip].timelineFrame;
        const auto twoBars = static_cast<std::int64_t>(std::llround(2 * barSeconds * fps));
        name.durationFrames = std::max<std::int64_t>(1, std::min(twoBars, frame - name.timelineFrame));
        result.cut.overlays.push_back(name);

        // An effect as the move begins; plain cuts inside it (unless Wild).
        constexpr TransitionType kCalm[] = {TransitionType::Flash, TransitionType::ZoomPunch, TransitionType::SlashWipe};
        constexpr TransitionType kPunchy[] = {TransitionType::SlashWipe, TransitionType::WhipLeft, TransitionType::WhipRight,
                                              TransitionType::ZoomPunch, TransitionType::HitStop, TransitionType::RgbSplit};
        constexpr TransitionType kWild[] = {TransitionType::HitStop, TransitionType::SlashWipe, TransitionType::Glitch,
                                            TransitionType::Shake, TransitionType::RgbSplit, TransitionType::Flash};
        TransitionType choice = TransitionType::Cut;
        switch (spotlight.intensity) {
            case Intensity::Calm: choice = kCalm[random.below(std::size(kCalm))]; break;
            case Intensity::Punchy: choice = kPunchy[random.below(std::size(kPunchy))]; break;
            case Intensity::Wild: choice = kWild[random.below(std::size(kWild))]; break;
        }
        if (firstClip > 0) {
            Clip& clip = result.cut.clips[firstClip];
            const Clip& previous = result.cut.clips[firstClip - 1];
            auto frames = static_cast<std::int64_t>(std::llround(defaultTransitionSeconds(choice) * fps));
            frames = std::min(frames, std::min(previous.durationFrames, clip.durationFrames));
            if (frames >= 4) clip.transition = {choice, frames};
        }
    }

    // --- sound: impacts on the title and the reveal, an effect on each move's
    //     transition, a riser into the end card ---------------------------------------------
    int effectNumber = 0;
    const auto addSound = [&](SfxKind kind, std::int64_t atFrame, double gainDb) {
        result.cut.soundEffects.push_back({"fx" + std::to_string(++effectNumber), kind, atFrame, gainDb, false});
    };
    addSound(SfxKind::Impact, titleCard.timelineFrame, -2.0);
    addSound(SfxKind::Impact, characterCard.timelineFrame, -3.0);
    for (const Clip& clip : result.cut.clips) {
        switch (clip.transition.type) {
            case TransitionType::WhipLeft:
            case TransitionType::WhipRight:
            case TransitionType::ZoomPunch:
            case TransitionType::SlashWipe: addSound(SfxKind::Whoosh, clip.timelineFrame, -4.0); break;
            case TransitionType::RgbSplit: addSound(SfxKind::Whoosh, clip.timelineFrame, -8.0); break;
            case TransitionType::Flash:
            case TransitionType::Glitch:
            case TransitionType::Shake: addSound(SfxKind::Impact, clip.timelineFrame, -6.0); break;
            case TransitionType::HitStop: addSound(SfxKind::Impact, clip.timelineFrame, -3.0); break;
            default: break;
        }
    }
    result.cut.endCard.durationFrames = std::max<std::int64_t>(1, std::llround(options.endCardSeconds * fps));
    const std::int64_t bodyEnd = result.cut.bodyFrames();
    if (bodyEnd >= static_cast<std::int64_t>(3 * fps)) addSound(SfxKind::Riser, bodyEnd, -8.0);
    addSound(SfxKind::Impact, bodyEnd, -2.0);

    const double seconds = static_cast<double>(result.cut.totalFrames()) / fps;
    if (options.musicLength > Time{} && (options.musicLength - result.musicIn).seconds() < seconds) {
        result.notes.push_back("The video (" + clockText(seconds) + ") is longer than the music after its first bar line (" +
                               clockText((options.musicLength - result.musicIn).seconds()) +
                               "). Add more music, or shorten the moves.");
    }
    return result;
}

std::string youtubeChapters(const std::vector<Chapter>& chapters, Rate rate) {
    std::vector<const Chapter*> kept;
    for (const Chapter& chapter : chapters) {
        if (kept.empty() || static_cast<double>(chapter.frame - kept.back()->frame) / rate.perSecond() >= 10.0) kept.push_back(&chapter);
    }
    if (kept.size() < 3 || kept.front()->frame != 0) return {};
    std::string text;
    for (const Chapter* chapter : kept) {
        text += clockText(static_cast<double>(chapter->frame) / rate.perSecond()) + " " + chapter->title + "\n";
    }
    return text;
}

}  // namespace tbr::editor
