// The automatic editor: turns analyzed footage and music into a cut.
//
// Cuts fall on beats, shots get shorter as the music gets louder and the
// trailer builds, the fast montage starts on the music's drop when it has
// one, the most exciting moments go where the music peaks, no
// moment is used twice, and every vertical or square crop is aimed at the
// action. The same seed always gives the same edit.
#pragma once

#include "analysis/BeatTracker.hpp"
#include "analysis/FootageAnalysis.hpp"
#include "core/Project.hpp"

#include <string>
#include <vector>

namespace tbr::editor {

enum class PacingProfile {
    Teaser,   ///< About 20 s: a hook, quick cuts, straight to the logo.
    Trailer,  ///< About 60 s: three acts, building to a rapid montage.
    Loop,     ///< About 12 s: constant energy, for feeds that replay.
};

/// How far the automatic edit enlarges the picture in a 9:16 frame, as a
/// multiple of "the whole width fits". At 2.2 a 1080p capture is shown at
/// 1.24 times its own size in a 1080 x 1920 frame: still sharp, and the
/// picture takes up well over half the height.
inline constexpr double kTallZoom = 2.2;

struct AutoEditSource {
    std::string id;                       ///< The project source id.
    const analysis::FootageAnalysis* analysis = nullptr;
    /// Hand marks: never-use parts are left out; must-use parts are put in
    /// first, on the strongest moments of the music, even if they look calm.
    std::vector<SourceMark> marks;
};

struct AutoEditOptions {
    PacingProfile profile = PacingProfile::Trailer;
    std::uint64_t seed = 1;
    Rate frameRate = rates::fps60;
    /// Length of the clips part in seconds; 0 uses the profile's own length.
    /// The result is rounded to end on a bar line of the music.
    double bodySeconds = 0.0;
    /// How long the end card plays after the clips: the passage of music chosen reaches past it.
    double endCardSeconds = 3.5;
    /// Beat grid of the music, in the music's own time. Empty beats means no
    /// music: a steady 120 BPM grid is used so the rhythm is still even.
    analysis::BeatGrid beats;
    /// The hook: a teaser or loop opens on the single strongest moment of
    /// all the footage, its hit landing a third of a second in, because a
    /// short video is kept or swiped away in its first two seconds. Trailers
    /// open with their cards and are left alone.
    bool hook = false;
    /// Which moment the hook opens on: 0 the strongest, 1 the second
    /// strongest, 2 the third. For making several openings to compare.
    int hookRank = 0;
    /// Words shown large over the first two seconds of a hooked edit; empty for none.
    std::string hookText;
    /// Impact frames on the hardest hits of the chosen shots (a freeze, a
    /// punch-in, a flash and an impact sound): 0 none, 1 a few, 2 more. The
    /// editor's own default is a few; here none, so a bare edit is plain.
    int impactAmount = 0;
    /// Where the music's big moment (its drop) is, in seconds of the music's
    /// own time, when the user has placed it by hand; below zero, the drops
    /// the beat tracker found are used. The fast montage starts there.
    double dropSeconds = -1.0;
    /// Feature callouts to place as text overlays (from the brand profile).
    std::vector<std::string> callouts;
    /// Open with the studio's card over the first shot (trailers only).
    bool studioCard = false;
    /// Open with the brand's content notice before everything, for about
    /// this many seconds (trailers only); 0 shows none.
    double noticeSeconds = 0.0;
    /// No callout starts before this many seconds, to leave the corner free
    /// for the music credit when one is shown.
    double calloutsNotBeforeSeconds = 0.0;
    /// A cut to keep the locked clips and overlays of, exactly where they are.
    const Cut* keepLockedFrom = nullptr;
    /// Transition effects: how many (0 none, 1 a few where a section starts,
    /// 2 some, 3 lots), which kinds, how long, and whether each brings its sound.
    int transitionAmount = 1;
    std::vector<TransitionType> transitionKinds = tbr::transitionPool(TransitionStyle::Mixed, 0);
    double transitionLength = 1.0;
    bool transitionSounds = true;
    /// The start of the fast montage (the edit's big moment) gets the boldest
    /// transition in the pool, whatever the amount (except none).
    bool transitionAtDrop = true;
    /// Leave out everything but fights (and what is marked must-use); the edit
    /// is made shorter when they do not fill it.
    bool fightsOnly = false;
    /// The music was put together for this edit: it plays from its first bar.
    bool musicFromStart = false;
    /// `bodySeconds` is all the footage there is: coming out shorter is no surprise to report.
    bool allFootage = false;
    /// Camera moves around the hero: 0 none, 1 some shots, 2 most of them.
    int cameraAmount = 0;
    /// Effects over shots: 0 none, 1 a few of the hard hits, 2 more, of every kind.
    int effectAmount = 0;
};

struct AutoEditResult {
    Cut cut;             ///< Valid when `error` is empty. Keeps the id and name of `keepLockedFrom` if given.
    Time musicIn{};      ///< Where in the music the cut starts (a bar line).
    /// The timeline frame the music's drop falls on, where the fast montage
    /// starts; -1 when the music has no drop to follow.
    std::int64_t dropFrame = -1;
    std::string error;
    std::vector<std::string> notes;  ///< Things worth telling the user (footage reused, and so on).
};

/// Aims the 9:16, 1:1 and 4:5 crops of a clip at the action in its footage,
/// following the hero through the shot where the capture has one. The clip's
/// source, in-point, length, speed and ramp must already be set.
void aimCrops(Clip& clip, const analysis::FootageAnalysis& footage, Rate rate);

/// About how many seconds of footage an edit can use: what is neither still
/// nor dark nor marked never-use, or only the fights.
[[nodiscard]] double footageSeconds(const std::vector<AutoEditSource>& sources, bool fightsOnly);

[[nodiscard]] AutoEditResult autoEdit(const std::vector<AutoEditSource>& sources, const AutoEditOptions& options);

[[nodiscard]] const char* profileName(PacingProfile profile);
[[nodiscard]] double profileSeconds(PacingProfile profile);

}  // namespace tbr::editor
