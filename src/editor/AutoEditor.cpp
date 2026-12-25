#include "editor/AutoEditor.hpp"

#include "core/Random.hpp"
#include "core/SpeedRamp.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iterator>
#include <map>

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

struct UsedRange {
    std::size_t source;
    Time start, end;
};

/// How many beats a shot should last at this point of the edit.
/// `progress` runs 0 to 1 through the body; `energy` is the music's, and
/// `busy` how busy its playing is, against the rest of the song (0.5: as usual);
/// `beatSeconds` is the length of one beat of the grid.
///
/// Profiles are written in seconds, because that is what a viewer feels,
/// and then rounded to 1, 2, 4 or 8 beats so that cuts stay musical.
int beatsPerShot(PacingProfile profile, double progress, double energy, double busy, double beatSeconds) {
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
    const double loudness = 1.35 - 0.6 * std::clamp(energy, 0.0, 1.0);
    // The cutting shifts gear with the drums: twice as fast when they race,
    // half as fast in half time. Together never more than that one gear.
    seconds *= std::clamp(loudness * std::exp2(1.0 - 2.0 * std::clamp(busy, 0.0, 1.0)), 0.5, 2.0);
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

/// The footage already taken, found quickly however long the edit is: for
/// each capture, stretches that neither touch nor overlap, by their start.
class TakenFootage {
public:
    explicit TakenFootage(std::size_t sources) : taken_(sources) {}
    void add(const UsedRange& range) {
        if (range.end <= range.start) return;
        std::map<Time, Time>& all = taken_[range.source];
        Time start = range.start, end = range.end;
        auto at = all.upper_bound(end);
        while (at != all.begin()) {
            const auto before = std::prev(at);
            if (before->second < start) break;
            start = std::min(start, before->first);
            end = std::max(end, before->second);
            at = all.erase(before);
        }
        all.emplace(start, end);
    }
    [[nodiscard]] bool overlaps(std::size_t source, Time start, Time end) const {
        const auto after = taken_[source].lower_bound(end);
        return after != taken_[source].begin() && std::prev(after)->second > start;
    }
    /// Where the last stretch that ends by `at` ends; zero if there is none.
    [[nodiscard]] Time lastEnd(std::size_t source, Time at) const {
        for (auto next = taken_[source].upper_bound(at); next != taken_[source].begin();) {
            --next;
            if (next->second <= at) return next->second;
        }
        return Time{};
    }
    /// Where the first stretch from `at` on starts; `otherwise` if there is none.
    [[nodiscard]] Time nextStart(std::size_t source, Time at, Time otherwise) const {
        const auto next = taken_[source].lower_bound(at);
        return next == taken_[source].end() ? otherwise : std::min(next->first, otherwise);
    }

private:
    std::vector<std::map<Time, Time>> taken_;
};

/// What the action in this footage looks like: the level only its busiest
/// tenth exceeds. Below zero when nothing is usable.
double topLevel(const std::vector<AutoEditSource>& sources) {
    std::vector<float> levels;
    for (const AutoEditSource& source : sources) {
        if (!source.analysis) continue;
        for (const analysis::FootageWindow& window : source.analysis->windows) {
            if (window.usable) levels.push_back(window.intensity);
        }
    }
    if (levels.empty()) return -1.0;
    const auto tenth = levels.begin() + static_cast<std::ptrdiff_t>((levels.size() - 1) * 9 / 10);
    std::nth_element(levels.begin(), tenth, levels.end());
    return *tenth;
}

/// A fight, and not running about: at least this much of the footage's top level.
constexpr double kFightLevel = 0.68;

/// The footage a clip of `frames` consumes, as a time, given its ramp.
Time sourceSpan(Rate rate, std::int64_t frames, const SpeedRamp& ramp, std::int64_t upTo) {
    Clip probe;
    probe.durationFrames = frames;
    probe.ramp = ramp;
    return Time{static_cast<Ticks>(std::llround(clipSourceFrames(probe, upTo) * static_cast<double>(rate.period().ticks())))};
}

/// The footage a clip has consumed by timeline frame `upTo` of it, as a time.
Time clipSourceTime(Rate rate, const Clip& clip, std::int64_t upTo) {
    return Time{static_cast<Ticks>(std::llround(clipSourceFrames(clip, upTo) * static_cast<double>(rate.period().ticks())))};
}

}  // namespace

void aimCrops(Clip& aimed, const analysis::FootageAnalysis& footage, Rate rate) {
    // The path is laid out along the shot as it plays without a freeze on a
    // hit: the renderer holds the crop with the picture (pictureFrame).
    Clip clip = aimed;
    clip.impact = {};
    // How high in the picture the shot's action is. These crops keep the whole
    // height, so it shows only when the camera (or the user) closes in.
    double actionX = 0.5, actionY = 0.5;
    footage.centerOver(clip.sourceIn, clipSourceTime(rate, clip, clip.durationFrames), actionX, actionY);
    actionY = std::round(std::clamp(actionY, 0.40, 0.68) * 1000.0) / 1000.0;
    // Aim every non-landscape crop at the action, away from the very edge.
    // Each shape keeps a different share of the width, so each is aimed
    // on its own: the crop that holds the most of the action. (Captures
    // are taken to be 16:9; for other shapes the aim is still sensible.)
    for (const auto& [shape, aspect] : {std::pair{"9:16", 9.0 / 16.0}, std::pair{"1:1", 1.0}, std::pair{"4:5", 4.0 / 5.0}}) {
        // Filling a phone-shaped frame from a wide capture means enlarging
        // a narrow strip of it about two times over, which looks soft and
        // grainy. So the tall shape shows a wider piece of the picture at
        // close to its own sharpness, across the full width of the frame,
        // over a blurred copy that fills the rest. Wider shapes are cropped
        // to fill the frame; they need little enlarging.
        const bool tall = aspect < 0.7;
        const double cropWidth = tall ? 1.0 / kTallZoom : aspect / (16.0 / 9.0);
        Framing framing;
        framing.mode = tall ? FramingMode::BlurFit : FramingMode::Fill;
        framing.zoom = tall ? kTallZoom : 1.0;
        framing.centerX = std::clamp(footage.heroCropCenterOver(clip.sourceIn, clipSourceTime(rate, clip, clip.durationFrames), cropWidth), cropWidth / 2.0, 1.0 - cropWidth / 2.0);
        framing.centerY = actionY;
        // Follow the hero through the shot where the capture has one to follow.
        const std::int64_t shotFrames = clip.durationFrames;
        double sum = 0;
        for (std::int64_t f = 0;; f += Framing::kFollowStep) {
            const std::int64_t at = std::min(f, shotFrames);
            const std::optional<double> hero = footage.heroAt(clip.sourceIn + clipSourceTime(rate, clip, at));
            if (!hero) {
                framing.follow.clear();
                break;
            }
            framing.follow.push_back(std::clamp(*hero, cropWidth / 2.0, 1.0 - cropWidth / 2.0));
            sum += framing.follow.back();
            if (f >= shotFrames) break;
        }
        // Steady, like a camera operator: no jitter, never a whip.
        framing.follow = steadyFollow(framing.follow, Framing::kFollowStep / rate.perSecond());
        for (double& x : framing.follow) x = std::clamp(x, cropWidth / 2.0, 1.0 - cropWidth / 2.0);
        // The fixed position, used if following is turned off, is the middle of the path.
        if (!framing.follow.empty()) framing.centerX = sum / static_cast<double>(framing.follow.size());
        aimed.framing[shape] = framing;
    }
}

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

