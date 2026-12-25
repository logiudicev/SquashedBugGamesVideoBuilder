// The project: the single source of truth for an edit. The automatic editor
// writes it, the interface changes it, the renderer reads it, and it is what
// a .tbrproj file contains.
//
// Timeline positions and lengths are whole frames of the project frame rate.
// Positions inside a source file are exact ticks, because sources have their
// own (possibly variable) frame rates.
#pragma once

#include "core/OutputPreset.hpp"
#include "core/Time.hpp"

#include <string_view>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace tbr {

/// How a 16:9 capture is placed into an output of a different shape.
enum class FramingMode {
    Fill,     ///< Crop to fill the frame. `centerX/centerY` choose which part is kept.
    BlurFit,  ///< Whole picture centered over a blurred, darkened copy of itself.
    Fit,      ///< Whole picture centered over black.
};

/// A place set by hand for the crop at one frame of a clip. Between such
/// places the crop glides; with a followed subject, the places correct the path.
struct FramingKey {
    std::int64_t frame = 0;  ///< From the clip's first frame.
    double x = 0.5;          ///< The crop's center across the picture, 0 to 1.
    bool operator==(const FramingKey&) const = default;
};

struct Framing {
    FramingMode mode = FramingMode::Fill;
    double centerX = 0.5;  ///< 0 = left edge of the source, 1 = right edge.
    double centerY = 0.5;  ///< 0 = top, 1 = bottom.
    double zoom = 1.0;     ///< 1 = just fills (or fits); larger crops further in.
    /// Following a subject: where the crop is centered across the picture at
    /// every kFollowStep-th frame of the clip, from its first frame. Empty
    /// means the crop stays at centerX. Between the points the crop glides.
    std::vector<double> follow;
    static constexpr int kFollowStep = 6;
    static constexpr std::size_t kMaxFollowPoints = 4000;
    /// Places set by hand, in frame order (at most kMaxKeys). Without a
    /// followed path the crop pans from one to the next; with one, each moves
    /// the path to pass through it, the correction gliding between them.
    std::vector<FramingKey> keys;
    static constexpr std::size_t kMaxKeys = 64;
    /// The crop's center across the picture at a frame of the clip.
    [[nodiscard]] double centerXAt(std::int64_t frameInClip) const;
    /// Sets (or moves) the place at `frameInClip`, keeping the keys in order;
    /// one within `snap` frames of it is moved instead of adding another.
    void setKey(std::int64_t frameInClip, double x, std::int64_t snap = 0);
    bool operator==(const Framing&) const = default;
};

/// A followed path made steady the way a camera operator would: a critically
/// damped spring (no overshoot) run forward and back (no lag), whose speed
/// never exceeds `maxSpeed` picture widths per second. `stepSeconds` is the
/// time between points.
[[nodiscard]] std::vector<double> steadyFollow(const std::vector<double>& points, double stepSeconds, double maxSpeed = 0.6);

enum class ColorOverride { Auto, BT709, BT601 };
enum class RangeOverride { Auto, Limited, Full };

/// Strips to cut from the edges of a capture, as fractions of its width or
/// height. This is how a HUD that the game cannot hide is kept out of the
/// video: the remaining picture is enlarged to fill the frame.
struct EdgeTrim {
    double top = 0, bottom = 0, left = 0, right = 0;  ///< Each 0 to 0.35.
    [[nodiscard]] bool any() const { return top > 0 || bottom > 0 || left > 0 || right > 0; }
    bool operator==(const EdgeTrim&) const = default;
};

/// A rectangle of a capture to hide under a blur, as fractions of the frame
/// measured from its top-left corner. For interface elements that sit too far
/// in from the edge to trim away.
struct CoverRect {
    double x = 0, y = 0, width = 0, height = 0;
    bool operator==(const CoverRect&) const = default;
};
inline constexpr std::size_t kMaxCovers = 8;

/// A stretch of a capture marked by hand. Marks outrank the auto editor's own scores.
enum class MarkKind {
    Never,  ///< Keep out of every edit (a bug, a spoiler, a loading screen).
    Must,   ///< Put in the edit (a moment that has to be seen).
    Allow,  ///< May be used although the program skips it as still or dark; not forced in.
};
struct SourceMark {
    MarkKind kind = MarkKind::Never;
    Time in{};
    Time out{};
    bool operator==(const SourceMark&) const = default;
};
inline constexpr std::size_t kMaxSourceMarks = 64;

struct ProjectSource {
    std::string id;
    std::filesystem::path file;  ///< Absolute after loading.
    bool pixelArt = false;       ///< Scale with the pixel-sharp filter.
    double hudCrop = 1.0;        ///< 1.0 to 1.15: enlarge to push edge-of-screen interface out of frame.
    ColorOverride colorMatrix = ColorOverride::Auto;
    RangeOverride colorRange = RangeOverride::Auto;
    EdgeTrim trim;               ///< Edges to cut away (a HUD, for instance).
    std::vector<CoverRect> covers;  ///< Areas to blur out; at most kMaxCovers.
    std::vector<SourceMark> marks;  ///< Parts never to use or always to use; at most kMaxSourceMarks.
    /// Areas that are not action (a health bar, a timer, a kill feed): the
    /// automatic edit does not judge motion there. Still seen in the video. At most kMaxCovers.
    std::vector<CoverRect> ignore;
    bool operator==(const ProjectSource&) const = default;
};

