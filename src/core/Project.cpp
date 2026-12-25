#include "core/Project.hpp"
#include "core/SafeFile.hpp"

#include "core/BrandConfig.hpp"
#include "core/JsonRead.hpp"
#include "core/PathText.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <set>
#include <sstream>
#include <system_error>
#include <utility>

namespace tbr {
namespace {

namespace fs = std::filesystem;
using json::Node;
using OrderedJson = nlohmann::ordered_json;

// A day of 60 fps video; anything larger is a mistake, and keeps arithmetic far from overflow.
constexpr std::int64_t kMaxFrames = 60LL * 60 * 60 * 24;
constexpr std::int64_t kMaxTicks = kTicksPerSecond * 60 * 60 * 24;

template <typename Enum>
struct Name {
    Enum value;
    const char* text;
};

constexpr Name<FramingMode> kFramingModes[] = {
    {FramingMode::Fill, "fill"}, {FramingMode::BlurFit, "blur_fit"}, {FramingMode::Fit, "fit"}};
constexpr Name<MarkKind> kMarkKinds[] = {{MarkKind::Never, "never"}, {MarkKind::Must, "must"}, {MarkKind::Allow, "allow"}};
constexpr Name<ColorOverride> kColorOverrides[] = {
    {ColorOverride::Auto, "auto"}, {ColorOverride::BT709, "bt709"}, {ColorOverride::BT601, "bt601"}};
constexpr Name<RangeOverride> kRangeOverrides[] = {
    {RangeOverride::Auto, "auto"}, {RangeOverride::Limited, "limited"}, {RangeOverride::Full, "full"}};
constexpr Name<OverlayKind> kOverlayKinds[] = {
    {OverlayKind::Text, "text"}, {OverlayKind::StudioLogo, "studio_logo"}, {OverlayKind::GameLogo, "game_logo"},
    {OverlayKind::StudioCard, "studio_card"}, {OverlayKind::Picture, "picture"}, {OverlayKind::TitleCard, "title_card"},
    {OverlayKind::CharacterCard, "character_card"}, {OverlayKind::MoveName, "move_name"}, {OverlayKind::ChapterCard, "chapter_card"},
    {OverlayKind::ProgressBar, "progress_bar"}, {OverlayKind::Captions, "captions"}, {OverlayKind::Notice, "notice"}};
constexpr Name<ProjectMode> kModes[] = {{ProjectMode::Trailer, "trailer"}, {ProjectMode::Spotlight, "spotlight"}, {ProjectMode::DevLog, "devlog"}};
constexpr Name<RevealStyle> kReveals[] = {
    {RevealStyle::Slash, "slash"}, {RevealStyle::Strip, "strip"}, {RevealStyle::Freeze, "freeze"}, {RevealStyle::Torn, "torn"}};
constexpr Name<Intensity> kIntensities[] = {{Intensity::Calm, "calm"}, {Intensity::Punchy, "punchy"}, {Intensity::Wild, "wild"}};
constexpr Name<SpotlightLook> kLooks[] = {{SpotlightLook::Clean, "clean"}, {SpotlightLook::Metal, "metal"}, {SpotlightLook::Arcade, "arcade"}};
constexpr Name<Anchor> kAnchors[] = {
    {Anchor::TopLeft, "top_left"},       {Anchor::Top, "top"},       {Anchor::TopRight, "top_right"},
    {Anchor::Left, "left"},              {Anchor::Center, "center"}, {Anchor::Right, "right"},
    {Anchor::BottomLeft, "bottom_left"}, {Anchor::Bottom, "bottom"}, {Anchor::BottomRight, "bottom_right"}};
constexpr Name<TransitionType> kTransitions[] = {
    {TransitionType::Cut, "cut"},           {TransitionType::WhipLeft, "whip_left"},   {TransitionType::WhipRight, "whip_right"},
    {TransitionType::WhipUp, "whip_up"},    {TransitionType::WhipDown, "whip_down"},   {TransitionType::ZoomPunch, "zoom_punch"},
    {TransitionType::Flash, "flash"},       {TransitionType::Glitch, "glitch"},        {TransitionType::DipToBlack, "dip_to_black"},
    {TransitionType::SlashWipe, "slash_wipe"}, {TransitionType::Shake, "shake"},       {TransitionType::RgbSplit, "rgb_split"},
    {TransitionType::HitStop, "hit_stop"}, {TransitionType::ZoomThrough, "zoom_through"}, {TransitionType::ColorFlash, "color_flash"},
    {TransitionType::DipToWhite, "dip_to_white"}, {TransitionType::Strobe, "strobe"}, {TransitionType::Shutter, "shutter"},
    {TransitionType::Blinds, "blinds"}, {TransitionType::DropIn, "drop_in"}, {TransitionType::Impact, "impact"},
    {TransitionType::Spin, "spin"},
    {TransitionType::WarpSpeed, "warp_speed"},
    {TransitionType::Pixelate, "pixelate"},
    {TransitionType::Shockwave, "shockwave"},
    {TransitionType::TapeGlitch, "tape_glitch"},
    {TransitionType::Swirl, "swirl"},
    {TransitionType::SeamlessSlide, "seamless_slide"},
    {TransitionType::LightLeak, "light_leak"},
    {TransitionType::Shatter, "shatter"},
    {TransitionType::Splatter, "splatter"},
    {TransitionType::TvOff, "tv_off"}};
static_assert(std::size(kTransitions) == kTransitionTypeCount, "every transition needs a name in the file");
constexpr Name<CameraMove> kCameraMoves[] = {{CameraMove::Still, "still"}, {CameraMove::Follow, "follow"}, {CameraMove::PushIn, "push_in"}, {CameraMove::PullOut, "pull_out"}, {CameraMove::SnapZoom, "snap_zoom"}, {CameraMove::StepZoom, "step_zoom"}, {CameraMove::SweepIn, "sweep_in"}, {CameraMove::Tilt, "tilt"}, {CameraMove::Handheld, "handheld"}};
static_assert(std::size(kCameraMoves) == kCameraMoveCount);
constexpr Name<ShotEffect> kShotEffects[] = {{ShotEffect::None, "none"}, {ShotEffect::SpeedLines, "speed_lines"}, {ShotEffect::RageEdges, "rage_edges"}, {ShotEffect::Shockwave, "shockwave"}, {ShotEffect::OldTape, "old_tape"}, {ShotEffect::Comic, "comic"}, {ShotEffect::OneColor, "one_color"}};
static_assert(std::size(kShotEffects) == kShotEffectCount);
constexpr Name<TransitionStyle> kTransitionStyles[] = {{TransitionStyle::Mixed, "mixed"},     {TransitionStyle::Punchy, "punchy"},
                                                       {TransitionStyle::Smooth, "smooth"},   {TransitionStyle::Glitchy, "glitchy"},
                                                       {TransitionStyle::Custom, "custom"}};
constexpr Name<SfxKind> kSfxKinds[] = {{SfxKind::Whoosh, "whoosh"}, {SfxKind::Impact, "impact"}, {SfxKind::Riser, "riser"}};
constexpr Name<SfxMotion> kSfxMotions[] = {{SfxMotion::Auto, "auto"}, {SfxMotion::LeftToRight, "left_to_right"}, {SfxMotion::RightToLeft, "right_to_left"},
                                            {SfxMotion::Outward, "outward"}, {SfxMotion::Center, "center"}};
constexpr Name<TextAnimation> kTextAnimations[] = {
    {TextAnimation::Auto, "auto"}, {TextAnimation::Fade, "fade"}, {TextAnimation::Slam, "slam"}, {TextAnimation::Rise, "rise"},
    {TextAnimation::Glitch, "glitch"}, {TextAnimation::Wipe, "wipe"},
    {TextAnimation::Letters, "letters"}};
constexpr const char* kAspectKeys[] = {"16:9", "9:16", "1:1", "4:5"};
constexpr const char* kStyles[] = {"title", "callout", "small"};

template <typename Enum, std::size_t N>
const char* toText(const Name<Enum> (&names)[N], Enum value) {
    for (const auto& name : names) {
        if (name.value == value) return name.text;
    }
    return names[0].text;
}

template <typename Enum, std::size_t N>
Enum readEnum(const Node& node, const char* key, const Name<Enum> (&names)[N], Enum fallback) {
    if (!node.has(key)) return fallback;
    const std::string text = node.string(key);
    std::string choices;
    for (const auto& name : names) {
        if (text == name.text) return name.value;
        choices += (choices.empty() ? "" : ", ") + std::string(name.text);
    }
    node.at(key).fail("is \"" + text + "\"; expected one of: " + choices);
}

fs::path resolvePath(const std::string& text, const fs::path& baseDir) {
    if (text.empty()) return {};
    fs::path path = pathFromUtf8(text);
    if (path.is_relative()) path = baseDir / path;
    return path.lexically_normal();
}

std::string relativeTo(const fs::path& path, const fs::path& baseDir) {
    if (path.empty()) return {};
    // By name alone, as resolvePath joins them again: following a linked
    // folder here would lead somewhere else on the way back.
    const fs::path relative = path.lexically_normal().lexically_relative(baseDir.lexically_normal());
    return pathToUtf8(relative.empty() ? path : relative);
}

std::string readId(const Node& node) {
    const std::string id = node.string("id");
    if (id.empty()) node.at("id").fail("must not be empty");
    return id;
}

Framing readFraming(const Node& node) {
    node.requireObject();
    Framing framing;
    framing.mode = readEnum(node, "mode", kFramingModes, FramingMode::Fill);
    framing.centerX = node.number("center_x", 0.0, 1.0, 0.5);
    framing.centerY = node.number("center_y", 0.0, 1.0, 0.5);
    framing.zoom = node.number("zoom", 1.0, 8.0, 1.0);
    if (node.has("follow_x")) {
        const Node points = node.at("follow_x");
        if (!points.raw().is_array()) points.fail("must be a list of numbers");
        for (const auto& point : points.raw()) {
            if (!point.is_number()) points.fail("must be a list of numbers");
            framing.follow.push_back(point.get<double>());
        }
    }
    if (node.has("keys")) {
        const Node keys = node.at("keys");
        if (!keys.raw().is_array()) keys.fail("must be a list of [frame, x] pairs");
        for (const auto& key : keys.raw()) {
            if (!key.is_array() || key.size() != 2 || !key[0].is_number_integer() || !key[1].is_number()) keys.fail("must be a list of [frame, x] pairs");
            framing.keys.push_back({key[0].get<std::int64_t>(), key[1].get<double>()});
        }
    }
    return framing;
}

Clip readClip(const Node& node, bool speedMutes) {
    node.requireObject();
    Clip clip;
    clip.id = readId(node);
    clip.source = node.string("source");
    clip.sourceIn = Time{node.integer("source_in_ticks", 0, kMaxTicks, 0)};
    clip.timelineFrame = node.integer("timeline_frame", 0, kMaxFrames);
    clip.durationFrames = node.integer("duration_frames", 1, kMaxFrames);
    clip.speed = node.number("speed", 0.1, 8.0, 1.0);
    clip.gameAudioGainDb = node.clamped("game_audio_gain_db", -96.0, 24.0, -12.0);
    clip.gameAudioMuted = node.boolean("game_audio_muted", false);
    clip.locked = node.boolean("locked", false);
    if (node.has("transition")) {
        const Node transition = node.at("transition");
        transition.requireObject();
        clip.transition.type = readEnum(transition, "type", kTransitions, TransitionType::Cut);
        clip.transition.frames = transition.integer("frames", 0, 240, 0);
    }
    if (node.has("ramp")) {
        const Node ramp = node.at("ramp");
        ramp.requireObject();
        clip.ramp.enabled = ramp.boolean("enabled", false);
        clip.ramp.slowAtFrame = ramp.integer("slow_at_frame", 0, kMaxFrames, 0);
        clip.ramp.slowFrames = ramp.integer("slow_frames", 0, kMaxFrames, 0);
        clip.ramp.slowSpeed = ramp.number("slow_speed", 0.1, 1.0, 0.4);
        clip.ramp.leadSpeed = ramp.number("lead_speed", 1.0, 4.0, 1.5);
    }
    clip.hitFrame = node.integer("hit_frame", -kMaxFrames, kMaxFrames, -1);
    // (Before 0.8.1 slow motion muted a clip without a note of it: taken as the reason for such a mute.)
    // (Not in a dev log, where every picture is muted because the voice is a sound of its own.)
    clip.mutedForSpeed = clip.gameAudioMuted && node.boolean("muted_for_speed", speedMutes && clip.ramp.enabled);
    if (node.has("impact")) {
        const Node impact = node.at("impact");
        impact.requireObject();
        clip.impact.enabled = true;
        clip.impact.atFrame = impact.integer("at_frame", 0, kMaxFrames, 0);
        clip.impact.holdFrames = impact.integer("hold_frames", 1, 120, 8);
        clip.impact.strength = impact.number("strength", 0.25, 2.0, 1.0);
    }
    if (node.has("camera")) {
        const Node camera = node.at("camera");
        camera.requireObject();
        clip.camera = {readEnum(camera, "move", kCameraMoves, CameraMove::Still), camera.number("strength", 0.25, 2.0, 1.0)};
    }
    if (node.has("look")) {
        const Node look = node.at("look");
        look.requireObject();
        clip.look = {readEnum(look, "effect", kShotEffects, ShotEffect::None), look.number("strength", 0.25, 2.0, 1.0)};
    }
    node.members("framing", [&](const std::string& key, const Node& value) {
        if (std::find(std::begin(kAspectKeys), std::end(kAspectKeys), key) == std::end(kAspectKeys)) {
            value.fail("is not an output shape; expected one of: 16:9, 9:16, 1:1, 4:5");
        }
        clip.framing[key] = readFraming(value);
    });
    return clip;
}

Overlay readOverlay(const Node& node, const fs::path& baseDir) {
    node.requireObject();
    Overlay overlay;
    overlay.id = readId(node);
    overlay.kind = readEnum(node, "kind", kOverlayKinds, OverlayKind::Text);
    overlay.text = node.string("text", "");
    if (const std::string file = node.string("file", ""); !file.empty()) overlay.file = resolvePath(file, baseDir);
    overlay.style = node.string("style", "callout");
    if (std::find(std::begin(kStyles), std::end(kStyles), overlay.style) == std::end(kStyles)) {
        node.at("style").fail("is \"" + overlay.style + "\"; expected one of: title, callout, small");
    }
    overlay.anchor = readEnum(node, "anchor", kAnchors, Anchor::Bottom);
    overlay.scale = node.clamped("scale", 0.1, 10.0, 1.0);
    overlay.animation = readEnum(node, "animation", kTextAnimations, TextAnimation::Auto);
    overlay.timelineFrame = node.integer("timeline_frame", 0, kMaxFrames);
    overlay.durationFrames = node.integer("duration_frames", 1, kMaxFrames);
    overlay.locked = node.boolean("locked", false);
    node.members("per_shape", [&](const std::string& key, const Node& value) {
        if (std::find(std::begin(kAspectKeys), std::end(kAspectKeys), key) == std::end(kAspectKeys)) {
            value.fail("is not an output shape; expected one of: 16:9, 9:16, 1:1, 4:5");
        }
        value.requireObject();
        overlay.perShape[key] = {readEnum(value, "anchor", kAnchors, overlay.anchor), value.number("scale", 0.1, 10.0, overlay.scale)};
    });
    if (overlay.kind == OverlayKind::Text && overlay.text.empty()) node.fail("is a text overlay with no text");
    if (overlay.kind == OverlayKind::MoveName && overlay.text.empty()) node.fail("is a move name with no text");
    if (overlay.kind == OverlayKind::Picture && overlay.file.empty()) node.fail("is a picture overlay with no file");
    return overlay;
}

MusicPiece readPiece(const Node& item) {
    item.requireObject();
    MusicPiece piece;
    piece.track = static_cast<std::size_t>(item.integer("track", 0, static_cast<std::int64_t>(kMaxMoreMusic), 0));
    piece.sourceIn = Time{item.integer("source_in_ticks", 0, kMaxTicks, 0)};
    piece.at = Time{item.integer("at_ticks", 0, kMaxTicks)};
    piece.length = Time{item.integer("length_ticks", 1, kMaxTicks)};
    return piece;
}

OrderedJson pieceToJson(const MusicPiece& piece) {
    return {{"track", piece.track}, {"source_in_ticks", piece.sourceIn.ticks()}, {"at_ticks", piece.at.ticks()}, {"length_ticks", piece.length.ticks()}};
}

/// `timing` is what the cut uses unless it says otherwise: the project's.
Cut readCut(const Node& node, const fs::path& baseDir, const CutTiming& timing, bool speedMutes) {
    node.requireObject();
    Cut cut;
    cut.timing = timing;
    if (node.has("timing")) {
        const Node own = node.at("timing");
        own.requireObject();
        cut.timing.musicIn = Time{own.integer("music_in_ticks", 0, kMaxTicks, timing.musicIn.ticks())};
        if (own.has("seed")) {
            const Node seed = own.at("seed");
            if (!seed.raw().is_number_unsigned()) seed.fail("must be a whole number of 0 or more");
            cut.timing.seed = seed.raw().get<std::uint64_t>();
        }
        cut.timing.kind = static_cast<int>(own.integer("kind", 0, 2, timing.kind));
        cut.timing.seconds = own.number("seconds", kNoLimit, kLongestEdit, timing.seconds);
        cut.timing.opening = static_cast<int>(own.integer("opening", 0, 2, timing.opening));
        if (own.has("music_plan")) {
            cut.timing.musicPlan.clear();
            own.each("music_plan", [&](const Node& item) { cut.timing.musicPlan.push_back(readPiece(item)); });
        }
    }
    cut.id = readId(node);
    cut.name = node.string("name", cut.id);
    cut.handEdited = node.boolean("hand_edited", false);
    node.each("clips", [&](const Node& item) { cut.clips.push_back(readClip(item, speedMutes)); });
    node.each("overlays", [&](const Node& item) { cut.overlays.push_back(readOverlay(item, baseDir)); });
    node.each("sound_effects", [&](const Node& item) {
        item.requireObject();
        SoundEffect effect;
        effect.id = readId(item);
        effect.kind = readEnum(item, "kind", kSfxKinds, SfxKind::Impact);
        effect.timelineFrame = item.integer("timeline_frame", 0, kMaxFrames);
        effect.gainDb = item.number("gain_db", -60.0, 12.0, 0.0);
        effect.locked = item.boolean("locked", false);
        effect.motion = readEnum(item, "motion", kSfxMotions, SfxMotion::Auto);
        cut.soundEffects.push_back(std::move(effect));
    });
    node.each("audio_clips", [&](const Node& item) {
        item.requireObject();
        AudioClip clip;
        clip.id = readId(item);
        const std::string file = item.string("file");
        if (file.empty()) item.at("file").fail("must not be empty");
        clip.file = resolvePath(file, baseDir);
        clip.timelineFrame = item.integer("timeline_frame", 0, kMaxFrames);
        clip.durationFrames = item.integer("duration_frames", 1, kMaxFrames);
        clip.sourceIn = Time{item.integer("source_in_ticks", 0, kMaxTicks, 0)};
        clip.gainDb = item.number("gain_db", -60.0, 24.0, 0.0);
        clip.duckMusic = item.boolean("duck_music", true);
        clip.duckDb = item.number("duck_db", 0.0, 40.0, 6.0);
        cut.audioClips.push_back(std::move(clip));
    });
    if (node.has("end_card")) {
        const Node card = node.at("end_card");
        card.requireObject();
        cut.endCard.enabled = card.boolean("enabled", true);
        cut.endCard.durationFrames = card.integer("duration_frames", 1, kMaxFrames, 210);
        cut.endCard.callToAction = static_cast<int>(card.integer("call_to_action", -1, 1000, -1));
    }
    node.each("chapters", [&](const Node& item) {
        item.requireObject();
        cut.chapters.push_back({item.string("title"), item.integer("frame", 0, kMaxFrames)});
    });
    return cut;
}

Project readProject(const Node& root, const fs::path& baseDir) {
    root.requireObject();
    const std::int64_t version = root.integer("schema_version", 1, 1000000);
    if (version > Project::kSchemaVersion) {
        root.at("schema_version")
            .fail("is " + std::to_string(version) + ", newer than this build understands (" +
                  std::to_string(Project::kSchemaVersion) + "); update the studio");
    }
    Project project;
    project.name = root.string("name", "Untitled");
    project.thumbnailWords = root.string("thumbnail_words", "");
    project.clickbaitWords = root.string("clickbait_words", "");
    project.mode = readEnum(root, "mode", kModes, ProjectMode::Trailer);
    if (root.has("frame_rate")) {
        const Node rate = root.at("frame_rate");
        if (!rate.raw().is_array() || rate.raw().size() != 2 || !rate.raw()[0].is_number_integer() ||
            !rate.raw()[1].is_number_integer()) {
            rate.fail("must be two whole numbers, for example [60, 1] or [60000, 1001]");
        }
        project.frameRate = Rate{rate.raw()[0].get<std::int64_t>(), rate.raw()[1].get<std::int64_t>()};
        if (!project.frameRate.exact() || project.frameRate.perSecond() < 1.0 || project.frameRate.perSecond() > 240.0) {
            rate.fail("is not a supported frame rate; use 24, 25, 30, 50, 60 or their 1000/1001 variants");
        }
    }
    if (root.has("seed")) {
        const Node seed = root.at("seed");
        if (!seed.raw().is_number_unsigned()) seed.fail("must be a whole number of 0 or more");
        project.seed = seed.raw().get<std::uint64_t>();
    }
    if (root.has("mix")) {
        const Node mix = root.at("mix");
        mix.requireObject();
        project.gameSoundGainDb = mix.number("game_sound_gain_db", -96.0, 24.0, 0.0);
        project.gameHitsOnly = mix.boolean("game_hits_only", true);
        project.effectsGainDb = mix.number("effects_gain_db", -96.0, 24.0, 0.0);
        project.soundsGainDb = mix.number("sounds_gain_db", -96.0, 24.0, 0.0);
        project.muted.music = mix.boolean("mute_music", false);
        project.muted.gameSound = mix.boolean("mute_game_sound", false);
        project.muted.effects = mix.boolean("mute_effects", false);
        project.muted.sounds = mix.boolean("mute_sounds", false);
    }
    if (root.has("music")) {
        const Node music = root.at("music");
        music.requireObject();
        project.music = resolvePath(music.string("file", ""), baseDir);
        project.musicGainDb = music.clamped("gain_db", -96.0, 24.0, 0.0);
        project.musicIn = Time{music.integer("in_ticks", 0, kMaxTicks, 0)};
        music.each("then", [&](const Node& item) {
            item.requireObject();
            project.moreMusic.push_back(resolvePath(item.string("file"), baseDir));
            project.moreCredits.push_back({true, item.string("title", ""), item.string("artist", ""), item.string("album", "")});
        });
        project.musicCrossfadeSeconds = music.number("crossfade_seconds", 0.0, 4.0, 0.5);
        music.each("plan", [&](const Node& item) { project.musicPlan.push_back(readPiece(item)); });
        if (music.has("credit")) {
            const Node credit = music.at("credit");
            credit.requireObject();
            project.musicCredit.show = credit.boolean("show", true);
            project.musicCredit.title = credit.string("title", "");
            project.musicCredit.artist = credit.string("artist", "");
            project.musicCredit.album = credit.string("album", "");
        }
    }
    if (root.has("auto_edit")) {
        const Node edit = root.at("auto_edit");
        edit.requireObject();
        project.edit.kind = static_cast<int>(edit.integer("kind", 0, 2, 1));
        project.edit.seconds = edit.number("seconds", kNoLimit, kLongestEdit, 0.0);
        if (project.edit.seconds < 0.0) project.edit.seconds = kNoLimit;
        project.edit.fightsOnly = edit.boolean("fights_only", false);
        project.edit.songSeconds = edit.number("song_seconds", -1.0, kLongestEdit, -1.0);
        if (project.edit.songSeconds < 0.0) project.edit.songSeconds = -1.0;
        project.edit.ignoreHud = static_cast<int>(edit.integer("ignore_hud", 0, 2, 0));
        project.edit.bpm = edit.number("bpm", 0.0, 400.0, 0.0);
        project.edit.barShift = static_cast<int>(edit.integer("bar_shift", 0, 3, 0));
        project.edit.studioCard = edit.boolean("studio_card", true);
        project.edit.hideHud = edit.boolean("hide_hud", true);
        project.edit.notice = edit.boolean("notice", true);
        project.edit.drop = edit.number("drop", -1.0, 36000.0, -1.0);
        project.edit.impacts = static_cast<int>(edit.integer("impacts", 0, 2, 1));
        project.edit.camera = static_cast<int>(edit.integer("camera", 0, 2, 1));
        project.edit.effects = static_cast<int>(edit.integer("effects", 0, 2, 1));
        project.edit.hook = edit.boolean("hook", true);
        project.edit.hookText = edit.string("hook_text", "");
        project.edit.opening = static_cast<int>(edit.integer("opening", 0, 2, 0));
        if (edit.has("transitions")) {
            const Node t = edit.at("transitions");
            t.requireObject();
            project.edit.transitions = static_cast<int>(t.integer("amount", 0, 3, 1));
            project.edit.transitionStyle = static_cast<int>(readEnum(t, "style", kTransitionStyles, TransitionStyle::Mixed));
            if (t.has("pick")) {
                std::uint32_t bits = 0;
                t.each("pick", [&](const Node& item) {
                    if (!item.raw().is_string()) item.fail("must be text");
                    const std::string name = item.raw().get<std::string>();
                    bool known = false;
                    for (const auto& each : kTransitions) {
                        if (name == each.text && each.value != TransitionType::Cut) bits |= transitionBit(each.value), known = true;
                    }
                    if (!known) item.fail("is not a transition this version knows");
                });
                project.edit.transitionPick = bits;
            }
            project.edit.transitionLength = t.clamped("length", 0.5, 2.0, 1.0);
            project.edit.transitionSounds = t.boolean("sounds", true);
            project.edit.transitionAtDrop = t.boolean("at_drop", true);
        }
    }
    if (root.has("brand")) {
        const Node brand = root.at("brand");
        brand.requireObject();
        if (!brand.raw().empty()) {
            project.brandOverrides = brandOverridePaths(brand.raw().dump(), baseDir, true);
            // Mistakes are named now, not at the first render.
            if (const BrandLoadResult checked = applyBrandOverrides(BrandConfig{}, project.brandOverrides); !checked.ok()) {
                brand.fail("has a mistake: " + checked.error.substr(checked.error.find(": ") + 2));
            }
        }
    }
    root.each("sources", [&](const Node& item) {
        item.requireObject();
        ProjectSource source;
        source.id = readId(item);
        const std::string file = item.string("file");
        if (file.empty()) item.at("file").fail("must not be empty");
        source.file = resolvePath(file, baseDir);
        source.pixelArt = item.boolean("pixel_art", false);
        source.hudCrop = item.number("hud_crop", 1.0, 1.15, 1.0);
        source.colorMatrix = readEnum(item, "color_matrix", kColorOverrides, ColorOverride::Auto);
        source.colorRange = readEnum(item, "color_range", kRangeOverrides, RangeOverride::Auto);
        if (item.has("trim")) {
            const Node trim = item.at("trim");
            trim.requireObject();
            source.trim.top = trim.number("top", 0.0, 0.35, 0.0);
            source.trim.bottom = trim.number("bottom", 0.0, 0.35, 0.0);
            source.trim.left = trim.number("left", 0.0, 0.35, 0.0);
            source.trim.right = trim.number("right", 0.0, 0.35, 0.0);
        }
        item.each("covers", [&](const Node& cover) {
            cover.requireObject();
            source.covers.push_back({cover.number("x", 0.0, 1.0, 0.0), cover.number("y", 0.0, 1.0, 0.0),
                                     cover.number("width", 0.0, 1.0, 0.0), cover.number("height", 0.0, 1.0, 0.0)});
        });
        item.each("ignore", [&](const Node& area) {
            area.requireObject();
            source.ignore.push_back({area.number("x", 0.0, 1.0, 0.0), area.number("y", 0.0, 1.0, 0.0),
                                     area.number("width", 0.0, 1.0, 0.0), area.number("height", 0.0, 1.0, 0.0)});
        });
        item.each("marks", [&](const Node& mark) {
            mark.requireObject();
            SourceMark one;
            one.kind = readEnum(mark, "kind", kMarkKinds, MarkKind::Never);
            one.in = Time{mark.integer("in_ticks", 0, kMaxTicks)};
            one.out = Time{mark.integer("out_ticks", 0, kMaxTicks)};
            if (one.out <= one.in) mark.at("out_ticks").fail("must be after in_ticks");
            source.marks.push_back(one);
        });
        project.sources.push_back(std::move(source));
    });
    root.each("sounds", [&](const Node& item) {
        item.requireObject();
        ProjectSound sound;
        sound.kind = readEnum(item, "kind", kSfxKinds, SfxKind::Impact);
        const std::string file = item.string("file");
        if (file.empty()) item.at("file").fail("must not be empty");
        sound.file = resolvePath(file, baseDir);
        project.sounds.push_back(std::move(sound));
    });
    root.each("cuts", [&](const Node& item) { project.cuts.push_back(readCut(item, baseDir, project.timing(), project.mode != ProjectMode::DevLog)); });
    // Several cuts: each has its own timing, and the project's fields are the first cut's.
    if (project.cuts.size() > 1) project.useTiming(project.cuts.front().timing);
    else if (!project.cuts.empty()) project.cuts.front().timing = {};  // one cut: the project's own are used
    root.each("links", [&](const Node& item) {
        item.requireObject();
        Link link;
        link.label = item.string("label", "");
        link.url = item.string("url", "");
        link.qr = item.boolean("qr", true);
        project.links.push_back(std::move(link));
    });
    if (root.has("devlog")) {
        const Node node = root.at("devlog");
        node.requireObject();
        DevLog& log = project.devlog;
        log.recording = node.string("recording", "");
        node.each("cutaways", [&](const Node& item) {
            item.requireObject();
            log.cutaways.push_back(item.string("source"));
        });
        node.each("chapters", [&](const Node& item) {
            item.requireObject();
            log.chapters.push_back({item.string("title", ""), Time{item.integer("at_ticks", 0, kMaxTicks)}});
        });
        log.hookIn = Time{node.integer("hook_in_ticks", 0, kMaxTicks, 0)};
        log.hookOut = Time{node.integer("hook_out_ticks", 0, kMaxTicks, 0)};
        log.episode = node.string("episode", "");
        log.hook = node.boolean("hook", true);
        log.titleCard = node.boolean("title_card", true);
        log.trimSilences = node.boolean("trim_silences", true);
        log.silenceSeconds = node.number("silence_seconds", 0.3, 5.0, 0.8);
        log.zoomPunches = node.boolean("zoom_punches", true);
        log.useCutaways = node.boolean("use_cutaways", true);
        log.musicBed = node.boolean("music_bed", true);
        log.musicDuckDb = node.number("music_duck_db", 6.0, 40.0, 18.0);
        log.chapterCards = node.boolean("chapter_cards", true);
        log.progressBar = node.boolean("progress_bar", true);
        log.episodeLowerThird = node.boolean("episode_lower_third", true);
        log.captions = node.boolean("captions", false);
        // Words are [text, in_ticks, out_ticks]: small, as a long talk has thousands.
        node.each("words", [&](const Node& item) {
            const json::Json& raw = item.raw();
            if (!raw.is_array() || raw.size() != 3 || !raw[0].is_string() || !raw[1].is_number_integer() || !raw[2].is_number_integer()) {
                item.fail("must be [text, in_ticks, out_ticks]");
            }
            log.words.push_back({raw[0].get<std::string>(), Time{raw[1].get<std::int64_t>()}, Time{raw[2].get<std::int64_t>()}});
        });
        if (const std::string from = node.string("words_from", ""); !from.empty()) log.wordsFrom = resolvePath(from, baseDir);
        log.endCardSeconds = node.number("end_card_seconds", 1.0, 30.0, 8.0);
    }
    if (root.has("spotlight")) {
        const Node node = root.at("spotlight");
        node.requireObject();
        Spotlight& spot = project.spotlight;
        spot.character = node.string("character", "");
        spot.subtitle = node.string("subtitle", "");
        if (const std::string file = node.string("portrait", ""); !file.empty()) spot.portrait = resolvePath(file, baseDir);
        spot.portraitOpacity = node.number("portrait_opacity", 0.2, 1.0, 0.85);
        spot.endCardSeconds = node.number("end_card_seconds", 1.0, 30.0, 8.0);
        spot.reveal = readEnum(node, "reveal", kReveals, RevealStyle::Slash);
        spot.beatSync = node.boolean("beat_sync", true);
        spot.cutSpeed = node.number("cut_speed", 0.5, 4.0, 1.0);
        if (!validCutSpeed(spot.cutSpeed)) node.at("cut_speed").fail("must be 0.5, 1, 2 or 4");
        spot.coldOpen = node.boolean("cold_open", true);
        spot.intensity = readEnum(node, "intensity", kIntensities, Intensity::Punchy);
        spot.look = readEnum(node, "look", kLooks, SpotlightLook::Clean);
        node.each("moves", [&](const Node& item) {
            item.requireObject();
            Move move;
            move.id = readId(item);
            move.name = item.string("name", "");
            move.cutSpeed = item.number("cut_speed", 0.0, 4.0, 0.0);
            if (move.cutSpeed != 0.0 && !validCutSpeed(move.cutSpeed)) item.at("cut_speed").fail("must be 0 (the video's), 0.5, 1, 2 or 4");
            item.each("instances", [&](const Node& one) {
                one.requireObject();
                MoveInstance instance;
                instance.source = one.string("source");
                instance.in = Time{one.integer("in_ticks", 0, kMaxTicks)};
                instance.out = Time{one.integer("out_ticks", 0, kMaxTicks)};
                if (instance.out <= instance.in) one.fail("ends before it starts");
                move.instances.push_back(std::move(instance));
            });
            spot.moves.push_back(std::move(move));
        });
    }
    return project;
}

OrderedJson framingToJson(const Framing& framing) {
    OrderedJson json = {{"mode", toText(kFramingModes, framing.mode)},
                        {"center_x", framing.centerX},
                        {"center_y", framing.centerY},
                        {"zoom", framing.zoom}};
    if (!framing.follow.empty()) {
        // Three decimals place a crop to within a pixel or two of a 1080p picture.
        json["follow_x"] = OrderedJson::array();
        for (const double x : framing.follow) json["follow_x"].push_back(std::round(x * 1000.0) / 1000.0);
    }
    if (!framing.keys.empty()) {
        json["keys"] = OrderedJson::array();
        for (const FramingKey& key : framing.keys) json["keys"].push_back({key.frame, key.x});
    }
    return json;
}

}  // namespace

double defaultTransitionSeconds(TransitionType type) {
    switch (type) {
        case TransitionType::Cut: return 0.0;
        case TransitionType::WhipLeft:
        case TransitionType::WhipRight:
        case TransitionType::WhipUp:
        case TransitionType::WhipDown: return 0.20;
        case TransitionType::ZoomPunch: return 0.20;
        case TransitionType::Flash: return 0.17;
        case TransitionType::Glitch: return 0.20;
        case TransitionType::DipToBlack: return 0.40;
        case TransitionType::SlashWipe: return 0.30;
        case TransitionType::Shake: return 0.40;
        case TransitionType::RgbSplit: return 0.25;
        case TransitionType::HitStop: return 0.20;
        case TransitionType::ZoomThrough: return 0.30;
        case TransitionType::ColorFlash: return 0.25;
        case TransitionType::DipToWhite: return 0.45;
        case TransitionType::Strobe: return 0.30;
        case TransitionType::Shutter: return 0.35;
        case TransitionType::Blinds: return 0.40;
        case TransitionType::DropIn: return 0.40;
        case TransitionType::Impact: return 0.35;
        case TransitionType::Spin: return 0.35;
        case TransitionType::WarpSpeed: return 0.35;
        case TransitionType::Pixelate: return 0.40;
        case TransitionType::Shockwave: return 0.50;
        case TransitionType::TapeGlitch: return 0.35;
        case TransitionType::Swirl: return 0.40;
        case TransitionType::SeamlessSlide: return 0.35;
        case TransitionType::LightLeak: return 0.60;
        case TransitionType::Shatter: return 0.40;
        case TransitionType::Splatter: return 0.45;
        case TransitionType::TvOff: return 0.40;
    }
    return 0.0;
}

const char* sfxKindLabel(SfxKind kind) {
    switch (kind) {
        case SfxKind::Whoosh: return "Whoosh";
        case SfxKind::Impact: return "Impact";
        case SfxKind::Riser: return "Riser";
    }
    return "";
}

const char* sfxKindName(SfxKind kind) {
    for (const auto& each : kSfxKinds) {
        if (each.value == kind) return each.text;
    }
    return "";
}

std::optional<SfxKind> sfxKindFromName(std::string_view name) {
    for (const auto& each : kSfxKinds) {
        if (name == each.text) return each.value;
    }
    return std::nullopt;
}

const char* transitionLabel(TransitionType type) {
    switch (type) {
        case TransitionType::Cut: return "Cut";
        case TransitionType::WhipLeft: return "Whip pan left";
        case TransitionType::WhipRight: return "Whip pan right";
        case TransitionType::WhipUp: return "Whip pan up";
        case TransitionType::WhipDown: return "Whip pan down";
        case TransitionType::ZoomPunch: return "Zoom punch";
        case TransitionType::Flash: return "Flash";
        case TransitionType::Glitch: return "Glitch";
        case TransitionType::DipToBlack: return "Dip to black";
        case TransitionType::SlashWipe: return "Slash wipe";
        case TransitionType::Shake: return "Screen shake";
        case TransitionType::RgbSplit: return "RGB split";
        case TransitionType::HitStop: return "Hit-stop";
        case TransitionType::ZoomThrough: return "Zoom through";
        case TransitionType::ColorFlash: return "Color flash";
        case TransitionType::DipToWhite: return "Dip to white";
        case TransitionType::Strobe: return "Strobe";
        case TransitionType::Shutter: return "Shutter";
        case TransitionType::Blinds: return "Blinds";
        case TransitionType::DropIn: return "Drop in";
        case TransitionType::Impact: return "Impact";
        case TransitionType::Spin: return "Spin";
        case TransitionType::WarpSpeed: return "Warp speed";
        case TransitionType::Pixelate: return "Pixelate";
        case TransitionType::Shockwave: return "Shockwave";
        case TransitionType::TapeGlitch: return "Tape glitch";
        case TransitionType::Swirl: return "Swirl";
        case TransitionType::SeamlessSlide: return "Seamless slide";
        case TransitionType::LightLeak: return "Light leak";
        case TransitionType::Shatter: return "Shatter";
        case TransitionType::Splatter: return "Splatter";
        case TransitionType::TvOff: return "TV off";
    }
    return "?";
}

const char* transitionHint(TransitionType type) {
    switch (type) {
        case TransitionType::Cut: return "A plain cut.";
        case TransitionType::WhipLeft:
        case TransitionType::WhipRight:
        case TransitionType::WhipUp:
        case TransitionType::WhipDown: return "A fast camera swing, blurred with speed.";
        case TransitionType::ZoomPunch: return "Pushes in on the old shot and lands close on the new one.";
        case TransitionType::Flash: return "A white flash on the cut.";
        case TransitionType::Glitch: return "The picture breaks up into jumping bands.";
        case TransitionType::DipToBlack: return "Fades down to black and up again.";
        case TransitionType::SlashWipe: return "A slanted band in the accent color slashes across.";
        case TransitionType::Shake: return "The new shot lands with a jolt.";
        case TransitionType::RgbSplit: return "The colors pull apart and snap back.";
        case TransitionType::HitStop: return "A white frame, then the new shot freezes for a beat.";
        case TransitionType::ZoomThrough: return "The camera rushes into the old shot and out of the new one.";
        case TransitionType::ColorFlash: return "A flash in the brand's accent color.";
        case TransitionType::DipToWhite: return "Fades up to white and down again: softer than a flash.";
        case TransitionType::Strobe: return "A few quick white flickers around the cut.";
        case TransitionType::Shutter: return "Black bars close from above and below, then open on the new shot.";
        case TransitionType::Blinds: return "Bands in the accent color sweep shut and open again.";
        case TransitionType::DropIn: return "The new shot drops in from above and bounces to rest.";
        case TransitionType::Impact: return "A hit: a white flash, split colors and a shake.";
        case TransitionType::Spin: return "The camera rolls over, out of one shot and into the next.";
        case TransitionType::WarpSpeed: return "The picture streaks outward, as if at light speed.";
        case TransitionType::Pixelate: return "Breaks up into big square pixels and back, like an old console.";
        case TransitionType::Shockwave: return "The new shot lands with a ring that bends the picture as it spreads.";
        case TransitionType::TapeGlitch: return "A worn video tape: torn lines, bleeding colors, a rolling band.";
        case TransitionType::Swirl: return "The picture twists into a whirl and out of it again.";
        case TransitionType::SeamlessSlide: return "Slides sideways through mirrored copies, with no edge in sight.";
        case TransitionType::LightLeak: return "Warm light sweeps across, as on old film.";
        case TransitionType::Shatter: return "The old shot breaks into shards that fly apart; the new one snaps together.";
        case TransitionType::Splatter: return "Drops in the accent color burst over the picture and clear again.";
        case TransitionType::TvOff: return "The picture collapses to a bright line, as an old TV does, and opens on the new shot.";
    }
    return "";
}

const char* cameraMoveLabel(CameraMove value) {
    switch (value) {
        case CameraMove::Still: return "Still";
        case CameraMove::Follow: return "Follow the hero, close";
        case CameraMove::PushIn: return "Push in on the hero";
        case CameraMove::PullOut: return "Pull out from the hero";
        case CameraMove::SnapZoom: return "Snap zoom on the hit";
        case CameraMove::StepZoom: return "Step zoom";
        case CameraMove::SweepIn: return "Sweep onto the hero";
        case CameraMove::Tilt: return "Tilt";
        case CameraMove::Handheld: return "Handheld";
    }
    return "";
}

const char* cameraMoveHint(CameraMove value) {
    switch (value) {
        case CameraMove::Still: return "The whole framing, as it is.";
        case CameraMove::Follow: return "Stays close and glides along with the hero.";
        case CameraMove::PushIn: return "Closes in slowly, all through the shot.";
        case CameraMove::PullOut: return "Starts close on the hero and opens up to show the scene.";
        case CameraMove::SnapZoom: return "Snaps in as the blow lands (or a third of the way in, where no blow is known).";
        case CameraMove::StepZoom: return "Closer in three quick steps.";
        case CameraMove::SweepIn: return "Starts beside the hero and sweeps onto them.";
        case CameraMove::Tilt: return "Leans slowly to one side while closing in.";
        case CameraMove::Handheld: return "Close, with the small sway of a camera held by hand.";
    }
    return "";
}

const char* shotEffectLabel(ShotEffect value) {
    switch (value) {
        case ShotEffect::None: return "None";
        case ShotEffect::SpeedLines: return "Speed lines";
        case ShotEffect::RageEdges: return "Rage edges";
        case ShotEffect::Shockwave: return "Shockwave on the hit";
        case ShotEffect::OldTape: return "Old tape";
        case ShotEffect::Comic: return "Comic print";
        case ShotEffect::OneColor: return "One color";
    }
    return "";
}

const char* shotEffectHint(ShotEffect value) {
    switch (value) {
        case ShotEffect::None: return "The picture as it is.";
        case ShotEffect::SpeedLines: return "Comic-book lines rushing in from the edges.";
        case ShotEffect::RageEdges: return "The edges pulse in the brand's accent color.";
        case ShotEffect::Shockwave: return "A ring bends the picture where the blow lands.";
        case ShotEffect::OldTape: return "A worn video tape: lines, noise and bleeding colors.";
        case ShotEffect::Comic: return "Printed dots and flat colors.";
        case ShotEffect::OneColor: return "Black and white, except for what is close to the brand's accent color.";
    }
    return "";
}

const char* transitionStyleLabel(TransitionStyle style) {
    switch (style) {
        case TransitionStyle::Mixed: return "Mixed";
        case TransitionStyle::Punchy: return "Punchy";
        case TransitionStyle::Smooth: return "Smooth";
        case TransitionStyle::Glitchy: return "Glitchy";
        case TransitionStyle::Custom: return "Chosen by hand";
    }
    return "?";
}

std::vector<TransitionType> transitionPool(TransitionStyle style, std::uint32_t pick) {
    using T = TransitionType;
    switch (style) {
        case TransitionStyle::Mixed:
            return {T::WhipLeft, T::WhipRight, T::ZoomPunch, T::Flash, T::Glitch, T::ZoomThrough, T::ColorFlash, T::Shutter, T::DropIn, T::Impact,
                    T::Spin, T::WarpSpeed, T::Shockwave, T::SeamlessSlide, T::Shatter, T::Splatter};
        case TransitionStyle::Punchy:
            return {T::WhipLeft, T::WhipRight, T::WhipUp, T::WhipDown, T::ZoomPunch, T::ZoomThrough, T::SlashWipe, T::Shake, T::HitStop, T::DropIn, T::Impact,
                    T::Spin, T::WarpSpeed, T::Shockwave, T::Swirl, T::SeamlessSlide, T::Shatter, T::Splatter};
        case TransitionStyle::Smooth: return {T::DipToBlack, T::DipToWhite, T::ColorFlash, T::Shutter, T::Blinds, T::LightLeak};
        case TransitionStyle::Glitchy: return {T::Glitch, T::RgbSplit, T::Strobe, T::Flash, T::Impact, T::Pixelate, T::TapeGlitch, T::TvOff};
        case TransitionStyle::Custom: {
            std::vector<TransitionType> chosen;
            for (int i = 1; i < kTransitionTypeCount; ++i) {  // never Cut
                if (pick & transitionBit(static_cast<T>(i))) chosen.push_back(static_cast<T>(i));
            }
            return chosen;
        }
    }
    return {};
}

std::uint32_t defaultTransitionPick() {
    std::uint32_t bits = 0;
    for (const TransitionType type : transitionPool(TransitionStyle::Mixed, 0)) bits |= transitionBit(type);
    return bits;
}

std::optional<TransitionSound> transitionSound(TransitionType type) {
    switch (type) {
        // The sound travels the way the picture does.
        case TransitionType::SeamlessSlide:
        case TransitionType::WhipLeft: return TransitionSound{SfxKind::Whoosh, -4.0, SfxMotion::RightToLeft};
        case TransitionType::WhipRight: return TransitionSound{SfxKind::Whoosh, -4.0, SfxMotion::LeftToRight};
        case TransitionType::ZoomPunch:
        case TransitionType::WarpSpeed:
        case TransitionType::ZoomThrough: return TransitionSound{SfxKind::Whoosh, -4.0, SfxMotion::Outward};
        case TransitionType::WhipUp:
        case TransitionType::WhipDown:
        case TransitionType::Spin:
        case TransitionType::Swirl:
        case TransitionType::SlashWipe: return TransitionSound{SfxKind::Whoosh, -4.0};
        case TransitionType::LightLeak:
        case TransitionType::Shutter: return TransitionSound{SfxKind::Whoosh, -6.0};
        case TransitionType::RgbSplit:
        case TransitionType::Blinds: return TransitionSound{SfxKind::Whoosh, -8.0};
        case TransitionType::Flash:
        case TransitionType::Glitch:
        case TransitionType::Shake:
        case TransitionType::Splatter:
        case TransitionType::TapeGlitch:
        case TransitionType::DropIn: return TransitionSound{SfxKind::Impact, -6.0};
        case TransitionType::ColorFlash:
        case TransitionType::Pixelate:
        case TransitionType::TvOff:
        case TransitionType::Strobe: return TransitionSound{SfxKind::Impact, -8.0};
        case TransitionType::HitStop:
        case TransitionType::Shockwave:
        case TransitionType::Shatter:
        case TransitionType::Impact: return TransitionSound{SfxKind::Impact, -3.0};
        case TransitionType::Cut:
        case TransitionType::DipToBlack:
        case TransitionType::DipToWhite: return std::nullopt;
    }
    return std::nullopt;
}

MusicCredit creditFor(const Project& project, std::size_t track) {
    if (track == 0 || track > project.moreMusic.size()) return project.musicCredit;
    MusicCredit credit = track - 1 < project.moreCredits.size() ? project.moreCredits[track - 1] : MusicCredit{};
    credit.show = project.musicCredit.show;
    if (credit.title.empty()) credit.title = songTitleFromFile(project.moreMusic[track - 1]);
    if (credit.artist.empty()) credit.artist = project.musicCredit.artist;
    if (credit.album.empty()) credit.album = project.musicCredit.album;
    return credit;
}

std::vector<CreditTime> creditTimes(const std::vector<MusicPiece>& plan, Time musicIn, Rate rate, std::int64_t openingEnd, std::int64_t bodyFrames) {
    const double fps = rate.perSecond();
    const auto framesOf = [&](double seconds) { return static_cast<std::int64_t>(std::llround(seconds * fps)); };
    // Which song starts where. The one playing as the video starts comes first.
    std::vector<CreditTime> times{{0, openingEnd > 0 ? openingEnd + framesOf(0.3) : framesOf(0.6), 0}};
    for (const MusicPiece& piece : plan) {
        if (piece.at <= musicIn) {
            times.front().track = piece.track;
            continue;
        }
        const bool known = std::any_of(times.begin(), times.end(), [&](const CreditTime& time) { return time.track == piece.track; });
        if (!known) times.push_back({piece.track, rate.indexAt(piece.at - musicIn), 0});
    }
    const std::int64_t whole = framesOf(5.0), least = framesOf(2.5);
    for (std::size_t i = 0; i < times.size(); ++i) {
        if (i > 0) times[i].start = std::max(times[i].start, times[i - 1].start + times[i - 1].frames);
        times[i].frames = whole;
        if (i + 1 < times.size()) times[i].frames = std::clamp(times[i + 1].start - times[i].start, least, whole);
        times[i].frames = std::min(times[i].frames, bodyFrames - times[i].start);
    }
    // One that would only blink before the end card is left out.
    std::erase_if(times, [&](const CreditTime& time) { return time.frames < framesOf(1.0); });
    return times;
}

std::string songTitleFromFile(const std::filesystem::path& file) {
    std::string name = pathToUtf8(file.stem());
    if (const std::size_t cut = name.find(" - "); cut != std::string::npos && cut > 0) name.erase(cut);
    return name;
}

std::string aspectKey(AspectClass aspect) { return std::string(aspectLabel(aspect)); }

namespace {

double followedAt(const Framing& framing, std::int64_t frameInClip) {
    const std::vector<double>& follow = framing.follow;
    if (follow.empty()) return framing.centerX;
    const double position = std::clamp(static_cast<double>(frameInClip) / Framing::kFollowStep, 0.0, static_cast<double>(follow.size() - 1));
    const auto first = static_cast<std::size_t>(position);
    const std::size_t second = std::min(first + 1, follow.size() - 1);
    const double blend = position - static_cast<double>(first);
    return follow[first] * (1.0 - blend) + follow[second] * blend;
}

}  // namespace

double Framing::centerXAt(std::int64_t frameInClip) const {
    const double base = followedAt(*this, frameInClip);
    if (keys.empty()) return base;
    // How far each place set by hand moves the crop from where it would be,
    // eased from one place to the next and held before the first and after the last.
    const auto offset = [&](const FramingKey& key) { return key.x - followedAt(*this, key.frame); };
    double shift = 0.0;
    if (frameInClip <= keys.front().frame) {
        shift = offset(keys.front());
    } else if (frameInClip >= keys.back().frame) {
        shift = offset(keys.back());
    } else {
        const auto next = std::upper_bound(keys.begin(), keys.end(), frameInClip, [](std::int64_t f, const FramingKey& k) { return f < k.frame; });
        const FramingKey& a = *(next - 1);
        const FramingKey& b = *next;
        const double t = static_cast<double>(frameInClip - a.frame) / static_cast<double>(std::max<std::int64_t>(1, b.frame - a.frame));
        const double eased = t * t * (3.0 - 2.0 * t);
        shift = offset(a) * (1.0 - eased) + offset(b) * eased;
    }
    return std::clamp(base + shift, 0.0, 1.0);
}

void Framing::setKey(std::int64_t frameInClip, double x, std::int64_t snap) {
    x = std::clamp(x, 0.0, 1.0);
    for (FramingKey& key : keys) {
        if (std::llabs(key.frame - frameInClip) <= snap) {
            key.x = x;
            return;
        }
    }
    if (keys.size() >= kMaxKeys) return;
    const auto at = std::lower_bound(keys.begin(), keys.end(), frameInClip, [](const FramingKey& k, std::int64_t f) { return k.frame < f; });
    keys.insert(at, FramingKey{frameInClip, x});
}

std::vector<double> steadyFollow(const std::vector<double>& points, double stepSeconds, double maxSpeed) {
    if (points.size() < 2 || stepSeconds <= 0.0) return points;
    constexpr double kStiffness = 5.0;  // radians per second: settles in about half a second
    constexpr int kSubsteps = 8;
    const double dt = stepSeconds / kSubsteps;
    const double limit = std::max(maxSpeed, 1e-6);
    const auto pass = [&](const std::vector<double>& target) {
        std::vector<double> out(target.size());
        double x = target.front(), v = 0.0;
        out.front() = x;
        for (std::size_t i = 1; i < target.size(); ++i) {
            for (int s = 0; s < kSubsteps; ++s) {
                // Critically damped: pulled toward the target, damped just enough never to overshoot it.
                const double a = kStiffness * kStiffness * (target[i] - x) - 2.0 * kStiffness * v;
                v = std::clamp(v + a * dt, -limit, limit);
                x += v * dt;
            }
            out[i] = x;
        }
        return out;
    };
    std::vector<double> forward = pass(points);
    std::reverse(forward.begin(), forward.end());
    std::vector<double> both = pass(forward);
    std::reverse(both.begin(), both.end());
    for (double& x : both) x = std::clamp(x, 0.0, 1.0);
    return both;
}

Overlay Overlay::placedFor(AspectClass aspect) const {
    Overlay placed = *this;
    if (const auto it = perShape.find(aspectKey(aspect)); it != perShape.end()) {
        placed.anchor = it->second.anchor;
        placed.scale = it->second.scale;
    }
    return placed;
}

Framing Clip::framingFor(AspectClass aspect) const {
    const auto it = framing.find(aspectKey(aspect));
    return it != framing.end() ? it->second : Framing{};
}

std::int64_t Cut::bodyFrames() const {
    std::int64_t end = 0;
    for (const Clip& clip : clips) end = std::max(end, clip.endFrame());
    return end;
}

std::int64_t Cut::totalFrames() const { return bodyFrames() + (endCard.enabled ? endCard.durationFrames : 0); }

const Clip* Cut::clipAt(std::int64_t frame) const {
    // Clips are sorted and do not overlap: find the last one starting at or before `frame`.
    auto it = std::upper_bound(clips.begin(), clips.end(), frame,
                               [](std::int64_t f, const Clip& clip) { return f < clip.timelineFrame; });
    if (it == clips.begin()) return nullptr;
    --it;
    return frame < it->endFrame() ? &*it : nullptr;
}

const char* projectModeLabel(ProjectMode mode) {
    switch (mode) {
        case ProjectMode::Trailer: return "Trailer";
        case ProjectMode::Spotlight: return "Character spotlight";
        case ProjectMode::DevLog: return "Dev log";
    }
    return "?";
}

const char* revealStyleLabel(RevealStyle style) {
    switch (style) {
        case RevealStyle::Slash: return "Slash";
        case RevealStyle::Strip: return "Portrait strip";
        case RevealStyle::Freeze: return "Freeze frame";
        case RevealStyle::Torn: return "Torn";
    }
    return "?";
}

bool validCutSpeed(double speed) { return speed == 0.5 || speed == 1.0 || speed == 2.0 || speed == 4.0; }

int beatsPerShotAt(double speed) {
    if (speed >= 4.0) return 1;
    if (speed >= 2.0) return 2;
    if (speed >= 1.0) return 4;
    return 8;
}

const ProjectSource* Project::findSource(const std::string& id) const {
    for (const ProjectSource& source : sources) {
        if (source.id == id) return &source;
    }
    return nullptr;
}

const Cut* Project::findCut(const std::string& id) const {
    for (const Cut& cut : cuts) {
        if (cut.id == id) return &cut;
    }
    return nullptr;
}

namespace {

/// What is wrong with a music plan, or "" when nothing is.
std::string planProblem(const Project& project, const std::vector<MusicPiece>& plan, const std::string& name) {
    if (plan.size() > kMaxMusicPieces) return name + " may have at most " + std::to_string(kMaxMusicPieces) + " pieces";
    if (!plan.empty() && project.music.empty()) return name + " needs music.file";
    for (std::size_t i = 0; i < plan.size(); ++i) {
        const MusicPiece& piece = plan[i];
        const std::string where = name + "[" + std::to_string(i) + "]";
        if (piece.track > project.moreMusic.size()) return where + ".track names a song that is not in the list";
        if (piece.length <= Time{}) return where + ".length_ticks must be positive";
        if (piece.at < Time{} || piece.sourceIn < Time{}) return where + " must not start before zero";
        if (i == 0 && piece.at != Time{}) return where + " must start at zero";
        if (i > 0 && piece.at != plan[i - 1].end()) return where + " must start where the piece before it ends";
    }
    return {};
}

}  // namespace

CutTiming Project::timing() const {
    return CutTiming{musicIn, musicPlan, seed, edit.kind, edit.seconds, edit.opening};
}

void Project::useTiming(const CutTiming& own) {
    musicIn = own.musicIn;
    musicPlan = own.musicPlan;
    seed = own.seed;
    edit.kind = own.kind;
    edit.seconds = own.seconds;
    edit.opening = own.opening;
}

std::string validateProject(const Project& project) {
    if (!project.frameRate.exact()) return "frame_rate is not a supported frame rate";
    // The limits the reader has: what is saved must open again.
    if (!(project.musicGainDb >= -96.0 && project.musicGainDb <= 24.0)) return "music.gain_db must be between -96 and 24";
    if (!(project.edit.transitionLength >= 0.5 && project.edit.transitionLength <= 2.0)) return "auto_edit.transitions.length must be between 0.5 and 2";
    if (!project.brandOverrides.empty()) {
        if (const BrandLoadResult checked = applyBrandOverrides(BrandConfig{}, project.brandOverrides); !checked.ok()) return "brand: " + checked.error;
    }
    for (const double level : {project.gameSoundGainDb, project.effectsGainDb, project.soundsGainDb}) {
        if (!(level >= -96.0 && level <= 24.0)) return "mix levels must be between -96 and 24 dB";
    }
    if (project.sounds.size() > kMaxProjectSounds) return "there may be at most " + std::to_string(kMaxProjectSounds) + " sounds";
    for (const ProjectSound& sound : project.sounds) {
        if (sound.file.empty()) return "a sound has no file";
    }
    std::set<std::string> sourceIds;
    for (std::size_t i = 0; i < project.sources.size(); ++i) {
        const ProjectSource& source = project.sources[i];
        const std::string where = "sources[" + std::to_string(i) + "]";
        if (source.id.empty()) return where + ".id must not be empty";
        if (!sourceIds.insert(source.id).second) return where + ".id \"" + source.id + "\" is used twice";
        if (source.file.empty()) return where + ".file must not be empty";
        if (!(source.hudCrop >= 1.0 && source.hudCrop <= 1.15)) return where + ".hud_crop must be between 1 and 1.15";
        for (const double edge : {source.trim.top, source.trim.bottom, source.trim.left, source.trim.right}) {
            if (!(edge >= 0.0 && edge <= 0.35)) return where + ".trim values must be between 0 and 0.35";
        }
        if (source.covers.size() > kMaxCovers) return where + ".covers may hold at most " + std::to_string(kMaxCovers) + " areas";
        for (const CoverRect& cover : source.covers) {
            for (const double value : {cover.x, cover.y, cover.width, cover.height}) {
                if (!(value >= 0.0 && value <= 1.0)) return where + ".covers values must be between 0 and 1";
            }
        }
        if (source.ignore.size() > kMaxCovers) return where + ".ignore may hold at most " + std::to_string(kMaxCovers) + " areas";
        for (const CoverRect& area : source.ignore) {
            for (const double value : {area.x, area.y, area.width, area.height}) {
                if (!(value >= 0.0 && value <= 1.0)) return where + ".ignore values must be between 0 and 1";
            }
        }
        if (source.marks.size() > kMaxSourceMarks) return where + ".marks may hold at most " + std::to_string(kMaxSourceMarks) + " parts";
        for (const SourceMark& mark : source.marks) {
            if (mark.in < Time{}) return where + ".marks must not start before zero";
            if (mark.out <= mark.in) return where + ".marks must end after they start";
        }
    }
    if (project.moreMusic.size() > kMaxMoreMusic) return "there may be at most " + std::to_string(kMaxMoreMusic) + " songs after the first";
    if (!project.moreMusic.empty() && project.music.empty()) return "music.then needs a first song in music.file";
    for (std::size_t i = 0; i < project.moreMusic.size(); ++i) {
        if (project.moreMusic[i].empty()) return "music.then[" + std::to_string(i) + "].file must not be empty";
    }
    if (!(project.musicCrossfadeSeconds >= 0.0 && project.musicCrossfadeSeconds <= 4.0)) return "music.crossfade_seconds must be between 0 and 4";
    if (const std::string problem = planProblem(project, project.musicPlan, "music.plan"); !problem.empty()) return problem;
    if (project.links.size() > kMaxLinks) return "there may be at most " + std::to_string(kMaxLinks) + " links";
    // A link without an address is one still being typed: kept, not shown.
    {
        const DevLog& log = project.devlog;
        if (!log.recording.empty() && !project.findSource(log.recording)) return "devlog.recording names no source \"" + log.recording + "\"";
        for (const std::string& id : log.cutaways) {
            if (!project.findSource(id)) return "devlog.cutaways names no source \"" + id + "\"";
        }
        if (log.chapters.size() > kMaxDevLogChapters) return "a dev log may have at most " + std::to_string(kMaxDevLogChapters) + " chapters";
        for (std::size_t i = 1; i < log.chapters.size(); ++i) {
            if (log.chapters[i].at < log.chapters[i - 1].at) return "devlog.chapters[" + std::to_string(i) + "] starts before the chapter before it";
        }
        if (log.hookOut < log.hookIn) return "devlog: the hook ends before it starts";
        if (!(log.silenceSeconds >= 0.3 && log.silenceSeconds <= 5.0)) return "devlog.silence_seconds must be between 0.3 and 5";
        if (!(log.musicDuckDb >= 6.0 && log.musicDuckDb <= 40.0)) return "devlog.music_duck_db must be between 6 and 40";
        if (!(log.endCardSeconds >= 1.0 && log.endCardSeconds <= 30.0)) return "devlog.end_card_seconds must be between 1 and 30";
        if (log.words.size() > kMaxCaptionWords) return "a dev log may have at most " + std::to_string(kMaxCaptionWords) + " caption words";
        for (std::size_t i = 0; i < log.words.size(); ++i) {
            const CaptionWord& word = log.words[i];
            if (word.in < Time{} || word.out < word.in) return "devlog.words[" + std::to_string(i) + "] ends before it starts";
            if (i > 0 && word.in < log.words[i - 1].in) return "devlog.words[" + std::to_string(i) + "] starts before the word before it";
        }
    }
    {
        const Spotlight& spot = project.spotlight;
        if (!(spot.portraitOpacity >= 0.2 && spot.portraitOpacity <= 1.0)) return "spotlight.portrait_opacity must be between 0.2 and 1";
        if (!(spot.endCardSeconds >= 1.0 && spot.endCardSeconds <= 30.0)) return "spotlight.end_card_seconds must be between 1 and 30";
        if (!validCutSpeed(spot.cutSpeed)) return "spotlight.cut_speed must be 0.5, 1, 2 or 4";
        if (spot.moves.size() > kMaxMoves) return "a spotlight may hold at most " + std::to_string(kMaxMoves) + " moves";
        std::set<std::string> moveIds;
        for (std::size_t m = 0; m < spot.moves.size(); ++m) {
            const Move& move = spot.moves[m];
            const std::string where = "spotlight.moves[" + std::to_string(m) + "]";
            if (move.id.empty()) return where + ".id must not be empty";
            if (!moveIds.insert(move.id).second) return where + ".id \"" + move.id + "\" is used twice";
            if (move.cutSpeed != 0.0 && !validCutSpeed(move.cutSpeed)) return where + ".cut_speed must be 0, 0.5, 1, 2 or 4";
            if (move.instances.size() > kMaxInstances) return where + " may hold at most " + std::to_string(kMaxInstances) + " instances";
            for (std::size_t i = 0; i < move.instances.size(); ++i) {
                const MoveInstance& instance = move.instances[i];
                const std::string at = where + ".instances[" + std::to_string(i) + "]";
                if (!sourceIds.contains(instance.source)) return at + ".source \"" + instance.source + "\" is not one of the sources";
                if (instance.in < Time{} || instance.out <= instance.in) return at + " must end after it starts";
            }
        }
    }
    if (project.cuts.size() > kMaxCuts) return "there may be at most " + std::to_string(kMaxCuts) + " cuts";
    std::set<std::string> cutIds;
    for (std::size_t c = 0; c < project.cuts.size(); ++c) {
        const Cut& cut = project.cuts[c];
        const std::string cutWhere = "cuts[" + std::to_string(c) + "]";
        if (cut.id.empty()) return cutWhere + ".id must not be empty";
        if (!cutIds.insert(cut.id).second) return cutWhere + ".id \"" + cut.id + "\" is used twice";
        if (project.cuts.size() > 1) {
            const CutTiming& own = cut.timing;
            if (own.kind < 0 || own.kind > 2) return cutWhere + ".timing.kind must be 0, 1 or 2";
            if (!validEditSeconds(own.seconds)) return cutWhere + ".timing.seconds must be -1 (no limit), or between 0 and 82800";
            if (own.musicIn < Time{}) return cutWhere + ".timing.music_in_ticks must not be negative";
            if (const std::string problem = planProblem(project, own.musicPlan, cutWhere + ".timing.music_plan"); !problem.empty()) return problem;
        }
        if (cut.chapters.size() > kMaxChapters) return cutWhere + " may have at most " + std::to_string(kMaxChapters) + " chapters";
        for (std::size_t i = 0; i < cut.chapters.size(); ++i) {
            if (cut.chapters[i].frame < 0) return cutWhere + ".chapters[" + std::to_string(i) + "].frame must not be negative";
            if (i > 0 && cut.chapters[i].frame < cut.chapters[i - 1].frame) {
                return cutWhere + ".chapters[" + std::to_string(i) + "] starts before the chapter before it";
            }
        }

        std::set<std::string> itemIds;
        std::int64_t previousEnd = 0;
        for (std::size_t i = 0; i < cut.clips.size(); ++i) {
            const Clip& clip = cut.clips[i];
            const std::string where = cutWhere + ".clips[" + std::to_string(i) + "]";
            if (clip.id.empty()) return where + ".id must not be empty";
            if (!itemIds.insert(clip.id).second) return where + ".id \"" + clip.id + "\" is used twice in this cut";
            if (!sourceIds.contains(clip.source)) {
                return where + ".source \"" + clip.source + "\" is not the id of any source";
            }
            if (clip.durationFrames < 1) return where + ".duration_frames must be at least 1";
            if (clip.timelineFrame < 0) return where + ".timeline_frame must not be negative";
            if (clip.sourceIn < Time{}) return where + ".source_in_ticks must not be negative";
            if (!(clip.speed >= 0.1 && clip.speed <= 8.0)) return where + ".speed must be between 0.1 and 8";
            if (clip.timelineFrame < previousEnd) {
                return where + " starts at frame " + std::to_string(clip.timelineFrame) +
                       ", before the previous clip ends at frame " + std::to_string(previousEnd) +
                       "; clips must be in order and must not overlap";
            }
            if (clip.transition.frames < 0 || clip.transition.frames > 240) return where + ".transition.frames must be between 0 and 240";
            if (clip.transition.type == TransitionType::Cut && clip.transition.frames != 0) {
                return where + ".transition is a cut, so its frames must be 0";
            }
            if (!(clip.gameAudioGainDb >= -96.0 && clip.gameAudioGainDb <= 24.0)) return where + ".game_audio_gain_db must be between -96 and 24";
            if (clip.ramp.enabled) {
                if (clip.ramp.slowFrames < 1 || clip.ramp.slowFrames > clip.durationFrames) {
                    return where + ".ramp.slow_frames must be between 1 and the clip's length";
                }
                if (clip.ramp.slowAtFrame < 0 || clip.ramp.slowAtFrame > clip.durationFrames) {
                    return where + ".ramp.slow_at_frame must lie inside the clip";
                }
                if (!(clip.ramp.slowSpeed >= 0.1 && clip.ramp.slowSpeed <= 1.0)) return where + ".ramp.slow_speed must be between 0.1 and 1";
                if (!(clip.ramp.leadSpeed >= 1.0 && clip.ramp.leadSpeed <= 4.0)) return where + ".ramp.lead_speed must be between 1 and 4";
            }
            if (!(clip.camera.strength >= 0.25 && clip.camera.strength <= 2.0)) return where + ".camera.strength must be between 0.25 and 2";
            if (!(clip.look.strength >= 0.25 && clip.look.strength <= 2.0)) return where + ".look.strength must be between 0.25 and 2";
            if (clip.impact.enabled) {
                // Where it is and how long it holds are fitted to the clip when it plays;
                // only values no clip could have are refused.
                if (clip.impact.atFrame < 0) return where + ".impact.at_frame must not be negative";
                if (clip.impact.holdFrames < 1 || clip.impact.holdFrames > 120) return where + ".impact.hold_frames must be between 1 and 120";
                if (!(clip.impact.strength >= 0.25 && clip.impact.strength <= 2.0)) return where + ".impact.strength must be between 0.25 and 2";
            }
            previousEnd = clip.endFrame();
            for (const auto& [key, framing] : clip.framing) {
                if (std::find(std::begin(kAspectKeys), std::end(kAspectKeys), key) == std::end(kAspectKeys)) {
                    return where + ".framing." + key + " is not an output shape";
                }
                if (!(framing.zoom >= 1.0 && framing.zoom <= 8.0)) return where + ".framing." + key + ".zoom must be between 1 and 8";
                if (!(framing.centerX >= 0.0 && framing.centerX <= 1.0 && framing.centerY >= 0.0 && framing.centerY <= 1.0)) {
                    return where + ".framing." + key + " center must be between 0 and 1";
                }
                if (framing.follow.size() > Framing::kMaxFollowPoints) return where + ".framing." + key + ".follow_x has too many points";
                for (const double x : framing.follow) {
                    if (!(x >= 0.0 && x <= 1.0)) return where + ".framing." + key + ".follow_x values must be between 0 and 1";
                }
                if (framing.keys.size() > Framing::kMaxKeys) return where + ".framing." + key + ".keys has too many places";
                for (std::size_t k = 0; k < framing.keys.size(); ++k) {
                    const FramingKey& place = framing.keys[k];
                    if (!(place.x >= 0.0 && place.x <= 1.0)) return where + ".framing." + key + ".keys: x must be between 0 and 1";
                    if (place.frame < 0) return where + ".framing." + key + ".keys: a frame cannot be negative";
                    if (k > 0 && place.frame <= framing.keys[k - 1].frame) return where + ".framing." + key + ".keys must be in frame order";
                }
            }
        }
        for (std::size_t i = 0; i < cut.overlays.size(); ++i) {
            const Overlay& overlay = cut.overlays[i];
            const std::string where = cutWhere + ".overlays[" + std::to_string(i) + "]";
            if (overlay.id.empty()) return where + ".id must not be empty";
            if (!itemIds.insert(overlay.id).second) return where + ".id \"" + overlay.id + "\" is used twice in this cut";
            if (overlay.durationFrames < 1) return where + ".duration_frames must be at least 1";
            if (overlay.timelineFrame < 0) return where + ".timeline_frame must not be negative";
            if (!(overlay.scale >= 0.1 && overlay.scale <= 10.0)) return where + ".scale must be between 0.1 and 10";
            if (overlay.kind == OverlayKind::Text && overlay.text.empty()) return where + " is a text overlay with no text";
            if (std::find(std::begin(kStyles), std::end(kStyles), overlay.style) == std::end(kStyles)) {
                return where + ".style \"" + overlay.style + "\" is not one of: title, callout, small";
            }
            for (const auto& [key, place] : overlay.perShape) {
                if (std::find(std::begin(kAspectKeys), std::end(kAspectKeys), key) == std::end(kAspectKeys)) {
                    return where + ".per_shape." + key + " is not an output shape";
                }
                if (!(place.scale >= 0.1 && place.scale <= 10.0)) return where + ".per_shape." + key + ".scale must be between 0.1 and 10";
            }
        }
        for (std::size_t i = 0; i < cut.soundEffects.size(); ++i) {
            const SoundEffect& effect = cut.soundEffects[i];
            const std::string where = cutWhere + ".sound_effects[" + std::to_string(i) + "]";
            if (effect.id.empty()) return where + ".id must not be empty";
            if (!itemIds.insert(effect.id).second) return where + ".id \"" + effect.id + "\" is used twice in this cut";
            if (effect.timelineFrame < 0) return where + ".timeline_frame must not be negative";
            if (!(effect.gainDb >= -60.0 && effect.gainDb <= 12.0)) return where + ".gain_db must be between -60 and 12";
        }
        if (cut.audioClips.size() > kMaxAudioClips) return cutWhere + " may hold at most " + std::to_string(kMaxAudioClips) + " audio clips";
        for (std::size_t i = 0; i < cut.audioClips.size(); ++i) {
            const AudioClip& clip = cut.audioClips[i];
            const std::string where = cutWhere + ".audio_clips[" + std::to_string(i) + "]";
            if (clip.id.empty()) return where + ".id must not be empty";
            if (!itemIds.insert(clip.id).second) return where + ".id \"" + clip.id + "\" is used twice in this cut";
            if (clip.file.empty()) return where + ".file must not be empty";
            if (clip.timelineFrame < 0) return where + ".timeline_frame must not be negative";
            if (clip.durationFrames < 1) return where + ".duration_frames must be at least 1";
            if (!(clip.gainDb >= -60.0 && clip.gainDb <= 24.0)) return where + ".gain_db must be between -60 and 24";
            if (clip.sourceIn < Time{}) return where + ".source_in_ticks must not be negative";
            if (!(clip.duckDb >= 0.0 && clip.duckDb <= 40.0)) return where + ".duck_db must be between 0 and 40";
        }
        if (cut.endCard.enabled && cut.endCard.durationFrames < 1) return cutWhere + ".end_card.duration_frames must be at least 1";
    }
    return {};
}

ProjectLoadResult parseProject(std::string_view text, const fs::path& baseDir) {
    ProjectLoadResult result;
    try {
        const json::Json root = json::Json::parse(text, nullptr, true, /*ignore_comments=*/true);
        Project project = readProject(Node(root, ""), baseDir);
        result.error = validateProject(project);
        if (result.error.empty()) result.project = std::move(project);
    } catch (const json::Json::parse_error& e) {
        result.error = std::string("not valid JSON: ") + e.what();
    } catch (const std::exception& e) {
        result.error = e.what();
    }
    return result;
}

ProjectLoadResult loadProject(const fs::path& file) {
    std::ifstream stream(file, std::ios::binary);
    if (!stream) {
        ProjectLoadResult result;
        result.error = "cannot open " + pathToUtf8(file);
        return result;
    }
    std::ostringstream text;
    text << stream.rdbuf();
    std::error_code ec;
    fs::path baseDir = fs::absolute(file, ec).parent_path();
    if (ec) baseDir = file.parent_path();
    ProjectLoadResult result = parseProject(text.str(), baseDir);
    if (!result.ok()) result.error = pathToUtf8(file) + ": " + result.error;
    return result;
}

std::string projectToJson(const Project& given, const fs::path& baseDir) {
    // With several cuts the file's own fields are the first cut's (the
    // project in memory may be showing another's).
    Project firstCut;
    if (given.cuts.size() > 1) {
        firstCut = given;
        firstCut.useTiming(firstCut.cuts.front().timing);
    }
    const Project& project = given.cuts.size() > 1 ? firstCut : given;
    OrderedJson root;
    root["schema_version"] = Project::kSchemaVersion;
    root["name"] = project.name;
    if (!project.thumbnailWords.empty()) root["thumbnail_words"] = project.thumbnailWords;
    if (!project.clickbaitWords.empty()) root["clickbait_words"] = project.clickbaitWords;
    root["mode"] = toText(kModes, project.mode);
    root["frame_rate"] = {project.frameRate.num, project.frameRate.den};
    root["seed"] = project.seed;
    root["mix"] = {{"game_sound_gain_db", project.gameSoundGainDb}, {"effects_gain_db", project.effectsGainDb},
                   {"sounds_gain_db", project.soundsGainDb}};
    if (!project.gameHitsOnly) root["mix"]["game_hits_only"] = false;
    // Mutes are written only when set, so ordinary files stay short.
    if (project.muted.music) root["mix"]["mute_music"] = true;
    if (project.muted.gameSound) root["mix"]["mute_game_sound"] = true;
    if (project.muted.effects) root["mix"]["mute_effects"] = true;
    if (project.muted.sounds) root["mix"]["mute_sounds"] = true;
    root["music"] = {{"file", relativeTo(project.music, baseDir)},
                     {"gain_db", project.musicGainDb},
                     {"in_ticks", project.musicIn.ticks()},
                     {"crossfade_seconds", project.musicCrossfadeSeconds},
                     {"credit",
                      {{"show", project.musicCredit.show},
                       {"title", project.musicCredit.title},
                       {"artist", project.musicCredit.artist},
                       {"album", project.musicCredit.album}}}};
    if (!project.moreMusic.empty()) {
        root["music"]["then"] = OrderedJson::array();
        for (std::size_t i = 0; i < project.moreMusic.size(); ++i) {
            OrderedJson song = {{"file", relativeTo(project.moreMusic[i], baseDir)}};
            if (i < project.moreCredits.size()) {
                const MusicCredit& credit = project.moreCredits[i];
                if (!credit.title.empty()) song["title"] = credit.title;
                if (!credit.artist.empty()) song["artist"] = credit.artist;
                if (!credit.album.empty()) song["album"] = credit.album;
            }
            root["music"]["then"].push_back(std::move(song));
        }
    }
    if (!project.musicPlan.empty()) {
        root["music"]["plan"] = OrderedJson::array();
        for (const MusicPiece& piece : project.musicPlan) root["music"]["plan"].push_back(pieceToJson(piece));
    }
    // Written only when something was chosen, so ordinary files stay short.
    if (!project.brandOverrides.empty()) {
        root["brand"] = OrderedJson::parse(brandOverridePaths(project.brandOverrides, baseDir, false));
    }
    if (project.edit != EditChoices{}) {
        root["auto_edit"] = {{"kind", project.edit.kind},       {"seconds", project.edit.seconds},
                             {"ignore_hud", project.edit.ignoreHud}, {"bpm", project.edit.bpm},
                             {"bar_shift", project.edit.barShift},   {"studio_card", project.edit.studioCard},
                             {"hide_hud", project.edit.hideHud},     {"notice", project.edit.notice}};
        const EditChoices usual;
        const EditChoices& e = project.edit;
        if (e.drop >= 0.0) root["auto_edit"]["drop"] = e.drop;
        if (e.camera != usual.camera) root["auto_edit"]["camera"] = e.camera;
        if (e.effects != usual.effects) root["auto_edit"]["effects"] = e.effects;
        if (e.impacts != usual.impacts) root["auto_edit"]["impacts"] = e.impacts;
        if (e.hook != usual.hook) root["auto_edit"]["hook"] = e.hook;
        if (!e.hookText.empty()) root["auto_edit"]["hook_text"] = e.hookText;
        if (e.opening != 0) root["auto_edit"]["opening"] = e.opening;
        if (e.fightsOnly) root["auto_edit"]["fights_only"] = true;
        if (e.songSeconds != usual.songSeconds) root["auto_edit"]["song_seconds"] = e.songSeconds;
        if (e.transitions != usual.transitions || e.transitionStyle != usual.transitionStyle || e.transitionPick != usual.transitionPick ||
            e.transitionLength != usual.transitionLength || e.transitionSounds != usual.transitionSounds ||
            e.transitionAtDrop != usual.transitionAtDrop) {
            OrderedJson pick = OrderedJson::array();
            for (const TransitionType type : transitionPool(TransitionStyle::Custom, e.transitionPick)) pick.push_back(toText(kTransitions, type));
            root["auto_edit"]["transitions"] = {{"amount", e.transitions},
                                                {"style", toText(kTransitionStyles, static_cast<TransitionStyle>(e.transitionStyle))},
                                                {"pick", pick},
                                                {"length", e.transitionLength},
                                                {"sounds", e.transitionSounds},
                                                {"at_drop", e.transitionAtDrop}};
        }
    }
    root["sources"] = OrderedJson::array();
    for (const ProjectSource& source : project.sources) {
        OrderedJson covers = OrderedJson::array();
        for (const CoverRect& cover : source.covers) {
            covers.push_back({{"x", cover.x}, {"y", cover.y}, {"width", cover.width}, {"height", cover.height}});
        }
        OrderedJson marks = OrderedJson::array();
        for (const SourceMark& mark : source.marks) {
            marks.push_back({{"kind", toText(kMarkKinds, mark.kind)}, {"in_ticks", mark.in.ticks()}, {"out_ticks", mark.out.ticks()}});
        }
        root["sources"].push_back({{"id", source.id},
                                   {"file", relativeTo(source.file, baseDir)},
                                   {"pixel_art", source.pixelArt},
                                   {"hud_crop", source.hudCrop},
                                   {"color_matrix", toText(kColorOverrides, source.colorMatrix)},
                                   {"color_range", toText(kRangeOverrides, source.colorRange)},
                                   {"trim",
                                    {{"top", source.trim.top},
                                     {"bottom", source.trim.bottom},
                                     {"left", source.trim.left},
                                     {"right", source.trim.right}}},
                                   {"covers", std::move(covers)}});
        // Written only when there are marks or areas, so ordinary files stay short.
        if (!marks.empty()) root["sources"].back()["marks"] = std::move(marks);
        if (!source.ignore.empty()) {
            OrderedJson areas = OrderedJson::array();
            for (const CoverRect& area : source.ignore) areas.push_back({{"x", area.x}, {"y", area.y}, {"width", area.width}, {"height", area.height}});
            root["sources"].back()["ignore"] = std::move(areas);
        }
    }
    root["sounds"] = OrderedJson::array();
    for (const ProjectSound& sound : project.sounds) {
        root["sounds"].push_back({{"kind", toText(kSfxKinds, sound.kind)}, {"file", relativeTo(sound.file, baseDir)}});
    }
    root["cuts"] = OrderedJson::array();
    for (const Cut& cut : project.cuts) {
        OrderedJson cutJson;
        cutJson["id"] = cut.id;
        cutJson["name"] = cut.name;
        if (cut.handEdited) cutJson["hand_edited"] = true;
        if (project.cuts.size() > 1) {
            const CutTiming& own = cut.timing;
            cutJson["timing"] = {{"music_in_ticks", own.musicIn.ticks()}, {"seed", own.seed}, {"kind", own.kind}, {"seconds", own.seconds}};
            // Written even when 0 or empty: what is left out is taken from the first cut.
            cutJson["timing"]["opening"] = own.opening;
            cutJson["timing"]["music_plan"] = OrderedJson::array();
            for (const MusicPiece& piece : own.musicPlan) cutJson["timing"]["music_plan"].push_back(pieceToJson(piece));
        }
        cutJson["clips"] = OrderedJson::array();
        for (const Clip& clip : cut.clips) {
            OrderedJson item = {{"id", clip.id},
                                {"source", clip.source},
                                {"source_in_ticks", clip.sourceIn.ticks()},
                                {"timeline_frame", clip.timelineFrame},
                                {"duration_frames", clip.durationFrames},
                                {"speed", clip.speed},
                                {"game_audio_gain_db", clip.gameAudioGainDb},
                                {"game_audio_muted", clip.gameAudioMuted},
                                {"locked", clip.locked},
                                {"transition", {{"type", toText(kTransitions, clip.transition.type)}, {"frames", clip.transition.frames}}},
                                {"ramp",
                                 {{"enabled", clip.ramp.enabled},
                                  {"slow_at_frame", clip.ramp.slowAtFrame},
                                  {"slow_frames", clip.ramp.slowFrames},
                                  {"slow_speed", clip.ramp.slowSpeed},
                                  {"lead_speed", clip.ramp.leadSpeed}}}};
            if (clip.hitFrame != -1) item["hit_frame"] = clip.hitFrame;
            if (clip.camera.move != CameraMove::Still) item["camera"] = {{"move", toText(kCameraMoves, clip.camera.move)}, {"strength", clip.camera.strength}};
            if (clip.look.effect != ShotEffect::None) item["look"] = {{"effect", toText(kShotEffects, clip.look.effect)}, {"strength", clip.look.strength}};
            if (clip.impact.enabled) {
                item["impact"] = {{"at_frame", clip.impact.atFrame}, {"hold_frames", clip.impact.holdFrames}, {"strength", clip.impact.strength}};
            }
            // Said either way for a muted clip that does not play at normal
            // speed: a file from before this was kept reads as "muted for its slow motion".
            if (clip.gameAudioMuted && (clip.ramp.enabled || clip.speed != 1.0 || clip.mutedForSpeed)) item["muted_for_speed"] = clip.mutedForSpeed;
            OrderedJson framing = OrderedJson::object();
            for (const auto& [key, value] : clip.framing) framing[key] = framingToJson(value);
            item["framing"] = std::move(framing);
            cutJson["clips"].push_back(std::move(item));
        }
        cutJson["overlays"] = OrderedJson::array();
        for (const Overlay& overlay : cut.overlays) {
            cutJson["overlays"].push_back({{"id", overlay.id},
                                           {"kind", toText(kOverlayKinds, overlay.kind)},
                                           {"text", overlay.text},
                                           {"file", relativeTo(overlay.file, baseDir)},
                                           {"style", overlay.style},
                                           {"anchor", toText(kAnchors, overlay.anchor)},
                                           {"scale", overlay.scale},
                                           {"animation", toText(kTextAnimations, overlay.animation)},
                                           {"timeline_frame", overlay.timelineFrame},
                                           {"duration_frames", overlay.durationFrames},
                                           {"locked", overlay.locked}});
            // Written only when some shape has its own place, so ordinary files stay short.
            if (!overlay.perShape.empty()) {
                OrderedJson shapes = OrderedJson::object();
                for (const auto& [key, place] : overlay.perShape) shapes[key] = {{"anchor", toText(kAnchors, place.anchor)}, {"scale", place.scale}};
                cutJson["overlays"].back()["per_shape"] = std::move(shapes);
            }
        }
        cutJson["sound_effects"] = OrderedJson::array();
        for (const SoundEffect& effect : cut.soundEffects) {
            OrderedJson item = {{"id", effect.id},
                                {"kind", toText(kSfxKinds, effect.kind)},
                                {"timeline_frame", effect.timelineFrame},
                                {"gain_db", effect.gainDb},
                                {"locked", effect.locked}};
            if (effect.motion != SfxMotion::Auto) item["motion"] = toText(kSfxMotions, effect.motion);
            cutJson["sound_effects"].push_back(std::move(item));
        }
        cutJson["audio_clips"] = OrderedJson::array();
        for (const AudioClip& clip : cut.audioClips) {
            cutJson["audio_clips"].push_back({{"id", clip.id},
                                              {"file", relativeTo(clip.file, baseDir)},
                                              {"timeline_frame", clip.timelineFrame},
                                              {"duration_frames", clip.durationFrames},
                                              {"gain_db", clip.gainDb},
                                              {"duck_music", clip.duckMusic}});
            // Written only when set, so ordinary files stay as they were.
            if (clip.sourceIn != Time{}) cutJson["audio_clips"].back()["source_in_ticks"] = clip.sourceIn.ticks();
            if (clip.duckDb != 6.0) cutJson["audio_clips"].back()["duck_db"] = clip.duckDb;
        }
        cutJson["end_card"] = {{"enabled", cut.endCard.enabled},
                               {"duration_frames", cut.endCard.durationFrames},
                               {"call_to_action", cut.endCard.callToAction}};
        if (!cut.chapters.empty()) {
            cutJson["chapters"] = OrderedJson::array();
            for (const Chapter& chapter : cut.chapters) cutJson["chapters"].push_back({{"title", chapter.title}, {"frame", chapter.frame}});
        }
        root["cuts"].push_back(std::move(cutJson));
    }
    // Written only when there is something, so ordinary trailer files stay as they were.
    if (!project.links.empty()) {
        root["links"] = OrderedJson::array();
        for (const Link& link : project.links) root["links"].push_back({{"label", link.label}, {"url", link.url}, {"qr", link.qr}});
    }
    if (project.mode == ProjectMode::Spotlight || project.spotlight != Spotlight{}) {
        const Spotlight& spot = project.spotlight;
        OrderedJson moves = OrderedJson::array();
        for (const Move& move : spot.moves) {
            OrderedJson instances = OrderedJson::array();
            for (const MoveInstance& instance : move.instances) {
                instances.push_back({{"source", instance.source}, {"in_ticks", instance.in.ticks()}, {"out_ticks", instance.out.ticks()}});
            }
            moves.push_back({{"id", move.id}, {"name", move.name}, {"cut_speed", move.cutSpeed}, {"instances", std::move(instances)}});
        }
        root["spotlight"] = {{"character", spot.character},
                             {"subtitle", spot.subtitle},
                             {"portrait", relativeTo(spot.portrait, baseDir)},
                             {"portrait_opacity", spot.portraitOpacity},
                             {"reveal", toText(kReveals, spot.reveal)},
                             {"beat_sync", spot.beatSync},
                             {"cut_speed", spot.cutSpeed},
                             {"cold_open", spot.coldOpen},
                             {"intensity", toText(kIntensities, spot.intensity)},
                             {"look", toText(kLooks, spot.look)},
                             {"end_card_seconds", spot.endCardSeconds},
                             {"moves", std::move(moves)}};
    }
    if (project.mode == ProjectMode::DevLog || project.devlog != DevLog{}) {
        const DevLog& log = project.devlog;
        OrderedJson cutaways = OrderedJson::array(), chapters = OrderedJson::array();
        for (const std::string& id : log.cutaways) cutaways.push_back({{"source", id}});
        for (const DevLogChapter& chapter : log.chapters) chapters.push_back({{"title", chapter.title}, {"at_ticks", chapter.at.ticks()}});
        OrderedJson words = OrderedJson::array();
        for (const CaptionWord& word : log.words) words.push_back(OrderedJson::array({word.text, word.in.ticks(), word.out.ticks()}));
        root["devlog"] = {{"recording", log.recording},
                          {"cutaways", std::move(cutaways)},
                          {"chapters", std::move(chapters)},
                          {"hook_in_ticks", log.hookIn.ticks()},
                          {"hook_out_ticks", log.hookOut.ticks()},
                          {"episode", log.episode},
                          {"hook", log.hook},
                          {"title_card", log.titleCard},
                          {"trim_silences", log.trimSilences},
                          {"silence_seconds", log.silenceSeconds},
                          {"zoom_punches", log.zoomPunches},
                          {"use_cutaways", log.useCutaways},
                          {"music_bed", log.musicBed},
                          {"music_duck_db", log.musicDuckDb},
                          {"chapter_cards", log.chapterCards},
                          {"progress_bar", log.progressBar},
                          {"episode_lower_third", log.episodeLowerThird},
                          {"captions", log.captions},
                          {"words", std::move(words)},
                          {"words_from", log.wordsFrom.empty() ? std::string{} : relativeTo(log.wordsFrom, baseDir)},
                          {"end_card_seconds", log.endCardSeconds}};
    }
    // A stray byte that is not UTF-8 becomes a replacement mark: it must never keep a project from being saved.
    return root.dump(2, ' ', false, OrderedJson::error_handler_t::replace) + "\n";
}

std::optional<std::string> saveProject(const Project& project, const fs::path& file) {
    if (const std::string problem = validateProject(project); !problem.empty()) {
        return "the project is not valid and was not saved: " + problem;
    }
    std::error_code ec;
    fs::path baseDir = fs::absolute(file, ec).parent_path();
    if (ec) baseDir = file.parent_path();
    try {
        return replaceFileContents(file, projectToJson(project, baseDir));
    } catch (const std::exception& e) {
        return std::string("the project could not be written: ") + e.what();
    }
}

}  // namespace tbr