namespace {

/// `packed`: footage is tight, so the longest shots choose first, and it gives up
/// at the first shot without footage, since only a full edit is of use.
AutoEditResult autoEditOnce(const std::vector<AutoEditSource>& sources, const AutoEditOptions& options, int& missing, bool packed = false) {
    missing = 0;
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
    // The music's own bars are four beats of the grid as heard: eight of a doubled one.
    std::size_t barBeats = 4;
    if (grid.bpm > 0.0 && grid.bpm < 110.0 && grid.beats.size() >= 2) {
        barBeats = 8;
        BeatGrid doubled;
        doubled.bpm = grid.bpm * 2.0;
        doubled.confidence = grid.confidence;
        doubled.firstDownbeat = grid.firstDownbeat * 2;
        const bool hasParts = grid.parts.size() == grid.beats.size();
        for (std::size_t i = 0; i < grid.beats.size(); ++i) {
            doubled.beats.push_back(grid.beats[i]);
            if (grid.energy.size() == grid.beats.size()) doubled.energy.push_back(grid.energy[i]);
            if (grid.busy.size() == grid.beats.size()) doubled.busy.push_back(grid.busy[i]);
            if (hasParts) doubled.parts.push_back(grid.parts[i]);
            if (i + 1 < grid.beats.size()) {
                doubled.beats.push_back(Time{(grid.beats[i].ticks() + grid.beats[i + 1].ticks()) / 2});
                if (grid.energy.size() == grid.beats.size()) doubled.energy.push_back((grid.energy[i] + grid.energy[i + 1]) / 2);
                if (grid.busy.size() == grid.beats.size()) doubled.busy.push_back(grid.busy[i]);
                if (hasParts) doubled.parts.push_back(grid.parts[i]);
            }
        }
        grid = std::move(doubled);
    }
    // Cuts go on every four beats of the (possibly doubled) grid, which keeps
    // long shots and effects on the music's strong points either way; the
    // music starts and ends on the music's own bar lines, so its downbeats
    // land where the shots change.
    auto first = static_cast<std::size_t>(std::clamp(grid.firstDownbeat, 0, static_cast<int>(barBeats * 2 - 1))) % barBeats;
    if (first + 5 > grid.beats.size()) {
        result.error = "the music is too short to edit to";
        return result;
    }
    const auto energyAt = [&](std::size_t from, std::size_t to) {
        if (grid.energy.size() != grid.beats.size()) return 0.5;
        to = std::min(to, grid.energy.size());
        double sum = 0;
        for (std::size_t i = from; i < to; ++i) sum += grid.energy[i];
        return to > from ? sum / static_cast<double>(to - from) : 0.5;
    };
    // The bar line that ends a passage starting at `start`: the one nearest the wanted length.
    const auto endFor = [&](std::size_t start) {
        std::size_t end = start + barBeats;
        for (std::size_t beat = start + barBeats; beat < grid.beats.size(); beat += barBeats) {
            end = beat;
            if ((grid.beats[beat] - grid.beats[start]).seconds() >= wanted - 1e-6) break;
        }
        // One bar earlier may be closer to the wanted length.
        if (end >= start + 2 * barBeats && std::fabs((grid.beats[end - barBeats] - grid.beats[start]).seconds() - wanted) <
                                               std::fabs((grid.beats[end] - grid.beats[start]).seconds() - wanted)) {
            end -= barBeats;
        }
        return end;
    };
    // The music's drops: where it kicks in after something quieter. The fast
    // montage of a trailer or teaser starts on one, so the passage is chosen
    // to put a drop where the montage belongs. A drop placed by hand is the
    // only one considered. Loops have one pace and no use for a drop.
    const bool followsDrop = options.profile != PacingProfile::Loop;
    const double montageAt = options.profile == PacingProfile::Teaser ? 0.7 : 0.8;  // where beatsPerShot starts the montage
    const double dropIdeal = options.profile == PacingProfile::Teaser ? 0.68 : 0.75;
    const double dropEarliest = options.profile == PacingProfile::Teaser ? 0.5 : 0.6, dropLatest = 0.88;
    const std::size_t barPhase = first;
    std::vector<std::size_t> dropBeats;
    bool dropByHand = false;
    if (followsDrop && options.dropSeconds >= 0.0) {
        // The beat nearest the moment the user chose (of the music's own, not
        // the half-beats between them).
        std::size_t nearest = grid.beats.size();
        double distance = 1e18;
        for (std::size_t beat = 0; beat < grid.beats.size(); beat += barBeats / 4) {
            const double d = std::fabs(grid.beats[beat].seconds() - options.dropSeconds);
            if (d < distance) distance = d, nearest = beat;
        }
        if (nearest < grid.beats.size()) dropBeats.push_back(nearest), dropByHand = true;
    } else if (followsDrop) {
        for (const std::size_t beat : grid.drops()) {
            if (beat > barPhase) dropBeats.push_back(beat);
        }
    }
    // How well a passage from `start` to `end` places a drop, and which: above
    // zero when one falls where the montage can start on it.
    const auto dropIn = [&](std::size_t start, std::size_t end, std::size_t& which) {
        double best = 0.0;
        const double length = (grid.beats[end] - grid.beats[start]).seconds();
        for (const std::size_t drop : dropBeats) {
            if (drop <= start || drop >= end || length <= 0.0) continue;
            const double at = (grid.beats[drop] - grid.beats[start]).seconds() / length;
            double value;
            if (dropByHand) {
                value = 10.0 - std::fabs(at - dropIdeal);  // anywhere, but nearest the ideal place wins
            } else {
                if (at < dropEarliest || at > dropLatest) continue;
                const double lift = std::clamp(energyAt(drop, drop + barBeats) - energyAt(drop - std::min(drop, barBeats), drop), 0.0, 1.0);
                // More than a passage without a drop can score, however loud it is and well it ends.
                value = 4.0 + lift - std::fabs(at - dropIdeal);
            }
            if (value > best) best = value, which = drop;
        }
        return best;
    };
    // Which passage of the music to use. It starts on a bar where the music is
    // at least half as energetic as it gets (no quiet introduction; a passage
    // that builds to a drop may start as low as it likes: the quiet before
    // is what makes the drop), with enough music after it for
    // the end card. A passage with a drop where the montage starts wins; then
    // the passage that is loud throughout and loudest at the end, best of all
    // one that ends just before the music falls away: the end of a section,
    // where an edit can stop.
    std::size_t dropBeat = 0;  // 0: none (a drop is always after the start)
    if (grid.energy.size() == grid.beats.size()) {
        const double introBeatSeconds = grid.bpm > 0 ? 60.0 / grid.bpm : 0.5;
        const auto needed = static_cast<std::size_t>((wanted + options.endCardSeconds) / introBeatSeconds);
        double bestScore = -1.0;
        std::size_t best = first;
        const std::size_t only = first;
        for (std::size_t beat = first; beat + needed < grid.beats.size() && !(options.musicFromStart && beat > only); beat += barBeats) {
            const std::size_t end = endFor(beat);
            std::size_t drop = 0;
            const double onDrop = dropIn(beat, end, drop);
            if (options.musicFromStart) {
                dropBeat = drop;
                break;
            }
            if (dropByHand ? onDrop <= 0.0 && bestScore >= 10.0 : onDrop <= 0.0 && energyAt(beat, beat + barBeats) < 0.5) continue;
            const std::size_t tailBeats = std::max<std::size_t>(4, (end - beat) / 4);
            const double whole = energyAt(beat, end), tail = energyAt(end - std::min(tailBeats, end - beat), end);
            const double after = energyAt(end, end + 8);
            double score = (dropByHand && onDrop > 0.0 ? 0.0 : whole + tail + 1.5 * std::max(0.0, tail - after)) + onDrop;
            // An ending in silence is worth avoiding even for a drop placed by hand.
            if (dropByHand && energyAt(end - std::min(tailBeats, end - beat), std::min(end + static_cast<std::size_t>(options.endCardSeconds / introBeatSeconds), grid.beats.size())) < 0.15) score -= 5.0;
            if (score > bestScore + 1e-9) {  // ties go to the earlier start
                bestScore = score;
                best = beat;
                dropBeat = drop;
            }
        }
        first = best;
    }
    result.musicIn = grid.beats[first];
    const auto beatFrame = [&](std::size_t beat) { return rate.indexAt(rate.snapNearest(grid.beats[beat] - result.musicIn)); };
    std::size_t last = endFor(first);
    if (dropBeat > first && dropBeat < last) {
        // A break need not be whole bars long: after the drop, the bars are counted from it.
        const std::size_t after = (last - dropBeat + barBeats / 2) / barBeats * barBeats;
        if (after > 0 && dropBeat + after < grid.beats.size()) last = dropBeat + after;
    }
    if (dropByHand && dropBeat == 0) {
        result.notes.push_back("The big moment you set is too close to the start or the end of the song to build up to, so it was not used.");
    }
    const std::int64_t bodyFrames = beatFrame(last);
    if (bodyFrames <= 0) {
        result.error = "the music is too short to edit to";
        return result;
    }
    // The shape of a trailer, stretched over many minutes, would be a long
    // crawl and then minutes of flicker. A long video builds up again and
    // again instead, about every minute and a quarter.
    const double bodySeconds = rate.timeOf(bodyFrames).seconds();
    const double builds = bodySeconds > 150.0 ? std::round(bodySeconds / 75.0) : 1.0;
    if (builds > 1.0 && !dropByHand) dropBeat = 0;

    // --- where the cuts go ---------------------------------------------------------
    // How long a beat is around there: songs that follow one another, and
    // songs that change tempo, each have their own.
    const auto beatSecondsAt = [&](std::size_t beat) {
        const std::size_t to = std::min(beat + 4, last), from = to - std::min<std::size_t>(to - first, 4);
        return to > from ? (grid.beats[to] - grid.beats[from]).seconds() / static_cast<double>(to - from) : 0.5;
    };
    // With a drop to follow, the edit's own clock is bent so that its montage
    // starts exactly there: everything before the drop is the build-up,
    // everything after it the montage.
    if (dropBeat <= first || dropBeat >= last) dropBeat = 0;
    const double dropAt = dropBeat ? static_cast<double>(beatFrame(dropBeat)) / static_cast<double>(bodyFrames) : 0.0;
    if (dropBeat) result.dropFrame = beatFrame(dropBeat);
    // A drop set by hand early in the edit gets a burst of four bars, and the
    // edit then goes on as usual: a whole minute of montage cannot be read.
    const bool earlyDrop = dropBeat && dropAt < 0.5;
    const double burstEnd = earlyDrop ? static_cast<double>(beatFrame(std::min(dropBeat + 4 * barBeats, last))) / static_cast<double>(bodyFrames) : 0.0;
    const auto paced = [&](double progress) {
        if (builds > 1.0 && !dropBeat) return progress * builds - std::floor(progress * builds);
        if (!dropBeat || dropAt <= 0.0 || dropAt >= 1.0) return progress;
        if (earlyDrop) return progress >= dropAt && progress < burstEnd ? montageAt : progress;
        return progress < dropAt ? progress / dropAt * montageAt : montageAt + (progress - dropAt) / (1.0 - dropAt) * (1.0 - montageAt);
    };
    std::vector<Slot> slots;
    for (std::size_t beat = first; beat < last;) {
        const double progress = paced(static_cast<double>(beatFrame(beat)) / static_cast<double>(bodyFrames));
        int length = beatsPerShot(options.profile, progress, energyAt(beat, std::min(beat + 4, last)),
                                  grid.busy.size() == grid.beats.size() ? static_cast<double>(grid.busy[beat]) : 0.5, beatSecondsAt(beat));
        // Long shots start and end on bar lines; never run past the end.
        const std::size_t inBar = (dropBeat && beat >= dropBeat ? beat - dropBeat : beat - first) % 4;
        if (length >= 4 && inBar != 0) length = static_cast<int>(4 - inBar);
        if (length == 2 && inBar % 2 == 1) length = 1;
        length = static_cast<int>(std::min<std::size_t>(static_cast<std::size_t>(length), last - beat));
        // Nor past the drop: a cut always falls on it.
        if (dropBeat && beat < dropBeat) length = static_cast<int>(std::min<std::size_t>(static_cast<std::size_t>(length), dropBeat - beat));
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
    // Every stretch of every capture is a possible shot; what counts is how
    // much is happening in it. `topIntensity` is what this footage's action
    // looks like: the level only its busiest tenth exceeds (one bright flash
    // must not set the bar for everything else).
    std::vector<UsedRange> used;
    TakenFootage taken(sources.size());
    double topIntensity = topLevel(sources);
    if (topIntensity < 0.0) {
        result.error = sources.empty() ? "add some footage first"
                                       : "no usable footage was found: everything looks like a still screen or is black";
        return result;
    }
    topIntensity = std::max(topIntensity, 1e-6);
    if (kept) {
        // Footage already shown by locked clips is off limits.
        for (const Clip& clip : kept->clips) {
            if (!clip.locked) continue;
            for (std::size_t s = 0; s < sources.size(); ++s) {
                if (sources[s].id != clip.source) continue;
                const Time length = Time{static_cast<Ticks>(std::llround(clipSourceFrames(clip, clip.durationFrames) * static_cast<double>(rate.period().ticks())))};
                used.push_back({s, clip.sourceIn, clip.sourceIn + length});
                taken.add(used.back());
            }
        }
    }
    // --- hand marks -----------------------------------------------------------------------
    // A shot "shows" a must-use part when it covers at least half of the part,
    // or half of the shot is the part (for parts longer than any shot).
    struct MustPart {
        std::size_t source;
        Time in, out;
        bool shown = false;
    };
    std::vector<MustPart> must;
    for (std::size_t s = 0; s < sources.size(); ++s) {
        for (const SourceMark& mark : sources[s].marks) {
            if (mark.kind == MarkKind::Must && mark.out > mark.in) must.push_back({s, mark.in, mark.out});
        }
    }
    // How much of a part a shot shows: 1 when all of it (or the shot is all part).
    const auto coverage = [](const MustPart& part, Time in, Time out) {
        const Time overlap = std::min(out, part.out) - std::max(in, part.in);
        const Time most = std::min(out - in, part.out - part.in);
        return overlap.ticks() > 0 && most.ticks() > 0 ? std::min(1.0, static_cast<double>(overlap.ticks()) / static_cast<double>(most.ticks())) : 0.0;
    };
    const auto showsPart = [&](const MustPart& part, Time in, Time out) { return coverage(part, in, out) >= 0.5; };
    const auto markShown = [&](std::size_t s, Time in, Time out) {
        for (MustPart& part : must) {
            if (part.source == s && showsPart(part, in, out)) part.shown = true;
        }
    };
    for (const UsedRange& range : used) markShown(range.source, range.start, range.end);
    // About how long the opening cards (content notice, studio card) cover the picture.
    const auto coveredUntil = static_cast<std::int64_t>(
        rate.perSecond() * (options.profile == PacingProfile::Trailer ? std::max(options.noticeSeconds, 0.0) + (options.studioCard ? 1.9 : 0.0) : 0.0));
    // Skipped (still, dark) footage may be used where every skipped window is marked "allow".
    const auto allowedOver = [&](std::size_t s, Time in, Time length) {
        const FootageAnalysis& footage = *sources[s].analysis;
        if (in < Time{} || length <= Time{} || in + length > footage.duration()) return false;
        for (std::size_t w = footage.windowAt(in), lastWindow = footage.windowAt(in + length - Time{1}); w <= lastWindow; ++w) {
            if (footage.windows[w].usable) continue;
            const Time middle = footage.windowLength * static_cast<std::int64_t>(w) + Time{footage.windowLength.ticks() / 2};
            const bool allowed = std::any_of(sources[s].marks.begin(), sources[s].marks.end(), [&](const SourceMark& mark) {
                return mark.kind == MarkKind::Allow && mark.in <= middle && middle < mark.out;
            });
            if (!allowed) return false;
        }
        return true;
    };
    const auto neverUse = [&](std::size_t s, Time in, Time out) {
        return std::any_of(sources[s].marks.begin(), sources[s].marks.end(),
                           [&](const SourceMark& mark) { return mark.kind == MarkKind::Never && mark.in < out && in < mark.out; });
    };
    const bool hookWanted = options.hook && options.profile != PacingProfile::Trailer;
    // A must-use part longer than every shot would only be glimpsed: the longest
    // free shot takes over the beats of its neighbors until all of the part fits.
    {
        std::vector<std::size_t> parts;
        for (std::size_t p = 0; p < must.size(); ++p) {
            if (!must[p].shown) parts.push_back(p);
        }
        std::stable_sort(parts.begin(), parts.end(), [&](std::size_t a, std::size_t b) { return must[a].out - must[a].in > must[b].out - must[b].in; });
        std::vector<bool> grown(slots.size(), false);
        // The hook's shot is its own, and no shot runs across the drop.
        const auto free = [&](std::size_t i) { return slots[i].locked < 0 && slots[i].start >= coveredUntil && !grown[i] && !(hookWanted && i == 0 && slots.size() > 1); };
        const auto atTheDrop = [&](std::size_t i) { return result.dropFrame > 0 && slots[i].start == result.dropFrame; };
        for (const std::size_t p : parts) {
            const auto needed = static_cast<std::int64_t>(std::ceil((must[p].out - must[p].in).seconds() * rate.perSecond()));
            std::size_t longest = slots.size();
            for (std::size_t i = 0; i < slots.size(); ++i) {
                if (free(i) && (longest == slots.size() || slots[i].end - slots[i].start > slots[longest].end - slots[longest].start)) longest = i;
            }
            if (longest == slots.size()) continue;
            if (slots[longest].end - slots[longest].start >= needed) {
                grown[longest] = true;  // long enough already: claimed for this part
                continue;
            }
            const auto merge = [&](std::size_t into, std::size_t from) {
                const auto a = static_cast<double>(slots[into].end - slots[into].start), b = static_cast<double>(slots[from].end - slots[from].start);
                slots[into].energy = (slots[into].energy * a + slots[from].energy * b) / (a + b);
                slots[into].start = std::min(slots[into].start, slots[from].start);
                slots[into].end = std::max(slots[into].end, slots[from].end);
                slots[into].progress = std::min(slots[into].progress, slots[from].progress);
                slots.erase(slots.begin() + static_cast<std::ptrdiff_t>(from));
                grown.erase(grown.begin() + static_cast<std::ptrdiff_t>(from));
            };
            std::size_t at = longest;
            while (slots[at].end - slots[at].start < needed) {
                if (at + 1 < slots.size() && free(at + 1) && !atTheDrop(at + 1)) {
                    merge(at, at + 1);
                } else if (at > 0 && free(at - 1) && !atTheDrop(at)) {
                    merge(at, at - 1);
                    --at;
                } else {
                    break;
                }
            }
            grown[at] = true;
        }
    }

    // --- fill the slots -----------------------------------------------------------------
    // Every shot takes the most action-packed footage still unused. The most
    // demanding shots choose first, so the very best moments land on the
    // music's peaks; calmer stretches are used only when the action runs out.
    std::vector<std::size_t> order;
    std::vector<double> want(slots.size(), 0.0);
    for (std::size_t i = 0; i < slots.size(); ++i) {
        want[i] = wantedIntensity(options.profile, slots[i].progress, slots[i].energy);
        if (slots[i].locked < 0) order.push_back(i);
    }
    std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        if (packed) {
            // To use all there is, the longest shots choose first: chosen last, they
            // would find only scraps, with half of the footage still unseen.
            const std::int64_t longA = slots[a].end - slots[a].start, longB = slots[b].end - slots[b].start;
            if (longA != longB) return longA > longB;
        }
        return want[a] > want[b];
    });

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