/// How a clip arrives. The effect plays across the cut: its first half on
/// the end of the previous clip, its second half on the start of this one.
enum class TransitionType {
    Cut, WhipLeft, WhipRight, WhipUp, WhipDown, ZoomPunch, Flash, Glitch, DipToBlack,
    SlashWipe,  ///< A slanted band in the accent color slashes across the cut.
    Shake,      ///< The picture shakes as the new shot lands.
    RgbSplit,   ///< The color channels pull apart and snap back.
    HitStop,    ///< A white frame, then the new shot holds still for a moment before moving.
    ZoomThrough,  ///< The camera rushes into the old shot and out of the new one.
    ColorFlash,   ///< A flash in the brand's accent color.
    DipToWhite,   ///< Fades to white and back: softer and longer than a flash.
    Strobe,       ///< A few quick white flickers around the cut.
    Shutter,      ///< Black bars close from above and below, then open on the new shot.
    Blinds,       ///< Bands in the accent color sweep shut and open again.
    DropIn,       ///< The new shot drops in from above and bounces to rest.
    Impact,       ///< A hit: white flash, the colors split and the picture shakes.
    Spin,  ///< The camera rolls over, out of one shot and into the next.
    WarpSpeed,  ///< The picture streaks outward, as if at light speed.
    Pixelate,  ///< Breaks up into big square pixels and back, like an old console.
    Shockwave,  ///< The new shot lands with a ring that bends the picture as it spreads.
    TapeGlitch,  ///< A worn video tape: torn lines, bleeding colors, a rolling band.
    Swirl,  ///< The picture twists into a whirl and out of it again.
    SeamlessSlide,  ///< Slides sideways through mirrored copies, with no edge in sight.
    LightLeak,  ///< Warm light sweeps across, as on old film.
    Shatter,  ///< The old shot breaks into shards that fly apart; the new one snaps together.
    Splatter,  ///< Drops in the accent color burst over the picture and clear again.
    TvOff,  ///< The picture collapses to a bright line, as an old TV does, and opens on the new shot.
};
inline constexpr int kTransitionTypeCount = static_cast<int>(TransitionType::TvOff) + 1;
static_assert(kTransitionTypeCount <= 32, "a set of transitions is kept in 32 bits");

struct Transition {
    TransitionType type = TransitionType::Cut;
    std::int64_t frames = 0;  ///< Whole length across the cut; 0 for a plain cut.
    bool operator==(const Transition&) const = default;
};

/// The default length of each kind of transition, in seconds.
[[nodiscard]] double defaultTransitionSeconds(TransitionType type);
[[nodiscard]] const char* transitionLabel(TransitionType type);
/// One line on what it looks like, for tooltips.
[[nodiscard]] const char* transitionHint(TransitionType type);

/// The families of transitions the automatic edit picks from.
enum class TransitionStyle {
    Mixed,    ///< A bit of everything that suits a game trailer.
    Punchy,   ///< Whips, zooms, drops and hits: movement.
    Smooth,   ///< Dips, color flashes, shutters and blinds: no jolts.
    Glitchy,  ///< Glitches, color splits and strobes.
    Custom,   ///< The ones chosen by hand (EditChoices::transitionPick).
};
inline constexpr int kTransitionStyleCount = 5;
[[nodiscard]] const char* transitionStyleLabel(TransitionStyle style);
/// A set of transition types as bits (bit n is TransitionType n).
[[nodiscard]] constexpr std::uint32_t transitionBit(TransitionType type) { return 1u << static_cast<unsigned>(type); }
/// The types a style picks from, in a fixed order. For Custom, those in `pick`.
[[nodiscard]] std::vector<TransitionType> transitionPool(TransitionStyle style, std::uint32_t pick);
/// The default hand-picked set: the same as Mixed.
[[nodiscard]] std::uint32_t defaultTransitionPick();

/// A change of speed inside a clip: fast up to the key moment, slow motion
/// through it, then normal. See core/SpeedRamp.hpp.
struct SpeedRamp {
    bool enabled = false;
    std::int64_t slowAtFrame = 0;  ///< Middle of the slow section, in frames from the clip's start.
    std::int64_t slowFrames = 0;   ///< Length of the slow section on the timeline.
    double slowSpeed = 0.4;        ///< 0.1 to 1.
    double leadSpeed = 1.5;        ///< Speed before the slow section, 1 to 4.
    bool operator==(const SpeedRamp&) const = default;
};

