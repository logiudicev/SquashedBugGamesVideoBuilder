#include "editor/AutoEditor.hpp"

#include "core/Random.hpp"
#include "core/SpeedRamp.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace tbr::editor {
namespace {

using analysis::BeatGrid;
using analysis::FootageAnalysis;
using analysis::Moment;

/// A shot waiting for footage: timeline frames [start, end).
struct Slot {
    std::int64_t start = 0, end = 0;
    double progress = 0;  ///< Position in the body, 0 to 1.
    double energy = 0.5;  ///< Music energy over the slot, 0 to 1.
    int locked = -1;      ///< Index into the kept cut's clips, or -1.
};

struct Candidate {
    std::size_t source = 0;
    Time peak{};
    double score = 0;
    bool used = false;
};

struct UsedRange {
    std::size_t source;
    Time start, end;
};

/// How many beats a shot should last at this point of the edit.
/// `progress` runs 0 to 1 through the body; `energy` is the music's;
/// `beatSeconds` is the length of one beat of the grid.
///
/// Profiles are written in seconds, because that is what a viewer feels,
/// and then rounded to 1, 2, 4 or 8 beats so that cuts stay musical.
int beatsPerShot(PacingProfile profile, double progress, double energy, double beatSeconds) {
    double seconds;
    switch (profile) {
        case PacingProfile::Teaser:
            // A quick hook, steady cuts, then faster to the logo.
            seconds = progress < 0.12 ? 1.0 : (progress < 0.7 ? 0.9 : 0.45);
            break;
        case PacingProfile::Loop:
            seconds = 0.9;
            break;
        case PacingProfile::Trailer:
        default:
            // Act one breathes, act two builds, act three drives, then the montage.
            seconds = progress < 0.25 ? 3.2 : progress < 0.5 ? 1.7 : progress < 0.8 ? 0.85 : 0.42;
            break;
    }
    // Loud passages run a little faster and quiet ones slower. The effect is
    // mild on purpose: heavily compressed music is loud everywhere, and must
    // not turn the whole edit into a montage.
    seconds *= 1.35 - 0.6 * std::clamp(energy, 0.0, 1.0);
    const double beats = seconds / std::max(beatSeconds, 0.05);
    const int power = static_cast<int>(std::lround(std::log2(std::max(beats, 0.01))));
    return 1 << std::clamp(power, 0, 3);
}

/// How exciting the footage for a shot should be, 0 to 1 (a rank within the
/// available footage). Even the calm opening draws from the better half:
/// in a short trailer a dull shot is simply a dull shot.
double wantedIntensity(PacingProfile profile, double progress, double energy) {
    double curve;
    switch (profile) {
        case PacingProfile::Teaser: curve = progress < 0.12 ? 0.95 : 0.65 + 0.35 * progress; break;
        case PacingProfile::Loop: curve = 0.85; break;
        case PacingProfile::Trailer:
        default: curve = 0.55 + 0.45 * progress * progress; break;
    }
    return std::clamp(0.75 * curve + 0.25 * energy, 0.0, 1.0);
}

bool overlaps(const std::vector<UsedRange>& used, std::size_t source, Time start, Time end) {
    for (const UsedRange& range : used) {
        if (range.source == source && start < range.end && range.start < end) return true;
    }
    return false;
}

/// Finds an in-point for a shot that uses `length` of footage and shows
/// `peak`, lies wholly in usable footage and overlaps nothing already used.
/// `lead` is how far into the shot the peak should fall (a third of the way
/// for an ordinary shot, so the action lands just after the cut; the slow
/// section for a speed ramp). If that does not fit, nearby positions are tried.
bool placeAround(const FootageAnalysis& footage, const std::vector<UsedRange>& used, std::size_t source, Time peak,
                 Time length, Time lead, Time& in) {
    const Time step = footage.windowLength;
    const Time ideal = peak - lead;
    for (int attempt = 0; attempt < 13; ++attempt) {
        // 0, +1, -1, +2, -2, ... quarter seconds from the ideal position.
        const std::int64_t offset = attempt == 0 ? 0 : (attempt % 2 == 1 ? (attempt + 1) / 2 : -(attempt / 2));
        Time candidate = ideal + step * offset;
        if (candidate < Time{}) candidate = Time{};
        if (candidate + length > footage.duration()) candidate = footage.duration() - length;
        if (candidate < Time{}) return false;
        // The peak must still be inside the shot.
        if (peak < candidate || peak >= candidate + length) continue;
        if (!footage.usableOver(candidate, length)) continue;
        if (overlaps(used, source, candidate, candidate + length)) continue;
        in = candidate;
        return true;
    }
    return false;
}

/// The footage a clip of `frames` consumes, as a time, given its ramp.
Time sourceSpan(Rate rate, std::int64_t frames, const SpeedRamp& ramp, std::int64_t upTo) {
    Clip probe;
    probe.durationFrames = frames;
    probe.ramp = ramp;
    return Time{static_cast<Ticks>(std::llround(clipSourceFrames(probe, upTo) * static_cast<double>(rate.period().ticks())))};
}

}  // namespace