    // Each must-use part gets a shot of its own, reserved before any footage is
    // chosen: the strongest shot long enough to show all of it (else the longest
    // there is), so a two-second moment is not reduced to a blink.
    std::vector<int> reserved(slots.size(), -1);  // the must-use part each slot is kept for
    {
        std::vector<std::size_t> parts;
        for (std::size_t p = 0; p < must.size(); ++p) {
            if (!must[p].shown) parts.push_back(p);
        }
        std::stable_sort(parts.begin(), parts.end(), [&](std::size_t a, std::size_t b) { return must[a].out - must[a].in > must[b].out - must[b].in; });
        for (const std::size_t p : parts) {
            const Time needed = must[p].out - must[p].in;
            int best = -1;
            Time bestLength{};
            bool bestFits = false;
            for (std::size_t i = 0; i < slots.size(); ++i) {
                if (slots[i].locked >= 0 || reserved[i] >= 0 || slots[i].start < coveredUntil || (hookWanted && i == 0 && slots.size() > 1)) continue;
                const std::int64_t frames = slots[i].end - slots[i].start;
                const Time length = sourceSpan(rate, frames, ramps[i], frames);
                const bool fits = length >= needed;
                const bool better = best < 0 || (fits && !bestFits) ||
                                    (fits == bestFits && (fits ? want[i] > want[static_cast<std::size_t>(best)] : length > bestLength));
                if (better) {
                    best = static_cast<int>(i);
                    bestLength = length;
                    bestFits = fits;
                }
            }
            if (best >= 0) reserved[static_cast<std::size_t>(best)] = static_cast<int>(p);
        }
    }
    // Shots kept for must-use parts choose first, so nothing else takes the footage around a part.
    std::stable_partition(order.begin(), order.end(), [&](std::size_t i) { return reserved[i] >= 0; });