/// An impact frame: on a hit the picture freezes for a moment, punched in,
/// shaken and flashed, then snaps forward at double speed until it has caught
/// up, so the shot ends where it would have. See core/SpeedRamp.hpp.
struct ImpactFrame {
    bool enabled = false;
    std::int64_t atFrame = 0;     ///< Where the picture freezes, in frames from the clip's start.
    std::int64_t holdFrames = 0;  ///< How long it holds (1 to 120). Cut short if the clip ends sooner.
    double strength = 1.0;        ///< Of the punch-in, shake and flash, 0.25 to 2.
    bool operator==(const ImpactFrame&) const = default;
};

/// What the camera does during a shot, on top of its framing. The program's
/// own camera moves inside the captured picture, around the hero (where the
/// shot is known to have one), in every output shape: widescreen too.
enum class CameraMove {
    Still,
    Follow,    ///< Stays close and glides along with the hero.
    PushIn,    ///< Closes in on the hero, slowly, all through the shot.
    PullOut,   ///< Starts close on the hero and opens up.
    SnapZoom,  ///< Snaps in on the hero as the blow lands.
    StepZoom,  ///< Closer in three quick steps.
    SweepIn,   ///< Starts beside the hero and sweeps onto them.
    Tilt,      ///< Leans slowly to one side while closing in.
    Handheld,  ///< Close, with the small sway of a camera held by hand.
};
inline constexpr int kCameraMoveCount = static_cast<int>(CameraMove::Handheld) + 1;
[[nodiscard]] const char* cameraMoveLabel(CameraMove move);
[[nodiscard]] const char* cameraMoveHint(CameraMove move);
struct Camera {
    CameraMove move = CameraMove::Still;
    double strength = 1.0;  ///< How far it goes, 0.25 to 2.
    bool operator==(const Camera&) const = default;
};

/// A look laid over one shot.
enum class ShotEffect {
    None,
    SpeedLines,  ///< Comic-book lines rushing toward the middle.
    RageEdges,   ///< The edges pulse in the accent color.
    Shockwave,   ///< A ring bends the picture where the blow lands.
    OldTape,     ///< A worn video tape.
    Comic,       ///< Printed dots and flat colors.
    OneColor,    ///< Black and white, but for what is near the accent color.
};
inline constexpr int kShotEffectCount = static_cast<int>(ShotEffect::OneColor) + 1;
[[nodiscard]] const char* shotEffectLabel(ShotEffect effect);
[[nodiscard]] const char* shotEffectHint(ShotEffect effect);
struct ShotLook {
    ShotEffect effect = ShotEffect::None;
    double strength = 1.0;  ///< 0.25 to 2.
    bool operator==(const ShotLook&) const = default;
};

struct Clip {
    std::string id;
    std::string source;              ///< A ProjectSource id.
    Time sourceIn{};                 ///< Where in the source the clip starts.
    std::int64_t timelineFrame = 0;  ///< First frame on the timeline.
    std::int64_t durationFrames = 0;
    double speed = 1.0;              ///< Source seconds per timeline second.
    double gameAudioGainDb = -12.0;  ///< The capture's own sound under the music.
    bool gameAudioMuted = false;
    /// The clip's own sound was heard until its speed or slow motion muted it
    /// (it cannot follow another speed), so it is given back when the clip
    /// plays at normal speed again. Never set by a mute the user chose.
    bool mutedForSpeed = false;
    bool locked = false;             ///< Kept as is when the automatic editor re-rolls.
    Transition transition;           ///< How this clip arrives from the one before.
    SpeedRamp ramp;                  ///< Optional slow motion inside the clip.
    ImpactFrame impact;              ///< Optional freeze on a hit inside the clip.
    Camera camera;                   ///< Optional camera move around the hero.
    ShotLook look;                   ///< Optional effect over the shot.
    /// Where the blow of this shot is heard, in frames from its start; -1
    /// when not known. With Project::gameHitsOnly the capture's own sound
    /// opens up around it and stays low elsewhere. It may lie past the
    /// clip's end, or before its start (see hitPlace), when a trim left it
    /// outside: the clip then stays low throughout, and the blow is found
    /// again if the clip is made to reach it.
    std::int64_t hitFrame = -1;
    /// Framing per output shape, keyed "16:9", "9:16", "1:1", "4:5". A shape
    /// without an entry uses the default: Fill, centered.
    std::map<std::string, Framing> framing;

    [[nodiscard]] std::int64_t endFrame() const { return timelineFrame + durationFrames; }
    [[nodiscard]] Framing framingFor(AspectClass aspect) const;
    bool operator==(const Clip&) const = default;
};

enum class OverlayKind {
    Text,
    StudioLogo,  ///< The studio's logo, small, at an anchor.
    GameLogo,    ///< The game's logo, small, at an anchor.
    StudioCard,  ///< The studio's logo filling the frame: the opening card.
    Picture,     ///< Any picture file of the user's, at an anchor.
    TitleCard,   ///< The game's logo (or title) slamming in large: opens a spotlight.
    CharacterCard,  ///< The spotlight's character reveal: portrait, name and subtitle.
    MoveName,    ///< A move's name as a lower third; `text` is the name. Scale above 1 for the big ones.
    ChapterCard, ///< A dev log chapter's title across the frame; `text` is the title.
    ProgressBar, ///< A thin bar along the bottom filling as the overlay runs, marked at the cut's chapters.
    Captions,    ///< A dev log's words as they are spoken, one phrase at a time, the word being said picked out.
    Notice,      ///< The brand's content notice and rating picture over black, before the studio card.
};