const char* profileName(PacingProfile profile) {
    switch (profile) {
        case PacingProfile::Teaser: return "Teaser";
        case PacingProfile::Trailer: return "Trailer";
        case PacingProfile::Loop: return "Loop";
    }
    return "?";
}

double profileSeconds(PacingProfile profile) {
    switch (profile) {
        case PacingProfile::Teaser: return 20.0;
        case PacingProfile::Trailer: return 60.0;
        case PacingProfile::Loop: return 12.0;
    }
    return 30.0;
}

AutoEditResult autoEdit(const std::vector<AutoEditSource>& sources, const AutoEditOptions& options) {
    AutoEditResult result;
    const Rate rate = options.frameRate;
    if (!rate.exact()) {
        result.error = "the project frame rate is not supported";
        return result;
    }
    Random random(options.seed);

    // --- the music's beats, or a steady stand-in --------------------------------
    const double wanted = options.bodySeconds > 0.0 ? options.bodySeconds : profileSeconds(options.profile);
    BeatGrid grid = options.beats;
    if (grid.beats.size() < 8) {
        grid = analysis::regularGrid(120.0, Time{}, Time::fromSecondsRounded(wanted + 16.0));
    }
    // Slow music is cut in half-beats: at 90 BPM a whole beat is two thirds
    // of a second, too long for a montage. Doubling the grid keeps every
    // original beat and bar line and adds the points between them. (It also
    // makes the edit indifferent to whether a track is "90" or "180".)
    if (grid.bpm > 0.0 && grid.bpm < 110.0 && grid.beats.size() >= 2) {
        BeatGrid doubled;
        doubled.bpm = grid.bpm * 2.0;
        doubled.confidence = grid.confidence;
        doubled.firstDownbeat = grid.firstDownbeat * 2;
        for (std::size_t i = 0; i < grid.beats.size(); ++i) {
            doubled.beats.push_back(grid.beats[i]);
            if (grid.energy.size() == grid.beats.size()) doubled.energy.push_back(grid.energy[i]);
            if (i + 1 < grid.beats.size()) {
                doubled.beats.push_back(Time{(grid.beats[i].ticks() + grid.beats[i + 1].ticks()) / 2});
                if (grid.energy.size() == grid.beats.size()) doubled.energy.push_back((grid.energy[i] + grid.energy[i + 1]) / 2);
            }
        }
        grid = std::move(doubled);
    }
    // Bars of the (possibly doubled) grid are four of its beats, which keeps
    // long shots and effects on the music's strong points either way.
    auto first = static_cast<std::size_t>(std::clamp(grid.firstDownbeat, 0, 7) % 4);
    if (first + 5 > grid.beats.size()) {
        result.error = "the music is too short to edit to";
        return result;
    }
    // Skip a quiet introduction: start at the first bar where the music is
    // at least half as energetic as it gets, as long as enough music follows.
    if (grid.energy.size() == grid.beats.size()) {
        const double introBeatSeconds = grid.bpm > 0 ? 60.0 / grid.bpm : 0.5;
        const auto needed = static_cast<std::size_t>(wanted / introBeatSeconds) + 8;
        for (std::size_t beat = first; beat + needed < grid.beats.size(); beat += 4) {
            double energy = 0;
            for (std::size_t i = beat; i < beat + 4; ++i) energy += grid.energy[i];
            if (energy / 4.0 >= 0.5) {
                first = beat;
                break;
            }
        }
    }
    result.musicIn = grid.beats[first];
    const auto beatFrame = [&](std::size_t beat) { return rate.indexAt(rate.snapNearest(grid.beats[beat] - result.musicIn)); };
    std::size_t last = first + 4;
    for (std::size_t beat = first + 4; beat < grid.beats.size(); beat += 4) {
        last = beat;
        if ((grid.beats[beat] - result.musicIn).seconds() >= wanted - 1e-6) break;
    }
    // One bar earlier may be closer to the wanted length.
    if (last >= first + 8 && std::fabs((grid.beats[last - 4] - result.musicIn).seconds() - wanted) <
                                 std::fabs((grid.beats[last] - result.musicIn).seconds() - wanted)) {
        last -= 4;
    }
    const std::int64_t bodyFrames = beatFrame(last);
    if (bodyFrames <= 0) {
        result.error = "the music is too short to edit to";
        return result;
    }
    const auto energyAt = [&](std::size_t from, std::size_t to) {
        if (grid.energy.size() != grid.beats.size()) return 0.5;
        double sum = 0;
        for (std::size_t i = from; i < to; ++i) sum += grid.energy[i];
        return to > from ? sum / static_cast<double>(to - from) : 0.5;
    };

    // --- where the cuts go ---------------------------------------------------------
    const double beatSeconds = (grid.beats[last] - grid.beats[first]).seconds() / static_cast<double>(last - first);
    std::vector<Slot> slots;
    for (std::size_t beat = first; beat < last;) {
        const double progress = static_cast<double>(beatFrame(beat)) / static_cast<double>(bodyFrames);
        int length = beatsPerShot(options.profile, progress, energyAt(beat, std::min(beat + 4, last)), beatSeconds);
        // Long shots start and end on bar lines; never run past the end.
        const std::size_t inBar = (beat - first) % 4;
        if (length >= 4 && inBar != 0) length = static_cast<int>(4 - inBar);
        if (length == 2 && inBar % 2 == 1) length = 1;
        length = static_cast<int>(std::min<std::size_t>(static_cast<std::size_t>(length), last - beat));
        Slot slot;
        slot.start = beatFrame(beat);
        slot.end = beatFrame(beat + static_cast<std::size_t>(length));
        slot.progress = progress;
        slot.energy = energyAt(beat, beat + static_cast<std::size_t>(length));
        if (slot.end > slot.start) slots.push_back(slot);
        beat += static_cast<std::size_t>(length);
    }

    // --- locked clips keep their place; the slots around them make room ---------------
    const Cut* kept = options.keepLockedFrom;
    if (kept) {
        result.cut.id = kept->id;
        result.cut.name = kept->name;
        result.cut.endCard = kept->endCard;
        for (std::size_t k = 0; k < kept->clips.size(); ++k) {
            const Clip& clip = kept->clips[k];
            if (!clip.locked || clip.timelineFrame >= bodyFrames) continue;
            const std::int64_t lockStart = clip.timelineFrame, lockEnd = std::min(clip.endFrame(), bodyFrames);
            std::vector<Slot> remaining;
            for (Slot slot : slots) {
                if (slot.end <= lockStart || slot.start >= lockEnd || slot.locked >= 0) {
                    remaining.push_back(slot);
                    continue;
                }
                // Keep the parts of this slot that stick out on either side.
                if (slot.start < lockStart) {
                    Slot before = slot;
                    before.end = lockStart;
                    remaining.push_back(before);
                }
                if (slot.end > lockEnd) {
                    Slot after = slot;
                    after.start = lockEnd;
                    remaining.push_back(after);
                }
            }
            Slot locked;
            locked.start = lockStart;
            locked.end = lockEnd;
            locked.locked = static_cast<int>(k);
            remaining.push_back(locked);
            std::sort(remaining.begin(), remaining.end(), [](const Slot& a, const Slot& b) { return a.start < b.start; });
            slots = std::move(remaining);
        }
        // A sliver left beside a locked clip is too short to read: give it to a neighbor.
        const std::int64_t shortest = std::max<std::int64_t>(1, rate.indexAt(Time::fromSecondsRounded(0.2)));
        for (std::size_t i = 0; i < slots.size();) {
            Slot& slot = slots[i];
            if (slot.locked >= 0 || slot.end - slot.start >= shortest) {
                ++i;
                continue;
            }
            if (i > 0 && slots[i - 1].locked < 0) {
                slots[i - 1].end = slot.end;
            } else if (i + 1 < slots.size() && slots[i + 1].locked < 0) {
                slots[i + 1].start = slot.start;
            } else {
                ++i;  // locked on both sides: keep the sliver rather than leave a hole
                continue;
            }
            slots.erase(slots.begin() + static_cast<std::ptrdiff_t>(i));
        }
    } else {
        result.cut.id = "main";
        result.cut.name = std::string(profileName(options.profile));
    }

    // --- the footage to choose from --------------------------------------------------
    std::vector<Candidate> candidates;
    std::vector<UsedRange> used;
    bool anyUsable = false;
    for (std::size_t s = 0; s < sources.size(); ++s) {
        if (!sources[s].analysis) continue;
        for (const analysis::FootageWindow& window : sources[s].analysis->windows) anyUsable = anyUsable || window.usable;
        for (const Moment& moment : analysis::findMoments(*sources[s].analysis, Time::fromSecondsRounded(1.0))) {
            candidates.push_back({s, moment.peak, moment.score, false});
        }
    }
    if (!anyUsable || candidates.empty()) {
        result.error = sources.empty() ? "add some footage first"
                                       : "no usable footage was found: everything looks like a still screen or is black";
        return result;
    }
    if (kept) {
        // Footage already shown by locked clips is off limits.
        for (const Clip& clip : kept->clips) {
            if (!clip.locked) continue;
            for (std::size_t s = 0; s < sources.size(); ++s) {
                if (sources[s].id != clip.source) continue;
                const Time length = Time{static_cast<Ticks>(std::llround(clipSourceFrames(clip, clip.durationFrames) * static_cast<double>(rate.period().ticks())))};
                used.push_back({s, clip.sourceIn, clip.sourceIn + length});
            }
        }
    }
    // Rank the candidates within this set of footage, so "the best we have"
    // scores 1 whatever the absolute numbers are.
    {
        std::vector<double> scores;
        for (const Candidate& c : candidates) scores.push_back(c.score);
        std::sort(scores.begin(), scores.end());
        for (Candidate& c : candidates) {
            const auto rank = std::lower_bound(scores.begin(), scores.end(), c.score) - scores.begin();
            c.score = scores.size() > 1 ? static_cast<double>(rank) / static_cast<double>(scores.size() - 1) : 1.0;
        }
    }

    // --- fill the slots -----------------------------------------------------------------
    // The most demanding shots choose first, so the best moments land on the
    // music's peaks instead of being spent early.
    std::vector<std::size_t> order;
    std::vector<double> want(slots.size(), 0.0);
    for (std::size_t i = 0; i < slots.size(); ++i) {
        want[i] = wantedIntensity(options.profile, slots[i].progress, slots[i].energy);
        if (slots[i].locked < 0) order.push_back(i);
    }
    std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return want[a] > want[b]; });

    // Speed ramps: a few of the longer, more intense shots run fast into
    // their moment, slow through it and recover. Far enough apart to stay special.
    std::vector<SpeedRamp> ramps(slots.size());
    {
        const auto minimum = static_cast<std::int64_t>(rate.perSecond() * 1.2), apart = static_cast<std::int64_t>(rate.perSecond() * 8.0);
        std::int64_t lastRamp = -apart;
        for (std::size_t i = 0; i < slots.size(); ++i) {
            const std::int64_t frames = slots[i].end - slots[i].start;
            // The opening shot is covered by the studio card when there is one.
            const bool underCard = options.studioCard && options.profile == PacingProfile::Trailer && slots[i].start == 0;
            if (slots[i].locked >= 0 || underCard || frames < minimum || want[i] < 0.6 || slots[i].start - lastRamp < apart) continue;
            ramps[i] = defaultRamp(frames);
            lastRamp = slots[i].start;
        }
    }

    std::vector<Clip> filled(slots.size());
    std::vector<int> slotSource(slots.size(), -1);
    bool reusedFootage = false;
    int unfilled = 0;
    for (const std::size_t index : order) {
        const Slot& slot = slots[index];
        const std::int64_t frames = slot.end - slot.start;
        const SpeedRamp& ramp = ramps[index];
        // How much footage the shot consumes, and where in it the peak belongs.
        const Time length = sourceSpan(rate, frames, ramp, frames);
        const Time lead = ramp.enabled ? sourceSpan(rate, frames, ramp, ramp.slowAtFrame) : Time{length.ticks() / 3};
        double bestCost = 1e9;
        std::size_t best = candidates.size();
        Time bestIn{};
        for (int pass = 0; pass < 2 && best == candidates.size(); ++pass) {
            // Second pass: every moment has been used once; allow a second
            // shot from near a used moment, still without repeating frames.
            for (std::size_t c = 0; c < candidates.size(); ++c) {
                Candidate& candidate = candidates[c];
                if (candidate.used && pass == 0) continue;
                const FootageAnalysis& footage = *sources[candidate.source].analysis;
                Time in;
                if (!placeAround(footage, used, candidate.source, candidate.peak, length, lead, in)) continue;
                double cost = std::fabs(candidate.score - want[index]);
                // Avoid the same capture twice in a row: neighbors on the timeline.
                if (index > 0 && slotSource[index - 1] == static_cast<int>(candidate.source)) cost += 0.2;
                if (index + 1 < slots.size() && slotSource[index + 1] == static_cast<int>(candidate.source)) cost += 0.2;
                cost += random.range(0.0, 0.12);  // the seed's say in the matter
                if (cost < bestCost) {
                    bestCost = cost;
                    best = c;
                    bestIn = in;
                }
            }
            if (best == candidates.size() && pass == 0) reusedFootage = true;
        }
        if (best == candidates.size()) {
            ++unfilled;
            continue;
        }
        Candidate& chosen = candidates[best];
        chosen.used = true;
        used.push_back({chosen.source, bestIn, bestIn + length});
        slotSource[index] = static_cast<int>(chosen.source);

        Clip& clip = filled[index];
        clip.source = sources[chosen.source].id;
        clip.sourceIn = bestIn;
        clip.durationFrames = slot.end - slot.start;
        clip.ramp = ramp;
        // The clip's own sound cannot follow a change of speed; the music carries it.
        if (ramp.enabled) clip.gameAudioMuted = true;
        // Aim every non-landscape crop at the action, away from the very edge.
        // Each shape keeps a different share of the width, so each is aimed
        // on its own: the crop that holds the most of the action. (Captures
        // are taken to be 16:9; for other shapes the aim is still sensible.)
        for (const auto& [shape, aspect] : {std::pair{"9:16", 9.0 / 16.0}, std::pair{"1:1", 1.0}, std::pair{"4:5", 4.0 / 5.0}}) {
            // A tall frame cut from a wide picture leaves the characters small,
            // with empty scenery above them: push in a little, at the height
            // where the action is. Wider shapes keep the whole height.
            const double zoom = aspect < 0.7 ? 1.25 : 1.0;
            const double cropWidth = aspect / (16.0 / 9.0) / zoom;
            Framing framing;
            framing.mode = FramingMode::Fill;
            framing.zoom = zoom;
            framing.centerX = std::clamp(sources[chosen.source].analysis->heroCropCenterOver(bestIn, length, cropWidth), cropWidth / 2.0, 1.0 - cropWidth / 2.0);
            framing.centerY = zoom > 1.0 ? std::clamp(sources[chosen.source].analysis->actionHeight(), 0.5 / zoom, 1.0 - 0.5 / zoom) : 0.5;
            // Follow the hero through the shot where the capture has one to follow.
            const analysis::FootageAnalysis& footage = *sources[chosen.source].analysis;
            const std::int64_t shotFrames = slot.end - slot.start;
            double sum = 0;
            for (std::int64_t f = 0;; f += Framing::kFollowStep) {
                const std::int64_t at = std::min(f, shotFrames);
                const std::optional<double> hero = footage.heroAt(bestIn + sourceSpan(rate, shotFrames, ramp, at));
                if (!hero) {
                    framing.follow.clear();
                    break;
                }
                framing.follow.push_back(std::clamp(*hero, cropWidth / 2.0, 1.0 - cropWidth / 2.0));
                sum += framing.follow.back();
                if (f >= shotFrames) break;
            }
            // The fixed position, used if following is turned off, is the middle of the path.
            if (!framing.follow.empty()) framing.centerX = sum / static_cast<double>(framing.follow.size());
            clip.framing[shape] = framing;
        }
    }

    // --- assemble: clips end to end; an unfilled slot is absorbed by its neighbor --------
    int number = 0;
    for (std::size_t i = 0; i < slots.size(); ++i) {
        const Slot& slot = slots[i];
        if (slot.locked >= 0) {
            Clip clip = kept->clips[static_cast<std::size_t>(slot.locked)];
            clip.durationFrames = slot.end - slot.start;
            result.cut.clips.push_back(std::move(clip));
            continue;
        }
        if (filled[i].source.empty()) {
            // No footage fitted: let the previous unlocked shot run on, if it can.
            if (!result.cut.clips.empty() && !result.cut.clips.back().locked) {
                result.cut.clips.back().durationFrames += slot.end - slot.start;
            }
            continue;
        }
        result.cut.clips.push_back(std::move(filled[i]));
    }
    std::int64_t frame = 0;
    for (Clip& clip : result.cut.clips) {
        if (!clip.locked || clip.id.empty()) {
            do {
                clip.id = "auto" + std::to_string(++number);
            } while (kept && std::any_of(kept->clips.begin(), kept->clips.end(), [&](const Clip& k) { return k.locked && k.id == clip.id; }));
        }
        clip.timelineFrame = frame;
        frame += clip.durationFrames;
    }
    if (result.cut.clips.empty()) {
        result.error = "there is not enough usable footage for even one shot";
        return result;
    }
    if (unfilled > 0) {
        result.notes.push_back("There was not enough usable footage for " + std::to_string(unfilled) +
                               " of the shots, so the edit is shorter or some shots run longer. Add more footage.");
    } else if (reusedFootage) {
        result.notes.push_back("Some captures are used more than once (never the same frames). More footage gives more variety.");
    }

    // --- transitions: hard cuts by default; an effect where the pace changes -------------
    // A cut where the shots become shorter or longer marks a new section of
    // the edit. Those few cuts, when they fall on a bar line, get an effect.
    {
        std::vector<std::int64_t> barFrames;
        for (std::size_t beat = first; beat <= last; beat += 4) barFrames.push_back(beatFrame(beat));
        const auto onBar = [&](std::int64_t f) { return std::binary_search(barFrames.begin(), barFrames.end(), f); };
        const double fps = rate.perSecond();
        const auto spacing = static_cast<std::int64_t>(fps * 6.0);  // at least six seconds apart
        std::int64_t lastEffect = -spacing;
        std::vector<Clip>& clips = result.cut.clips;
        constexpr TransitionType kChoices[] = {TransitionType::WhipLeft, TransitionType::WhipRight, TransitionType::ZoomPunch,
                                               TransitionType::Flash, TransitionType::Glitch};
        for (std::size_t i = 1; i < clips.size(); ++i) {
            Clip& clip = clips[i];
            const Clip& previous = clips[i - 1];
            // Every candidate consumes a random number, chosen or not, so that
            // locking one clip does not reshuffle the effects elsewhere.
            const TransitionType choice = kChoices[random.below(std::size(kChoices))];
            if (clip.locked) continue;  // a locked clip keeps the transition it has
            clip.transition = {};
            const bool paceChange = clip.durationFrames != previous.durationFrames;
            if (!paceChange || !onBar(clip.timelineFrame) || clip.timelineFrame - lastEffect < spacing) continue;
            auto frames = static_cast<std::int64_t>(std::llround(defaultTransitionSeconds(choice) * fps));
            // The effect plays half on each side of the cut and must fit in both shots.
            frames = std::min(frames, std::min(previous.durationFrames, clip.durationFrames));
            if (frames < 4) continue;
            clip.transition = {choice, frames};
            lastEffect = clip.timelineFrame;
        }
    }

    // --- sound effects: a whoosh on each moving transition, an impact on each flash and on
    //     the end card, a riser into the final montage and into the end card ---------------
    {
        if (kept) {
            for (const SoundEffect& effect : kept->soundEffects) {
                if (effect.locked) result.cut.soundEffects.push_back(effect);
            }
        }
        int effectNumber = 0;
        const auto add = [&](SfxKind kind, std::int64_t atFrame, double gainDb) {
            // Leave alone any moment that already has a locked effect of this kind.
            for (const SoundEffect& existing : result.cut.soundEffects) {
                if (existing.kind == kind && existing.timelineFrame == atFrame) return;
            }
            SoundEffect effect;
            do {
                effect.id = "fx" + std::to_string(++effectNumber);
            } while (std::any_of(result.cut.soundEffects.begin(), result.cut.soundEffects.end(),
                                 [&](const SoundEffect& e) { return e.id == effect.id; }));
            effect.kind = kind;
            effect.timelineFrame = atFrame;
            effect.gainDb = gainDb;
            result.cut.soundEffects.push_back(std::move(effect));
        };
        const std::int64_t bodyEnd = result.cut.bodyFrames();
        const auto riserRoom = static_cast<std::int64_t>(rate.perSecond() * 3.0);
        std::int64_t lastRiser = -riserRoom;
        std::int64_t previousDuration = 0;
        bool montageMarked = false;
        for (const Clip& clip : result.cut.clips) {
            switch (clip.transition.type) {
                case TransitionType::WhipLeft:
                case TransitionType::WhipRight:
                case TransitionType::WhipUp:
                case TransitionType::WhipDown:
                case TransitionType::ZoomPunch: add(SfxKind::Whoosh, clip.timelineFrame, -4.0); break;
                case TransitionType::Flash:
                case TransitionType::Glitch: add(SfxKind::Impact, clip.timelineFrame, -6.0); break;
                default: break;
            }
            // The first one-beat shot after longer ones starts the montage.
            const std::int64_t beatFrames = beatFrame(first + 1) - beatFrame(first);
            if (!montageMarked && previousDuration > clip.durationFrames && clip.durationFrames <= beatFrames + 1 &&
                clip.timelineFrame >= riserRoom && clip.timelineFrame > bodyEnd / 2) {
                add(SfxKind::Riser, clip.timelineFrame, -8.0);
                lastRiser = clip.timelineFrame;
                montageMarked = true;
            }
            previousDuration = clip.durationFrames;
        }
        if (result.cut.endCard.enabled) {
            if (bodyEnd - lastRiser >= riserRoom && bodyEnd >= riserRoom) add(SfxKind::Riser, bodyEnd, -8.0);
            add(SfxKind::Impact, bodyEnd, -2.0);  // the title lands
        }
    }

    // --- callouts: one per section, starting on a bar line, clear of the ends ------------
    if (kept) {
        for (const Overlay& overlay : kept->overlays) {
            if (overlay.locked) result.cut.overlays.push_back(overlay);
        }
    }
    // The studio card covers the first shot and ends on its cut, a bar line.
    double calloutsNotBefore = options.calloutsNotBeforeSeconds;
    const bool cardKept = std::any_of(result.cut.overlays.begin(), result.cut.overlays.end(),
                                      [](const Overlay& o) { return o.kind == OverlayKind::StudioCard; });
    if (options.studioCard && options.profile == PacingProfile::Trailer && !cardKept && result.cut.clips.size() > 2) {
        Overlay card;
        card.id = "studio_card";
        card.kind = OverlayKind::StudioCard;
        card.timelineFrame = 0;
        // About two seconds: the first shot if it is that short, else part of it,
        // ending on a beat so the cut to the footage is on the music.
        std::size_t endBeat = first;
        while (endBeat < last && (grid.beats[endBeat] - result.musicIn).seconds() < 1.9) ++endBeat;
        card.durationFrames = std::clamp<std::int64_t>(beatFrame(endBeat), 1, result.cut.clips.front().durationFrames);
        calloutsNotBefore += static_cast<double>(card.durationFrames) / rate.perSecond();
        result.cut.overlays.push_back(std::move(card));
    }
    const std::int64_t body = result.cut.bodyFrames();
    const std::size_t bars = (last - first) / 4;
    const std::size_t calloutCount = std::min<std::size_t>(options.callouts.size(), options.profile == PacingProfile::Loop ? 1 : bars / 4);
    for (std::size_t i = 0; i < calloutCount; ++i) {
        // Spread across the middle of the edit.
        std::size_t bar = 1 + (i * (bars > 3 ? bars - 3 : 1)) / std::max<std::size_t>(calloutCount, 1);
        // Leave the opening seconds clear when the music credit is shown there.
        while (bar + 1 < bars && (grid.beats[first + bar * 4] - result.musicIn).seconds() < calloutsNotBefore) ++bar;
        const std::size_t beat = first + std::min(bar, bars - 1) * 4;
        Overlay overlay;
        overlay.id = "callout" + std::to_string(i + 1);
        overlay.text = options.callouts[i];
        overlay.style = "callout";
        overlay.anchor = Anchor::Bottom;
        overlay.timelineFrame = beatFrame(beat);
        const std::size_t endBeat = std::min(beat + 6, last);
        overlay.durationFrames = std::max<std::int64_t>(1, beatFrame(endBeat) - overlay.timelineFrame);
        const bool clash = std::any_of(result.cut.overlays.begin(), result.cut.overlays.end(), [&](const Overlay& o) {
            return o.id == overlay.id || (o.kind != OverlayKind::StudioCard && overlay.timelineFrame < o.endFrame() &&
                                          o.timelineFrame < overlay.endFrame());
        });
        if (!clash && overlay.endFrame() <= body) result.cut.overlays.push_back(std::move(overlay));
    }
    return result;
}

}  // namespace tbr::editor