    // The hook: the first shot of a teaser or loop chooses before every other
    // (bar the must-use parts) and takes the strongest moment there is, or
    // the second or third strongest when another opening is asked for. No
    // slow motion in it: it has to hit at once.
    const bool hooked = options.hook && options.profile != PacingProfile::Trailer && !slots.empty() && slots[0].locked < 0 && reserved[0] < 0;
    if (hooked) {
        ramps[0] = {};
        order.erase(std::remove(order.begin(), order.end(), std::size_t{0}), order.end());
        const auto afterReserved = std::find_if(order.begin(), order.end(), [&](std::size_t i) { return reserved[i] < 0; });
        order.insert(afterReserved, 0);
    }
    struct HookChoice {
        double score, action;
        std::size_t source;
        Time in;
    };

    std::vector<Clip> filled(slots.size());
    std::vector<int> slotSource(slots.size(), -1);
    int unfilled = 0;
    // Footage left free before `at` and from `at` on, up to what is taken or the capture's end.
    const auto gapBefore = [&](std::size_t s, Time at) {
        return at - taken.lastEnd(s, at);
    };
    const auto gapAfter = [&](std::size_t s, Time at) {
        return taken.nextStart(s, at, sources[s].analysis->duration()) - at;
    };
    // Shorter than most of the shots: of no use to them.
    Time scrap = Time::fromSecondsRounded(0.5);
    if (!slots.empty()) {
        std::vector<std::int64_t> lengths;
        for (const Slot& slot : slots) lengths.push_back(slot.end - slot.start);
        std::nth_element(lengths.begin(), lengths.begin() + static_cast<std::ptrdiff_t>(lengths.size() / 2), lengths.end());
        scrap = std::max(scrap, rate.timeOf(lengths[lengths.size() / 2]));
    }
    std::vector<double> action(slots.size(), -1.0);  // of each chosen shot, as a share of the footage's best
    for (const std::size_t index : order) {
        const Slot& slot = slots[index];
        const std::int64_t frames = slot.end - slot.start;
        const SpeedRamp& ramp = ramps[index];
        // How much footage the shot consumes, and where in it the peak belongs:
        // a third of the way in, so the hit lands just after the cut, or in
        // the slow section of a speed ramp.
        const Time length = sourceSpan(rate, frames, ramp, frames);
        // The hook's hit comes sooner: three tenths of a second after the video starts.
        const bool hookShot = hooked && index == 0;
        std::vector<HookChoice> hookChoices;
        const Time lead = ramp.enabled ? sourceSpan(rate, frames, ramp, ramp.slowAtFrame)
                          : hookShot ? std::min(Time::fromSecondsRounded(0.3), Time{length.ticks() / 2}) : Time{length.ticks() / 3};
        double bestScore = -1e9, bestAction = 0;
        std::size_t bestSource = sources.size();
        Time bestIn{};
        // A must-use part is wasted under the opening cards, which cover the picture.
        const bool hidden = slot.start < coveredUntil;
        // The part this shot is kept for; when it no longer fits anywhere, any shot may still take it.
        const int keptFor = reserved[index];
        reserved[index] = -1;  // used now, whether or not the part fits here
        const auto wants = [&](std::size_t p) {
            return !must[p].shown && (keptFor >= 0 ? static_cast<int>(p) == keptFor
                                                   : std::find(reserved.begin(), reserved.end(), static_cast<int>(p)) == reserved.end());
        };
        // `onMust`: how much of a wanted must-use part this shot would show (0: none).
        const auto consider = [&](std::size_t s, Time in, double onMust) {
            const bool marked = onMust >= 0.5 && !hidden;
            const FootageAnalysis& footage = *sources[s].analysis;
            if (taken.overlaps(s, in, in + length) || neverUse(s, in, in + length)) return;
            // A must-use part goes in even where the footage looks unusable (calm, a menu).
            if (!marked && !footage.usableOver(in, length) && !allowedOver(s, in, length)) return;
            // Other shots leave a must-use part alone until it is shown whole by its own shot.
            if (!marked && std::any_of(must.begin(), must.end(), [&](const MustPart& p) {
                    return !p.shown && p.source == s && p.in < in + length && in < p.out;
                })) {
                return;
            }
            const std::size_t firstWindow = footage.windowAt(in), lastWindow = footage.windowAt(in + length - Time{1});
            double sum = 0;
            for (std::size_t w = firstWindow; w <= lastWindow; ++w) sum += footage.windows[w].intensity;
            const double mean = sum / static_cast<double>(lastWindow - firstWindow + 1);
            // A fight goes on: judged over the shot and half a second around it,
            // not by one loud moment. Two thirds of what this footage's best
            // looks like divides fights from running about.
            if (options.fightsOnly && !marked) {
                double around = 0;
                const std::size_t from = firstWindow >= 2 ? firstWindow - 2 : 0, to = std::min(footage.windows.size() - 1, lastWindow + 2);
                for (std::size_t w = from; w <= to; ++w) around += footage.windows[w].intensity;
                if (around / static_cast<double>(to - from + 1) < kFightLevel * topIntensity) return;
            }
            const double atPeak = footage.windows[footage.windowAt(in + lead)].intensity;
            const double shotAction = (0.5 * mean + 0.5 * atPeak) / topIntensity;
            double score = shotAction;
            if (marked) score += 10.0 * onMust;  // marks outrank scores; showing all of the part beats showing some
            // Prefer not to show the same capture twice in a row, when the action is about equal.
            if (index > 0 && slotSource[index - 1] == static_cast<int>(s)) score -= 0.05;
            if (index + 1 < slots.size() && slotSource[index + 1] == static_cast<int>(s)) score -= 0.05;
            // Leave no scraps: a gap beside footage already taken that is too
            // short for another shot is action nobody will see.
            for (const Time gap : {gapBefore(s, in), gapAfter(s, in + length)}) {
                if (gap > Time{} && gap < scrap) score -= 0.20 * (1.0 - 0.5 * gap.seconds() / scrap.seconds());
            }
            // But where this shot would simply carry on from its neighbor in
            // the edit, the cut between them would not be seen.
            const Time soon = Time::fromSecondsRounded(0.75);
            if (index > 0 && slotSource[index - 1] == static_cast<int>(s) && in > filled[index - 1].sourceIn && gapBefore(s, in) < soon) score -= 0.40;
            if (index + 1 < slots.size() && slotSource[index + 1] == static_cast<int>(s) && in < filled[index + 1].sourceIn && gapAfter(s, in + length) < soon) score -= 0.40;
            score += random.range(0.0, 0.06);  // the seed's say in the matter
            if (hookShot) {
                // What counts for the hook is the hit itself, whatever the seed.
                score = 0.3 * mean / topIntensity + 0.7 * atPeak / topIntensity + (marked ? 10.0 * onMust : 0.0);
                hookChoices.push_back({score, shotAction, s, in});
            }
            if (score > bestScore) {
                bestScore = score;
                bestAction = shotAction;
                bestSource = s;
                bestIn = in;
            }
        };
        for (std::size_t s = 0; s < sources.size(); ++s) {
            if (!sources[s].analysis) continue;
            const FootageAnalysis& footage = *sources[s].analysis;
            if (footage.windows.empty() || footage.windowLength <= Time{} || length > footage.duration()) continue;
            for (Time in{}; in + length <= footage.duration(); in = in + footage.windowLength) {
                double onMust = 0.0;
                for (std::size_t p = 0; p < must.size(); ++p) {
                    if (wants(p) && must[p].source == s) onMust = std::max(onMust, coverage(must[p], in, in + length));
                }
                consider(s, in, onMust);
            }
            // Snug against the footage already taken, not just on the window grid.
            for (const UsedRange& range : used) {
                if (range.source != s) continue;
                for (const Time in : {range.end, range.start - length}) {
                    if (in < Time{} || in + length > footage.duration()) continue;
                    double onMust = 0.0;
                    for (std::size_t p = 0; p < must.size(); ++p) {
                        if (wants(p) && must[p].source == s) onMust = std::max(onMust, coverage(must[p], in, in + length));
                    }
                    consider(s, in, onMust);
                }
            }
            // Must-use parts also get shots placed right on them, not just on the window grid:
            // starting with the part, and with the part's middle at the shot's peak.
            for (std::size_t p = 0; p < must.size(); ++p) {
                const MustPart& part = must[p];
                if (hidden || !wants(p) || part.source != s) continue;
                const Time latest = footage.duration() - length;
                for (const Time in : {part.in, part.in + Time{(part.out - part.in).ticks() / 2} - lead}) {
                    const Time at = std::clamp(in, Time{}, latest);
                    if (showsPart(part, at, at + length)) consider(s, at, coverage(part, at, at + length));
                }
            }
        }
        if (hookShot && options.hookRank > 0 && !hookChoices.empty()) {
            // The moments in order of strength, each a different one: not the
            // same capture within three seconds of a stronger one.
            std::stable_sort(hookChoices.begin(), hookChoices.end(), [](const HookChoice& a, const HookChoice& b) { return a.score > b.score; });
            std::vector<HookChoice> moments;
            const Time apart = Time::fromSeconds(3);
            for (const HookChoice& choice : hookChoices) {
                const bool same = std::any_of(moments.begin(), moments.end(), [&](const HookChoice& m) {
                    return m.source == choice.source && choice.in < m.in + apart && m.in < choice.in + apart;
                });
                if (!same) moments.push_back(choice);
                if (moments.size() > static_cast<std::size_t>(options.hookRank)) break;
            }
            const HookChoice& chosen = moments.back();  // the one asked for, or the last there is
            bestSource = chosen.source;
            bestIn = chosen.in;
            bestAction = chosen.action;
        }
        if (bestSource == sources.size()) {
            ++unfilled;
            if (packed) {
                missing = unfilled;
                return result;
            }
            continue;
        }
        used.push_back({bestSource, bestIn, bestIn + length});
        taken.add(used.back());
        markShown(bestSource, bestIn, bestIn + length);
        slotSource[index] = static_cast<int>(bestSource);
        action[index] = bestAction;

        Clip& clip = filled[index];
        clip.source = sources[bestSource].id;
        clip.sourceIn = bestIn;
        clip.durationFrames = slot.end - slot.start;
        clip.ramp = ramp;
        // The clip's own sound cannot follow a change of speed; the music carries it.
        if (ramp.enabled) clip.mutedForSpeed = !clip.gameAudioMuted, clip.gameAudioMuted = true;
        // Where the blow is heard: the shot was placed with its peak at `lead`.
        // Only when the capture's sound jumps there; a quiet peak has no blow to bring out.
        {
            const FootageAnalysis& footage = *sources[bestSource].analysis;
            const std::size_t at = footage.windowAt(bestIn + lead);
            // The loudest of the window aimed at and the ones beside it.
            std::size_t loudest = at;
            for (const std::size_t w : {at > 0 ? at - 1 : at, at + 1}) {
                if (w < footage.windows.size() && bestIn <= footage.windowLength * static_cast<std::int64_t>(w) && footage.windows[w].sound > footage.windows[loudest].sound) loudest = w;
            }
            if (!ramp.enabled && footage.windows[loudest].sound >= 0.5f) {
                const Time middle = footage.windowLength * static_cast<std::int64_t>(loudest) + Time{footage.windowLength.ticks() / 2};
                const std::int64_t frame = rate.indexAt(rate.snapNearest(middle - bestIn));
                if (frame >= 0 && frame < clip.durationFrames) clip.hitFrame = frame;
            }
        }
        aimCrops(clip, *sources[bestSource].analysis, rate);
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
    if (const auto missed = std::count_if(must.begin(), must.end(), [](const MustPart& p) { return !p.shown; }); missed > 0) {
        result.notes.push_back(std::to_string(missed) + (missed == 1 ? " part" : " parts") +
                               " marked \"must use\" did not fit. Make the edit longer, or mark fewer parts.");
    }
    missing = unfilled;
    if (unfilled > 0) {
        result.notes.push_back("There was not enough usable footage for " + std::to_string(unfilled) +
                               " of the shots, so the edit is shorter or some shots run longer. Add more footage.");
    } else {
        // Shots well below the footage's action level are filler: say so, plainly.
        const auto quiet = std::count_if(action.begin(), action.end(), [](double a) { return a >= 0.0 && a < 0.75; });
        const auto chosen = std::count_if(action.begin(), action.end(), [](double a) { return a >= 0.0; });
        if (quiet > 0) {
            result.notes.push_back(std::to_string(quiet) + " of the " + std::to_string(chosen) +
                                   " shots are quieter moments: the footage ran out of action. " +
                                   (options.allFootage && options.fightsOnly ? "Add more fight footage for more." : options.allFootage ? "Tick Fights only to leave them out." : "Add more fight footage, or make a shorter edit."));
        }
    }

    // --- transitions -------------------------------------------------------------------
    // A cut where the shots become shorter or longer marks a new section of
    // the edit: with "a few", only those cuts, on a bar line and at least six
    // seconds apart, get an effect. "Some" adds any bar line after a long run
    // of plain cuts; "lots" takes most bar lines. The start of the fast
    // montage, the edit's big moment, gets the boldest effect in the pool.
    const std::int64_t beatLength = beatFrame(first + 1) - beatFrame(first);
    const std::int64_t bodyEnd = result.cut.bodyFrames();
    const auto riserRoom = static_cast<std::int64_t>(rate.perSecond() * 3.0);
    // The first one-beat shot after longer ones, in the second half, starts the montage.
    // When the music has a drop, that is the shot that starts on it.
    std::size_t montage = 0;
    for (std::size_t i = 1; i < result.cut.clips.size() && result.dropFrame >= riserRoom; ++i) {
        if (result.cut.clips[i].timelineFrame == result.dropFrame) montage = i;
    }
    for (std::size_t i = 1; i < result.cut.clips.size() && montage == 0; ++i) {
        const Clip& clip = result.cut.clips[i];
        if (result.cut.clips[i - 1].durationFrames > clip.durationFrames && clip.durationFrames <= beatLength + 1 &&
            clip.timelineFrame >= riserRoom && clip.timelineFrame * 2 >= bodyEnd) {
            montage = i;
            break;
        }
    }
    {
        std::vector<std::int64_t> barFrames;
        const std::size_t firstBars = dropBeat ? dropBeat : last + 1;
        for (std::size_t beat = first; beat < firstBars && beat <= last; beat += 4) barFrames.push_back(beatFrame(beat));
        for (std::size_t beat = dropBeat ? dropBeat : last + 1; beat <= last; beat += 4) barFrames.push_back(beatFrame(beat));
        const auto onBar = [&](std::int64_t f) { return std::binary_search(barFrames.begin(), barFrames.end(), f); };
        const double fps = rate.perSecond();
        const int amount = std::clamp(options.transitionAmount, 0, 3);
        // Least time between two effects, by amount.
        const double spacingSeconds = amount == 1 ? 6.0 : amount == 2 ? 3.0 : 1.5;
        const auto spacing = static_cast<std::int64_t>(fps * spacingSeconds);
        std::int64_t lastEffect = -spacing;
        std::vector<Clip>& clips = result.cut.clips;
        const std::vector<TransitionType>& pool = options.transitionKinds;
        // The boldest of the pool for the big moment: a hit, then a flash of
        // some kind, then a rush of the camera; else the pool's first.
        std::vector<TransitionType> bold;
        for (const TransitionType candidate : {TransitionType::Impact, TransitionType::Flash, TransitionType::ColorFlash, TransitionType::ZoomThrough,
                                            TransitionType::Strobe, TransitionType::DipToWhite}) {
            if (std::find(pool.begin(), pool.end(), candidate) != pool.end()) bold.push_back(candidate);
        }
        if (bold.empty() && !pool.empty()) bold.push_back(pool.front());
        TransitionType previousChoice = TransitionType::Cut;
        std::vector<TransitionType> bag;  // the effects not used since the pool was last used up
        for (std::size_t i = 1; i < clips.size(); ++i) {
            Clip& clip = clips[i];
            const Clip& previous = clips[i - 1];
            // Every candidate consumes a random number, chosen or not, so that
            // locking one clip does not reshuffle the effects elsewhere.
            std::size_t pick = random.below(std::max<std::size_t>(pool.size(), 1));
            if (clip.locked) continue;  // a locked clip keeps the transition it has
            clip.transition = {};
            if (pool.empty()) continue;  // nothing to choose from: hard cuts only
            const bool paceChange = clip.durationFrames != previous.durationFrames;
            const bool bar = onBar(clip.timelineFrame);
            const std::int64_t since = clip.timelineFrame - lastEffect;
            const bool atDrop = options.transitionAtDrop && i == montage;
            bool due = false;
            switch (amount) {
                case 0: break;  // only the drop's own, if wanted
                case 1: due = paceChange && bar && since >= spacing; break;
                case 2: due = bar && since >= spacing && (paceChange || since >= 2 * spacing); break;
                default: due = (bar || paceChange) && since >= spacing; break;
            }
            if (!due && !atDrop) continue;
            // Each effect of the pool is used once before any is used again
            // (a shuffled bag), and never the same one twice in a row.
            if (bag.empty()) {
                bag = pool;
                if (bag.size() > 1) std::erase(bag, previousChoice);
            }
            pick %= bag.size();
            TransitionType choice = bag[pick];
            const bool fromBag = !atDrop;
            if (atDrop) {
                // The boldest that is not the one just used.
                choice = bold.front();
                for (const auto& from : {bold, pool}) {
                    const auto other = std::find_if(from.begin(), from.end(), [&](TransitionType t) { return t != previousChoice; });
                    if (choice != previousChoice) break;
                    if (other != from.end()) choice = *other;
                }
            }
            auto frames = static_cast<std::int64_t>(std::llround(defaultTransitionSeconds(choice) * std::clamp(options.transitionLength, 0.5, 2.0) * fps));
            // The effect plays half on each side of the cut and must fit in both shots.
            frames = std::min(frames, std::min(previous.durationFrames, clip.durationFrames));
            if (frames < 4) continue;
            clip.transition = {choice, frames};
            lastEffect = clip.timelineFrame;
            previousChoice = choice;
            if (fromBag) bag.erase(bag.begin() + static_cast<std::ptrdiff_t>(pick));
            else std::erase(bag, choice);
        }
    }

    // --- impact frames: the hardest hits freeze for a moment ----------------------------
    // A hit is where the capture's sound jumps or the picture flashes. The
    // hardest ones in the chosen shots get an impact frame, far enough apart
    // to stay special. Shots with slow motion already have their moment, and
    // quick montage shots are too short to stop in. Locked clips keep theirs.
    std::vector<std::int64_t> impactFrames;  // on the timeline, for their sounds
    {
        const double fps = rate.perSecond();
        const int amount = std::clamp(options.impactAmount, 0, 2);
        struct Hit {
            std::size_t clip;
            std::int64_t at;
            double score;
        };
        std::vector<Hit> hits;
        const auto shortest = static_cast<std::int64_t>(fps * 0.5), edge = static_cast<std::int64_t>(fps * 0.15);
        for (std::size_t i = 0; i < result.cut.clips.size(); ++i) {
            Clip& clip = result.cut.clips[i];
            if (clip.locked) {
                // A locked clip keeps its impact frame, and so its sound; new ones keep their distance from it.
                if (const ImpactTiming timing = impactTiming(clip); timing.hold > 0) impactFrames.push_back(clip.timelineFrame + timing.at);
                continue;
            }
            clip.impact = {};
            if (amount == 0 || clip.ramp.enabled || clip.durationFrames < shortest || clip.timelineFrame < coveredUntil) continue;
            const auto source = std::find_if(sources.begin(), sources.end(), [&](const AutoEditSource& s) { return s.id == clip.source; });
            if (source == sources.end() || !source->analysis || source->analysis->windows.empty()) continue;
            const FootageAnalysis& footage = *source->analysis;
            const ImpactFrame shape = defaultImpact(0, fps);
            // Clear of the transition into the shot, and with room to freeze and catch up before the next.
            const std::int64_t earliest = std::max(edge, clip.transition.frames - clip.transition.frames / 2 + 2);
            const std::int64_t latest = clip.durationFrames - 2 * shape.holdFrames - 1;
            const Time out = clip.sourceIn + clipSourceTime(rate, clip, clip.durationFrames);
            Hit best{i, 0, 0.0};
            for (std::size_t w = footage.windowAt(clip.sourceIn), lastWindow = footage.windowAt(out - Time{1}); w <= lastWindow; ++w) {
                const analysis::FootageWindow& window = footage.windows[w];
                if (std::max(window.sound, window.flash) < 0.75f) continue;
                const double score = 0.6 * window.sound + 0.4 * window.flash;
                const Time middle = footage.windowLength * static_cast<std::int64_t>(w) + Time{footage.windowLength.ticks() / 2};
                const std::int64_t at = rate.indexAt(rate.snapNearest(middle - clip.sourceIn));
                if (at < earliest || at > latest || score <= best.score) continue;
                best = {i, at, score};
            }
            // The hook's own hit comes before any other.
            if (best.score > 0.0 && hooked && i == 0 && clip.timelineFrame == 0) best.score += 1.0;
            if (best.score > 0.0) hits.push_back(best);
        }
        std::stable_sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) { return a.score > b.score; });
        const auto apart = static_cast<std::int64_t>(fps * (amount == 2 ? 2.5 : 5.0));
        const auto most = static_cast<std::size_t>(std::max(1.0, static_cast<double>(bodyEnd) / fps / (amount == 2 ? 5.0 : 12.0)));
        const std::size_t keptImpacts = impactFrames.size();
        // Moments that boom already: a second hit right after one is a stumble.
        std::vector<std::int64_t> booms;
        for (const Clip& clip : result.cut.clips) {
            const std::optional<TransitionSound> sound = options.transitionSounds ? transitionSound(clip.transition.type) : std::nullopt;
            if (sound && sound->kind == SfxKind::Impact) booms.push_back(clip.timelineFrame);
        }
        if (result.dropFrame > 0) booms.push_back(result.dropFrame);
        if (result.cut.endCard.enabled) booms.push_back(bodyEnd);
        for (const Hit& hit : hits) {
            if (impactFrames.size() - keptImpacts >= most) break;
            Clip& clip = result.cut.clips[hit.clip];
            const std::int64_t hitFrame = clip.timelineFrame + hit.at;
            if (std::any_of(impactFrames.begin(), impactFrames.end(), [&](std::int64_t other) { return std::llabs(other - hitFrame) < apart; })) continue;
            if (std::any_of(booms.begin(), booms.end(), [&](std::int64_t other) { return static_cast<double>(std::llabs(other - hitFrame)) < fps * 1.2; })) continue;
            clip.impact = defaultImpact(hit.at, fps);
            impactFrames.push_back(hitFrame);
        }
        std::sort(impactFrames.begin(), impactFrames.end());
    }

    // --- the camera, and effects over shots ------------------------------------------------
    // Their own chance, so that switching them on or off changes no shot.
    {
        const double fps = rate.perSecond();
        Random chance(options.seed ^ 0x9E3779B97F4A7C15ull);
        std::vector<Clip>& clips = result.cut.clips;
        const auto draw = [&](auto& bag, const auto& all, auto previous) {
            if (bag.empty()) {
                bag = all;
                if (bag.size() > 1) std::erase(bag, previous);
            }
            const std::size_t pick = chance.below(bag.size());
            const auto chosen = bag[pick];
            bag.erase(bag.begin() + static_cast<std::ptrdiff_t>(pick));
            return chosen;
        };
        const int amount = std::clamp(options.cameraAmount, 0, 2);
        const std::vector<CameraMove> calm{CameraMove::PushIn, CameraMove::Follow, CameraMove::PullOut, CameraMove::PushIn};
        const std::vector<CameraMove> lively{CameraMove::PushIn, CameraMove::Follow,  CameraMove::PullOut, CameraMove::StepZoom,
                                             CameraMove::SweepIn, CameraMove::Tilt};  // Handheld is only ever chosen by hand: it can look like a mistake
        std::vector<CameraMove> moves;
        CameraMove previousMove = CameraMove::Still;
        for (std::size_t i = 0; i < clips.size() && amount > 0; ++i) {
            Clip& clip = clips[i];
            if (clip.locked) {
                previousMove = clip.camera.move;
                continue;
            }
            clip.camera = {};
            const double seconds = static_cast<double>(clip.durationFrames) / fps;
            // Under the opening cards nobody sees it, and a blink of a shot is
            // movement enough. With "some", a shot that moves is followed by one that rests.
            if (clip.timelineFrame < coveredUntil || seconds < (amount == 1 ? 0.8 : 0.45) || (amount == 1 && previousMove != CameraMove::Still)) {
                previousMove = CameraMove::Still;
                continue;
            }
            const std::optional<std::int64_t> blow = hitPlace(clip.hitFrame);
            const bool hits = clip.impact.enabled || (blow && *blow > static_cast<std::int64_t>(fps * 0.12) && *blow < clip.durationFrames * 3 / 4);
            CameraMove move;
            if (hits && previousMove != CameraMove::SnapZoom && chance.below(2) == 0) {
                move = CameraMove::SnapZoom;
            } else {
                move = draw(moves, amount == 1 ? calm : lively, previousMove);
                // Three steps need the time to be seen.
                if (move == CameraMove::StepZoom && seconds < 1.1) move = CameraMove::PushIn;
            }
            clip.camera = {move, amount == 1 ? 0.85 : 1.0};
            previousMove = move;
        }
        const int effects = std::clamp(options.effectAmount, 0, 2);
        const std::vector<ShotEffect> onHits{ShotEffect::Shockwave, ShotEffect::SpeedLines, ShotEffect::RageEdges};
        const std::vector<ShotEffect> every{ShotEffect::Shockwave, ShotEffect::SpeedLines, ShotEffect::RageEdges, ShotEffect::OldTape, ShotEffect::Comic, ShotEffect::OneColor};
        std::vector<ShotEffect> looks;
        ShotEffect previousLook = ShotEffect::None;
        const auto apart = static_cast<std::int64_t>(fps * (effects == 1 ? 8.0 : 4.0));
        std::int64_t lastLook = -apart;
        for (Clip& clip : clips) {
            if (effects == 0) break;
            if (clip.locked) {
                if (clip.look.effect != ShotEffect::None) lastLook = clip.timelineFrame, previousLook = clip.look.effect;
                continue;
            }
            clip.look = {};
            const double seconds = static_cast<double>(clip.durationFrames) / fps;
            const std::optional<std::int64_t> blow = hitPlace(clip.hitFrame);
            const bool hits = clip.impact.enabled || (blow && *blow >= 0 && *blow < clip.durationFrames);
            if (clip.timelineFrame < coveredUntil || clip.timelineFrame - lastLook < apart || seconds < 0.4 || seconds > 2.6) continue;
            if (effects == 1 ? !clip.impact.enabled : !hits && chance.below(2) == 0) continue;
            ShotEffect look = draw(looks, effects == 1 ? onHits : every, previousLook);
            if (look == ShotEffect::Shockwave && !hits) look = ShotEffect::SpeedLines;  // it needs a blow to come from
            clip.look = {look, 1.0};
            previousLook = look;
            lastLook = clip.timelineFrame;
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
        const auto add = [&](SfxKind kind, std::int64_t atFrame, double gainDb, SfxMotion motion = SfxMotion::Auto) {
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
            effect.motion = motion;
            effect.gainDb = gainDb;
            result.cut.soundEffects.push_back(std::move(effect));
        };
        std::int64_t lastRiser = -riserRoom;
        for (std::size_t i = 0; i < result.cut.clips.size(); ++i) {
            const Clip& clip = result.cut.clips[i];
            if (options.transitionSounds) {
                if (const auto sound = transitionSound(clip.transition.type)) add(sound->kind, clip.timelineFrame, sound->gainDb, sound->motion);
            }
            // A riser builds into the montage.
            if (montage > 0 && i == montage) {
                add(SfxKind::Riser, clip.timelineFrame, -8.0);
                lastRiser = clip.timelineFrame;
            }
        }
        // Each impact frame lands with a hit of its own.
        for (const std::int64_t hitFrame : impactFrames) add(SfxKind::Impact, hitFrame, kImpactFrameGainDb);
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
    // The opening cards: the content notice, then the studio card, each
    // ending on a beat so the cut to what follows is on the music.
    double calloutsNotBefore = options.calloutsNotBeforeSeconds;
    const auto hasOverlay = [&](OverlayKind kind) {
        return std::any_of(result.cut.overlays.begin(), result.cut.overlays.end(), [kind](const Overlay& o) { return o.kind == kind; });
    };
    const bool opening = options.profile == PacingProfile::Trailer && result.cut.clips.size() > 2;
    const auto beatAfter = [&](double seconds) {
        std::size_t beat = first;
        while (beat < last && (grid.beats[beat] - result.musicIn).seconds() < seconds) ++beat;
        return beatFrame(beat);
    };
    const std::int64_t body = result.cut.bodyFrames();
    std::int64_t openingEnd = 0;
    if (options.noticeSeconds > 0.0 && opening && !hasOverlay(OverlayKind::Notice)) {
        Overlay notice;
        notice.id = "notice";
        notice.kind = OverlayKind::Notice;
        notice.timelineFrame = 0;
        // Never more than a third of the edit: a short teaser keeps its footage.
        notice.durationFrames = std::clamp<std::int64_t>(beatAfter(options.noticeSeconds - 0.1), 1, std::max<std::int64_t>(body / 3, 1));
        openingEnd = notice.endFrame();
        result.cut.overlays.push_back(std::move(notice));
    }
    if (options.studioCard && opening && !hasOverlay(OverlayKind::StudioCard)) {
        Overlay card;
        card.id = "studio_card";
        card.kind = OverlayKind::StudioCard;
        card.timelineFrame = openingEnd;
        // About two seconds. Alone, it covers the first shot (or part of it)
        // and cuts to the footage with that shot's cut; after a notice it
        // follows on the next beats.
        const double start = static_cast<double>(openingEnd) / rate.perSecond();
        const std::int64_t end = beatAfter(start + 1.9);
        const std::int64_t limit = openingEnd == 0 ? result.cut.clips.front().durationFrames : std::max<std::int64_t>(body / 2, openingEnd + 1);
        card.durationFrames = std::clamp<std::int64_t>(end, openingEnd + 1, limit) - openingEnd;
        openingEnd = card.endFrame();
        result.cut.overlays.push_back(std::move(card));
    }
    // The hook's words: large, at the top, over the first two seconds.
    if (hooked && !options.hookText.empty() &&
        std::none_of(result.cut.overlays.begin(), result.cut.overlays.end(), [](const Overlay& o) { return o.id == "hook"; })) {
        Overlay words;
        words.id = "hook";
        words.text = options.hookText;
        words.style = "callout";
        words.anchor = Anchor::Top;
        words.timelineFrame = 0;
        words.durationFrames = std::clamp<std::int64_t>(beatAfter(1.9), 1, std::max<std::int64_t>(body * 2 / 3, 1));
        openingEnd = words.endFrame();
        result.cut.overlays.push_back(std::move(words));
    }
    calloutsNotBefore += static_cast<double>(openingEnd) / rate.perSecond();
    const std::size_t bars = (last - first) / 4;
    const std::size_t calloutCount = std::min<std::size_t>(options.callouts.size(), options.profile == PacingProfile::Loop ? 1 : bars / 4);
    // Leave the opening seconds clear when the music credit is shown there,
    // then spread them evenly over what is left.
    std::size_t firstBar = 1;
    while (firstBar + 1 < bars && (grid.beats[first + firstBar * 4] - result.musicIn).seconds() < calloutsNotBefore) ++firstBar;
    const std::size_t room = bars > firstBar + 2 ? bars - firstBar - 2 : 1;
    for (std::size_t i = 0; i < calloutCount; ++i) {
        if (options.callouts[i].empty()) continue;
        const std::size_t bar = firstBar + (i * room) / std::max<std::size_t>(calloutCount, 1);
        Overlay overlay;
        overlay.id = "callout" + std::to_string(i + 1);
        overlay.text = options.callouts[i];
        overlay.style = "callout";
        overlay.anchor = Anchor::Bottom;
        // Its own version, changed by hand, is kept already.
        if (std::any_of(result.cut.overlays.begin(), result.cut.overlays.end(), [&](const Overlay& o) { return o.id == overlay.id; })) continue;
        const std::size_t nextBar = i + 1 < calloutCount ? firstBar + ((i + 1) * room) / calloutCount : bars;
        // Where a text of the user's stands, on one of the next bars before the following card's.
        for (std::size_t at = bar; at < std::max(nextBar, bar + 1); ++at) {
            const std::size_t beat = first + std::min(at, bars - 1) * 4;
            overlay.timelineFrame = beatFrame(beat);
            // Up to six beats, but gone before the next one comes.
            const std::size_t endBeat = std::min({beat + 6, last, std::max(first + nextBar * 4, beat + 3)});
            overlay.durationFrames = std::max<std::int64_t>(1, beatFrame(endBeat) - overlay.timelineFrame);
            const bool clash = std::any_of(result.cut.overlays.begin(), result.cut.overlays.end(), [&](const Overlay& o) {
                return o.kind != OverlayKind::StudioCard && o.kind != OverlayKind::Notice && overlay.timelineFrame < o.endFrame() &&
                       o.timelineFrame < overlay.endFrame();
            });
            if (clash || overlay.endFrame() > body) continue;
            result.cut.overlays.push_back(std::move(overlay));
            break;
        }
    }
    return result;
}

}  // namespace