/// Where an overlay is pinned inside the title-safe area.
enum class Anchor { TopLeft, Top, TopRight, Left, Center, Right, BottomLeft, Bottom, BottomRight };

/// How a text overlay arrives. Auto picks by style: titles slam, callouts rise.
/// Glitch tears the words into place; Wipe uncovers them from left to right;
/// Letters brings them in one letter after another, each rising into place.
enum class TextAnimation { Auto, Fade, Slam, Rise, Glitch, Wipe, Letters };

/// Where a text or picture sits in one output shape, in place of its usual place.
struct OverlayPlacement {
    Anchor anchor = Anchor::Bottom;
    double scale = 1.0;
    bool operator==(const OverlayPlacement&) const = default;
};

struct Overlay {
    std::string id;
    OverlayKind kind = OverlayKind::Text;
    std::string text;                ///< For Text. '\n' starts a new line.
    std::filesystem::path file;      ///< For Picture: the image. Absolute after loading.
    std::string style = "callout";   ///< "title", "callout" or "small"; sizes and fonts come from the brand.
    Anchor anchor = Anchor::Bottom;
    double scale = 1.0;              ///< Multiplier on the style's size.
    TextAnimation animation = TextAnimation::Auto;
    std::int64_t timelineFrame = 0;
    std::int64_t durationFrames = 0;
    bool locked = false;
    /// By output shape ("9:16", "1:1", ...): its own position and size there,
    /// because a 16:9 layout does not always survive a 9:16 frame.
    std::map<std::string, OverlayPlacement> perShape;
    [[nodiscard]] std::int64_t endFrame() const { return timelineFrame + durationFrames; }
    /// This overlay as it is placed in `aspect`: with that shape's own position and size, if it has them.
    [[nodiscard]] Overlay placedFor(AspectClass aspect) const;
    bool operator==(const Overlay&) const = default;
};

enum class SfxKind {
    Whoosh,  ///< Centered on its frame: for whip pans and zoom punches.
    Impact,  ///< Starts on its frame: for flashes, title slams and hard hits.
    Riser,   ///< Ends on its frame: builds into a drop or the end card.
};

/// How an effect moves between the speakers. Automatic picks by the effect
/// itself, so the same edit always sounds the same.
enum class SfxMotion {
    Auto,
    LeftToRight,  ///< Travels across, as the picture does in a whip pan to the right.
    RightToLeft,
    Outward,      ///< Opens from the middle to both sides: a zoom, a riser.
    Center,       ///< Stays in the middle.
};

/// The sound that goes with a transition, and how loud (dB), when one does:
/// a whoosh for movement, an impact for flashes and hits.
/// The place of a clip's blow in frames from the clip's start, negative when
/// it lies before the start; nothing when Clip::hitFrame says it is not
/// known. (-1 means not known, so a blow k frames before the start is kept
/// as -1 - k.)
[[nodiscard]] inline std::optional<std::int64_t> hitPlace(std::int64_t hitFrame) {
    if (hitFrame == -1) return std::nullopt;
    return hitFrame >= 0 ? hitFrame : hitFrame + 1;
}
/// Clip::hitFrame for a blow at `place` frames from the clip's start.
[[nodiscard]] inline std::int64_t hitFrameAt(std::int64_t place) {
    constexpr std::int64_t kFarthest = 5'000'000;  // within what a project file may hold
    place = place < -kFarthest ? -kFarthest : place > kFarthest ? kFarthest : place;
    return place >= 0 ? place : place - 1;
}

/// Level of the impact that lands with an impact frame.
inline constexpr double kImpactFrameGainDb = -4.0;

struct TransitionSound {
    SfxKind kind;
    double gainDb;
    SfxMotion motion = SfxMotion::Auto;  ///< Follows the picture's own movement.
};
[[nodiscard]] std::optional<TransitionSound> transitionSound(TransitionType type);

struct SoundEffect {
    std::string id;
    SfxKind kind = SfxKind::Impact;
    std::int64_t timelineFrame = 0;  ///< The moment the effect is aimed at (see SfxKind).
    double gainDb = 0.0;
    bool locked = false;
    SfxMotion motion = SfxMotion::Auto;  ///< How it moves between the speakers.
    bool operator==(const SoundEffect&) const = default;
};

/// A recorded sound to use for one kind of effect in place of the built-in
/// one. Several of a kind are rotated through.
struct ProjectSound {
    SfxKind kind = SfxKind::Impact;
    std::filesystem::path file;  ///< Absolute after loading.
    bool operator==(const ProjectSound&) const = default;
};
inline constexpr std::size_t kMaxProjectSounds = 64;

/// "Whoosh", "Impact" or "Riser".
[[nodiscard]] const char* sfxKindLabel(SfxKind kind);
/// "whoosh", "impact" or "riser": the name used in files and on the command line.
[[nodiscard]] const char* sfxKindName(SfxKind kind);
/// The kind with that name (see sfxKindName), if there is one.
[[nodiscard]] std::optional<SfxKind> sfxKindFromName(std::string_view name);

/// Parts of the sound track that are silenced, in the preview and in exports.
struct MixMutes {
    bool music = false;
    bool gameSound = false;
    bool effects = false;
    bool sounds = false;  ///< The user's own sounds on the timeline.
    [[nodiscard]] bool any() const { return music || gameSound || effects || sounds; }
    bool operator==(const MixMutes&) const = default;
};

/// Any sound file placed on the timeline: a voice-over, a stinger, a one-off
/// effect, or (in a dev log) a stretch of the recording's voice. It plays at
/// normal speed from `sourceIn`.
struct AudioClip {
    std::string id;
    std::filesystem::path file;      ///< Absolute after loading.
    std::int64_t timelineFrame = 0;
    std::int64_t durationFrames = 0; ///< How much of the file is played.
    Time sourceIn{};                 ///< Where in the file it starts.
    double gainDb = 0.0;
    bool duckMusic = true;           ///< Lower the music while it plays (for speech).
    double duckDb = 6.0;             ///< How far the music drops while it is heard, 0 to 40.
    [[nodiscard]] std::int64_t endFrame() const { return timelineFrame + durationFrames; }
    bool operator==(const AudioClip&) const = default;
};
inline constexpr std::size_t kMaxAudioClips = 4000;

struct EndCard {
    bool enabled = true;
    std::int64_t durationFrames = 210;       ///< 3.5 s at 60 fps.
    int callToAction = -1;                   ///< Index into the brand's list; -1 uses the brand default.
    bool operator==(const EndCard&) const = default;
};

/// A named point in the video, for YouTube's chapters ("0:42 Rising Slash").
struct Chapter {
    std::string title;
    std::int64_t frame = 0;  ///< Where it starts on the timeline.
    bool operator==(const Chapter&) const = default;
};
inline constexpr std::size_t kMaxChapters = 100;

/// One stretch of one song in the joined music. Songs are joined on bar
/// lines: each piece ends where a bar of its song ends, and the next piece
/// starts there on a downbeat of its own song. Over Project::musicCrossfadeSeconds
/// the incoming song fades in on what leads up to that downbeat, and the
/// outgoing one fades out after it.
struct MusicPiece {
    std::size_t track = 0;  ///< 0 is Project::music, 1 the first of Project::moreMusic, ...
    Time sourceIn{};        ///< Where in the song the piece starts.
    Time at{};              ///< Where it starts in the joined music (Project::musicIn is in the same time).
    Time length{};          ///< How long it plays before the next piece takes over (the crossfade is extra).
    [[nodiscard]] Time end() const { return at + length; }
    bool operator==(const MusicPiece&) const = default;
};
inline constexpr std::size_t kMaxMoreMusic = 16;
inline constexpr std::size_t kMaxMusicPieces = 16384;

/// What each cut of a project has its own of, so a 60 s trailer and a 15 s
/// loop of the same footage can each start the music where it suits them:
/// where the music starts, how the songs are joined, the version of the
/// automatic edit, and the kind and length of edit it is. With one cut the
/// project's own fields (Project::musicIn...) are used and this is ignored.
struct CutTiming {
    Time musicIn{};
    std::vector<MusicPiece> musicPlan;
    std::uint64_t seed = 1;
    int kind = 1;           ///< As EditChoices::kind.
    double seconds = 0.0;   ///< As EditChoices::seconds.
    int opening = 0;        ///< As EditChoices::opening.
    bool operator==(const CutTiming&) const = default;
};
inline constexpr std::size_t kMaxCuts = 16;

/// One edit. A project can hold several (a 60 s trailer, a 15 s loop, ...).
struct Cut {
    std::string id;
    std::string name;
    std::vector<Clip> clips;        ///< Sorted by timelineFrame; never overlapping.
    std::vector<Overlay> overlays;
    std::vector<SoundEffect> soundEffects;
    std::vector<AudioClip> audioClips;  ///< The user's own sounds on the timeline; may overlap.
    EndCard endCard;
    std::vector<Chapter> chapters;  ///< Ascending by frame; made with a spotlight; may be empty.
    /// Shots were changed, moved or taken out by hand since the edit was made:
    /// it is not made again without being asked.
    bool handEdited = false;
    CutTiming timing;               ///< Used when the project has more than one cut; left empty with one.

    /// Frames of clips, i.e. where the end card starts.
    [[nodiscard]] std::int64_t bodyFrames() const;
    /// Whole length including the end card.
    [[nodiscard]] std::int64_t totalFrames() const;
    /// The clip showing at `frame`, or nullptr (a gap, or the end card).
    [[nodiscard]] const Clip* clipAt(std::int64_t frame) const;
    bool operator==(const Cut&) const = default;
};