double footageSeconds(const std::vector<AutoEditSource>& sources, bool fightsOnly) {
    const double top = topLevel(sources);
    if (top < 0.0) return 0.0;
    double seconds = 0.0;
    for (const AutoEditSource& source : sources) {
        if (!source.analysis) continue;
        const FootageAnalysis& footage = *source.analysis;
        const auto count = footage.windows.size();
        for (std::size_t w = 0; w < count; ++w) {
            const Time middle = footage.windowLength * static_cast<std::int64_t>(w) + Time{footage.windowLength.ticks() / 2};
            bool never = false, wanted = false;
            for (const SourceMark& mark : source.marks) {
                if (middle < mark.in || middle >= mark.out) continue;
                never = never || mark.kind == MarkKind::Never;
                wanted = wanted || mark.kind != MarkKind::Never;
            }
            if (never || (!footage.windows[w].usable && !wanted)) continue;
            if (fightsOnly && !wanted) {
                double around = 0.0;
                const std::size_t from = w >= 2 ? w - 2 : 0, to = std::min(count - 1, w + 2);
                for (std::size_t k = from; k <= to; ++k) around += footage.windows[k].intensity;
                if (around / static_cast<double>(to - from + 1) < kFightLevel * top) continue;
            }
            seconds += footage.windowLength.seconds();
        }
    }
    return seconds;
}