/// As a length: no limit. The edit runs for as long as there is footage to show.
inline constexpr double kNoLimit = -1.0;
/// The longest length that can be asked for, in seconds: a project holds a day.
inline constexpr double kLongestEdit = 23.0 * 3600.0;
[[nodiscard]] constexpr bool validEditSeconds(double seconds) { return seconds == kNoLimit || (seconds >= 0.0 && seconds <= kLongestEdit); }

/// How the automatic edit is made for this project. Kept in the project, so
/// a tempo set for one song never follows the user into the next project.
struct EditChoices {
    int kind = 1;            ///< 0 teaser, 1 trailer, 2 loop.
    double seconds = 0.0;    ///< Length of the edit; 0 = the usual for its kind, kNoLimit = as long as the footage lasts.
    int ignoreHud = 0;       ///< 0 nothing, 1 bars at top and bottom, 2 the four corners.
    double bpm = 0.0;        ///< 0 = found from the music.
    int barShift = 0;        ///< Bars start this many beats later (0 to 3).
    bool studioCard = true;  ///< Open with the studio card.
    bool hideHud = true;     ///< Find the game's fixed interface and trim or blur it.
    bool notice = true;      ///< Open with the brand's content notice, when it has one.
    /// How many cuts get a transition effect: 0 none (hard cuts only), 1 a
    /// few (where a new section starts), 2 some, 3 lots.
    int transitions = 1;
    int transitionStyle = 0;  ///< A TransitionStyle.
    std::uint32_t transitionPick = defaultTransitionPick();  ///< For the Custom style.
    double transitionLength = 1.0;  ///< Times each one's usual length, 0.5 to 2.
    bool transitionSounds = true;   ///< A whoosh or an impact with each transition.
    /// The biggest moment of the edit (where the fast montage starts) gets a
    /// transition of its own, chosen from the style, whatever the amount.
    bool transitionAtDrop = true;
    /// Impact frames (a freeze, punch-in and flash on the hardest hits):
    /// 0 none, 1 a few, 2 more.
    int impacts = 1;
    /// Where the music's big moment (its drop) is, in seconds of the music's
    /// own time, when placed by hand; below zero, the program finds it. The
    /// fast montage of a trailer or teaser starts there.
    double drop = -1.0;
    /// The hook: teasers and loops open on the strongest moment of all the
    /// footage, since a short video is kept or swiped away in two seconds.
    bool hook = true;
    /// Words shown large over the first two seconds of a hooked edit; may be empty.
    std::string hookText = {};
    /// Which moment the hook opens on: 0 the strongest, 1 the second, 2 the
    /// third. Each cut keeps its own (see CutTiming), so the same edit can
    /// be made with three openings and compared.
    int opening = 0;
    /// Only shots of fights: running and standing about are left out, and the
    /// edit is made shorter when there is not enough fighting for its length.
    bool fightsOnly = false;
    /// With several songs in a trailer, how long each plays before the next
    /// takes over: -1 shares the video evenly between them, 0 plays each to
    /// its end, more is that many seconds.
    double songSeconds = -1.0;
    int camera = 1;   ///< Camera moves around the hero: 0 none, 1 some, 2 most shots.
    int effects = 1;  ///< Effects over shots: 0 none, 1 a few, on hard hits, 2 more, of every kind.
    bool operator==(const EditChoices&) const = default;
};


/// The "now playing" credit shown in a corner near the start, music-video style.
struct MusicCredit {
    bool show = true;        ///< Only shown when there is a title or an artist.
    std::string title;       ///< Song title.
    std::string artist;
    std::string album;
    [[nodiscard]] bool visible() const { return show && (!title.empty() || !artist.empty()); }
    bool operator==(const MusicCredit&) const = default;
};

/// What kind of video a project makes.
enum class ProjectMode {
    Trailer,    ///< Shots picked automatically from all the footage.
    Spotlight,  ///< One character's moves, in order, from clips marked by hand.
    DevLog,     ///< A narrated recording with chapters and cut-aways.
};
[[nodiscard]] const char* projectModeLabel(ProjectMode mode);

/// A web address to send viewers to: a store page, a channel, a link page.
struct Link {
    std::string label;  ///< What scanning or clicking gets you: "Wishlist on Steam".
    std::string url;
    bool qr = true;     ///< Shown as a QR code on the end card (not in 9:16, which shows the address).
    bool operator==(const Link&) const = default;
};
inline constexpr std::size_t kMaxLinks = 8;

/// How the spotlight's character is introduced.
enum class RevealStyle {
    Slash,   ///< A diagonal band wipes across; the portrait slides in along it.
    Strip,   ///< A horizontal strip opens across the frame with the portrait inside.
    Freeze,  ///< The picture freezes and loses its color; portrait and name appear over it.
    Torn,    ///< The screen tears away to show the portrait.
};
[[nodiscard]] const char* revealStyleLabel(RevealStyle style);

/// How hard a spotlight hits: which effects it uses and how often.
enum class Intensity {
    Calm,    ///< Clean flashes and zooms between moves; nothing inside them.
    Punchy,  ///< Slashes, whips, hit-stops between moves.
    Wild,    ///< All of that, harder, and shakes and color splits on the bar lines inside moves too.
};
/// The overall look: a color grade, how the words arrive.
enum class SpotlightLook {
    Clean,   ///< The game's own colors; names rise into place.
    Metal,   ///< Darker, colder, less color; names slam in.
    Arcade,  ///< Stronger color; names glitch in.
};

/// One appearance of a move: a stretch of a source.
struct MoveInstance {
    std::string source;  ///< A ProjectSource id.
    Time in{};           ///< Start in the source.
    Time out{};          ///< End in the source; after `in`.
    [[nodiscard]] Time length() const { return out - in; }
    bool operator==(const MoveInstance&) const = default;
};
inline constexpr std::size_t kMaxInstances = 200;

/// A named move of the character, shown by all of its instances in turn.
struct Move {
    std::string id;
    std::string name;
    /// Cuts per bar for this move: 0.5, 1, 2 or 4; 0 uses the video's.
    double cutSpeed = 0.0;
    std::vector<MoveInstance> instances;
    bool operator==(const Move&) const = default;
};
inline constexpr std::size_t kMaxMoves = 64;

/// The cut speeds a spotlight offers: shots of two bars, one bar, two beats, one beat.
[[nodiscard]] bool validCutSpeed(double speed);
/// Beats per shot at a cut speed (8, 4, 2 or 1).
[[nodiscard]] int beatsPerShotAt(double speed);

/// A character spotlight: what it shows and how.
struct Spotlight {
    std::string character;           ///< The name, as shown.
    std::string subtitle;            ///< An optional line under it: a style, a role.
    std::filesystem::path portrait;  ///< A PNG cut-out (or any picture). Absolute after loading.
    double portraitOpacity = 0.85;   ///< 0.2 to 1.
    RevealStyle reveal = RevealStyle::Slash;
    bool beatSync = true;            ///< Cuts on the music's beats; off: cuts where instances begin and end.
    double cutSpeed = 1.0;           ///< See validCutSpeed.
    bool coldOpen = true;            ///< Open on the strongest moment, before the title.
    Intensity intensity = Intensity::Punchy;
    SpotlightLook look = SpotlightLook::Clean;
    double endCardSeconds = 8.0;     ///< 1 to 30; 7 or more gives viewers time to scan a QR code.
    std::vector<Move> moves;
    bool operator==(const Spotlight&) const = default;
};

/// A chapter of a dev log, in the recording's own time.
struct DevLogChapter {
    std::string title;
    Time at{};
    bool operator==(const DevLogChapter&) const = default;
};

/// A word of the recording as it is spoken, for captions; times in the recording.
struct CaptionWord {
    std::string text;
    Time in{}, out{};
    bool operator==(const CaptionWord&) const = default;
};
inline constexpr std::size_t kMaxCaptionWords = 50000;

/// A dev log: a narrated recording made more engaging. The voice stays the
/// main sound; the builder adds a hook, chapter cards, gameplay cut-aways,
/// zooms, a music bed under the voice, a progress bar and the end card. Every
/// option can be turned off, which gives back the recording as it was.
struct DevLog {
    std::string recording;               ///< A source id: the talking or narrated video.
    std::vector<std::string> cutaways;   ///< Source ids for cut-aways; empty uses every other source.
    std::vector<DevLogChapter> chapters; ///< Ascending; a first one at 0 is added if missing.
    Time hookIn{}, hookOut{};            ///< The opening moment; both 0 picks the liveliest few seconds.
    std::string episode;                 ///< "Devlog #12": on the title card and as a lower third.
    bool hook = true;
    bool titleCard = true;
    bool trimSilences = true;
    double silenceSeconds = 0.8;         ///< Pauses longer than this are cut, 0.3 to 5.
    bool zoomPunches = true;
    bool useCutaways = true;
    bool musicBed = true;
    double musicDuckDb = 18.0;           ///< How far the music sits under the voice, 6 to 40.
    bool chapterCards = true;
    bool progressBar = true;
    bool episodeLowerThird = true;
    bool captions = false;               ///< Word-by-word captions (needs the speech model).
    std::vector<CaptionWord> words;      ///< The recording's words, from the speech model; editable.
    std::filesystem::path wordsFrom;     ///< The recording the words were heard in (absolute after loading).
    double endCardSeconds = 8.0;         ///< 1 to 30.
    bool operator==(const DevLog&) const = default;
};
inline constexpr std::size_t kMaxDevLogChapters = 100;

struct Project {
    static constexpr int kSchemaVersion = 2;