AutoEditResult autoEdit(const std::vector<AutoEditSource>& sources, const AutoEditOptions& options) {
    int missing = 0;
    AutoEditResult result = autoEditOnce(sources, options, missing);
    if (!result.error.empty() || missing == 0) return result;
    // The best moments chose first and left scraps: packed closer, it may still all fit.
    {
        int holes = 0;
        AutoEditResult closer = autoEditOnce(sources, options, holes, true);
        if (closer.error.empty() && holes == 0) return closer;
    }
    // Not enough footage for this length. An edit with holes would slip
    // against the music and lose its shape, so a shorter one is planned from
    // the start: its own passage, drop and pace. Locked clips set the least length.
    const double asked = options.bodySeconds > 0.0 ? options.bodySeconds : profileSeconds(options.profile);
    double least = 6.0;
    if (options.keepLockedFrom) {
        for (const Clip& clip : options.keepLockedFrom->clips) {
            if (clip.locked) least = std::max(least, options.frameRate.timeOf(clip.endFrame()).seconds() + 0.5);
        }
    }
    AutoEditOptions shorter = options;
    for (double seconds = asked * 0.92; seconds >= least; seconds *= 0.92) {
        shorter.bodySeconds = seconds;
        int still = 0;
        AutoEditResult attempt = autoEditOnce(sources, shorter, still, true);
        if (!attempt.error.empty() || still > 0) continue;
        // Come closer to the length that just failed.
        double works = seconds, fails = seconds / 0.92;
        for (int step = 0; step < 3; ++step) {
            shorter.bodySeconds = (works + fails) / 2.0;
            int holes = 0;
            AutoEditResult longer = autoEditOnce(sources, shorter, holes, true);
            if (longer.error.empty() && holes == 0) {
                works = shorter.bodySeconds;
                if (longer.cut.bodyFrames() > attempt.cut.bodyFrames()) attempt = std::move(longer);
            } else {
                fails = shorter.bodySeconds;
            }
        }
        const double made = options.frameRate.timeOf(attempt.cut.bodyFrames()).seconds();
        if (!options.allFootage) attempt.notes.insert(attempt.notes.begin(), (options.fightsOnly ? "There is enough fighting for about " : "There is enough usable footage for about ") + std::to_string(static_cast<int>(std::lround(made))) +
                                                        " seconds, so the edit is that long instead of " + std::to_string(static_cast<int>(std::lround(asked))) + (options.fightsOnly ? ". Add more fight footage, or untick Fights only, for a longer one." : ". Add more footage for a longer one."));
        return attempt;
    }
    if (result.dropFrame >= result.cut.bodyFrames()) result.dropFrame = -1;
    return result;
}

}  // namespace tbr::editor