    std::string name = "Untitled";
    ProjectMode mode = ProjectMode::Trailer;
    Rate frameRate = rates::fps60;
    std::uint64_t seed = 1;
    std::filesystem::path music;     ///< May be empty.
    /// Songs that follow the first, in order; the last one loops for as long
    /// as the video needs. Empty: the one song (which also loops if the
    /// video is longer).
    std::vector<std::filesystem::path> moreMusic;
    /// What is said about each of `moreMusic`, in the same order. What is left
    /// blank is filled in by creditFor(); `show` is musicCredit's for all.
    std::vector<MusicCredit> moreCredits;
    double musicCrossfadeSeconds = 0.5;  ///< Where songs join, 0 to 4.
    /// How the songs are joined, made by the automatic editor. Empty: the
    /// first song plays from its start, as it is.
    std::vector<MusicPiece> musicPlan;
    double musicGainDb = 0.0;
    /// Overall levels on top of each clip's and each effect's own: the game's
    /// sound from the captures, and the trailer effects (whooshes, impacts).
    double gameSoundGainDb = 0.0;
    double effectsGainDb = 0.0;
    double soundsGainDb = 0.0;       ///< The user's own sounds on the timeline.
    MixMutes muted;
    /// Of the captures' own sound, bring out the blows and keep the rest low:
    /// most captures carry the game's music, which would fight the trailer's.
    bool gameHitsOnly = true;
    Time musicIn{};                  ///< Where in the track the edit starts.
    MusicCredit musicCredit;
    /// The large words on its thumbnails; empty: from the brand's callouts.
    std::string thumbnailWords;
    std::string clickbaitWords;      ///< Those on the clickbait ones; empty: a line of the program's own.
    EditChoices edit;
    std::vector<ProjectSource> sources;
    std::vector<ProjectSound> sounds;  ///< The user's own effect sounds; may be empty.
    std::vector<Cut> cuts;
    std::vector<Link> links;           ///< For the end card; any mode.
    Spotlight spotlight;               ///< Used when mode is Spotlight.
    DevLog devlog;                     ///< Used when mode is DevLog.
    /// This project's own brand values over the global brand profile (a
    /// game's title, colors, notice...): JSON text in the profile's format,
    /// file paths absolute in memory. Empty: the profile as it is.
    std::string brandOverrides;

    [[nodiscard]] const ProjectSource* findSource(const std::string& id) const;
    [[nodiscard]] const Cut* findCut(const std::string& id) const;
    /// The project's fields that each cut has its own of.
    [[nodiscard]] CutTiming timing() const;
    /// Sets the project's fields from a cut's own (musicIn, musicPlan, seed, edit kind, length and opening).
    void useTiming(const CutTiming& timing);
    /// What `cut` uses: its own timing when the project has several cuts, the project's otherwise.
    [[nodiscard]] CutTiming timingOf(const Cut& cut) const { return cuts.size() > 1 ? cut.timing : timing(); }
    bool operator==(const Project&) const = default;
};

struct ProjectLoadResult {
    std::optional<Project> project;
    std::string error;
    [[nodiscard]] bool ok() const { return project.has_value(); }
};

/// Parses and validates. Relative file paths are resolved against `baseDir`.
[[nodiscard]] ProjectLoadResult parseProject(std::string_view json, const std::filesystem::path& baseDir);
[[nodiscard]] ProjectLoadResult loadProject(const std::filesystem::path& file);

/// Checks the rules a hand-edited or generated project must obey. Returns an
/// empty string when valid, otherwise the first problem found.
[[nodiscard]] std::string validateProject(const Project& project);

/// Serializes with file paths relative to `baseDir` where possible.
[[nodiscard]] std::string projectToJson(const Project& project, const std::filesystem::path& baseDir);

/// Writes atomically (temporary file, then rename). Returns an error or nothing.
[[nodiscard]] std::optional<std::string> saveProject(const Project& project, const std::filesystem::path& file);

[[nodiscard]] std::string aspectKey(AspectClass aspect);

/// A song title guessed from a music file's name: the name without its
/// extension, up to the first " - " ("Song - Rev2 - v2.mp3" gives "Song").
[[nodiscard]] std::string songTitleFromFile(const std::filesystem::path& file);

/// The credit of song `track` (0 is Project::music). A later song without a
/// title is called by its file name; without an artist or album it has the first song's.
[[nodiscard]] MusicCredit creditFor(const Project& project, std::size_t track);

/// When a song's credit is on screen, in frames of the video.
struct CreditTime {
    std::size_t track = 0;
    std::int64_t start = 0;
    std::int64_t frames = 0;
    bool operator==(const CreditTime&) const = default;
};

/// Every song is credited once, when it is first heard: the one the video
/// starts with after the opening cards (`openingEnd`), the others as they take
/// over. Songs that change quickly wait for one another, so that each credit
/// can be read. Nothing runs past `bodyFrames`.
[[nodiscard]] std::vector<CreditTime> creditTimes(const std::vector<MusicPiece>& plan, Time musicIn, Rate rate, std::int64_t openingEnd,
                                                  std::int64_t bodyFrames);

}  // namespace tbr
