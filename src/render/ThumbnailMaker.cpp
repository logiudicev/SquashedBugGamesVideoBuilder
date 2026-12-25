#include "render/ThumbnailMaker.hpp"

#include "core/PathText.hpp"
#include "graphics/BoxArt.hpp"
#include "media/ImageFile.hpp"
#include "render/ProjectRenderer.hpp"

#include <algorithm>
#include <array>
#include <iterator>
#include <utility>

namespace tbr {

namespace fs = std::filesystem;

namespace {

/// A frame that may do, judged on a small picture of it.
struct Candidate {
    std::int64_t frame = 0;
    std::size_t clip = 0;
    float x = 0.5f, y = 0.55f;
    double score = 0;
    media::Image small;
};

/// The project with nothing over its pictures: no texts, cards, transitions,
/// camera moves or effects, every shot whole and in the middle.
Project bare(const Project& project, const std::string& cutId) {
    Project out = project;
    std::erase_if(out.cuts, [&](const Cut& cut) { return cut.id != cutId; });
    Cut& cut = out.cuts.front();
    cut.overlays.clear();
    cut.endCard.enabled = false;
    for (Clip& clip : cut.clips) {
        clip.transition = {};
        clip.camera = {};
        clip.look = {};
        clip.impact = {};
        clip.framing.clear();
    }
    out.musicCredit.show = false;
    return out;
}

constexpr OutputPreset kSmall{"thumbnail-small", "", AspectClass::Landscape16x9, 640, 360, ""};
constexpr OutputPreset kLarge{"thumbnail-large", "", AspectClass::Landscape16x9, 3840, 2160, ""};
constexpr std::size_t kMostShots = 60;    // looked at: spread over the video when there are more
constexpr std::size_t kMomentsPerSet = 6;

}  // namespace

const std::vector<ThumbnailPlace>& thumbnailPlaces() {
    static const std::vector<ThumbnailPlace> places{
        {"youtube", "YouTube", 3840, 2160},
        {"tiktok-reels-shorts", "TikTok, Reels and Shorts cover", 1080, 1920},
        {"instagram-post", "Instagram post", 1080, 1350},
        {"square", "Square (Facebook, X)", 1080, 1080},
    };
    return places;
}

std::vector<std::string> automaticThumbnailWords(const BrandConfig& brand) {
    std::vector<std::string> out;
    for (const std::string& line : brand.featureCallouts) {
        const std::string words = graphics::thumbnailWords(line);
        if (!words.empty() && std::find(out.begin(), out.end(), words) == out.end()) out.push_back(words);
        if (out.size() == 2) break;
    }
    if (!brand.gameTitle.empty()) out.push_back(brand.gameTitle);
    return out;
}

ThumbnailSet makeThumbnails(const Project& project, const BrandConfig& brand, const ThumbnailOptions& options) {
    ThumbnailSet set;
    const auto fail = [&](const std::string& why) {
        set.error = why;
        return set;
    };
    const Cut* cut = options.cutId.empty() ? (project.cuts.empty() ? nullptr : &project.cuts.front()) : project.findCut(options.cutId);
    if (!cut || cut->clips.empty()) return fail("make a video first: the thumbnails come from its shots");
    if (options.frame >= cut->bodyFrames()) return fail("that frame is not in the video's shots");
    std::vector<ThumbnailPlace> places;
    for (const ThumbnailPlace& place : thumbnailPlaces()) {
        if (options.places.empty() || std::find(options.places.begin(), options.places.end(), place.id) != options.places.end()) places.push_back(place);
    }
    if (places.empty()) return fail("no such place for a thumbnail");
    std::error_code ec;
    fs::create_directories(options.folder, ec);
    if (ec) return fail("cannot create the folder " + pathToUtf8(options.folder) + ": " + ec.message());
    const auto progress = [&](double done) { return !options.progress || options.progress(done); };

    const Project clean = bare(project, cut->id);
    const Cut& shots = clean.cuts.front();
    RenderOptions render;
    render.cutId = cut->id;
    render.preset = kSmall;
    render.missingFootageAsPlaceholder = false;

    // --- look at the shots ----------------------------------------------------
    std::vector<Candidate> found;
    {
        CutRenderer renderer(clean, brand, render);
        if (std::string error = renderer.prepare(); !error.empty()) return fail(error);
        std::vector<std::size_t> look;
        const std::size_t count = std::min(shots.clips.size(), kMostShots);
        for (std::size_t i = 0; i < count; ++i) look.push_back(i * shots.clips.size() / count);
        const Clip* chosen = options.frame >= 0 ? shots.clipAt(options.frame) : nullptr;
        if (chosen) {
            const auto at = static_cast<std::size_t>(chosen - shots.clips.data());
            if (std::find(look.begin(), look.end(), at) == look.end()) look.push_back(at);
            std::sort(look.begin(), look.end());
        }
        const auto step = std::max<std::int64_t>(1, clean.frameRate.indexAt(Time::fromSecondsRounded(0.05)));
        for (std::size_t n = 0; n < look.size(); ++n) {
            if (!progress(0.45 * static_cast<double>(n) / static_cast<double>(look.size()))) return fail("canceled");
            const Clip& clip = shots.clips[look[n]];
            const Clip* placed = nullptr;  // the edit's own idea of where the hero is
            for (const Clip& c : cut->clips) {
                if (c.id == clip.id) placed = &c;
            }
            // Around the blow, where arms and blood fly; without one, the middle.
            const std::int64_t middle = clip.hitFrame >= 0 && clip.hitFrame < clip.durationFrames ? clip.hitFrame : clip.durationFrames / 2;
            std::vector<media::Image> pictures;
            std::vector<std::int64_t> frames;
            for (std::int64_t k = -1; k <= 4; ++k) {
                const std::int64_t at = std::clamp<std::int64_t>(middle + k * step, 0, clip.durationFrames - 1);
                if (frames.empty() || at > frames.back()) frames.push_back(at);
            }
            const std::int64_t own = &clip == chosen ? options.frame - clip.timelineFrame : -1;
            if (own >= 0) {
                frames = {std::max<std::int64_t>(0, own - step), own, std::min(clip.durationFrames - 1, own + step)};
                frames.erase(std::unique(frames.begin(), frames.end()), frames.end());
            }
            for (const std::int64_t at : frames) {
                media::Image picture;
                if (std::string error = renderer.drawFrame(clip.timelineFrame + at, picture); !error.empty()) return fail(error);
                pictures.push_back(std::move(picture));
            }
            float nearX = -1.0f;
            if (placed) {
                if (const auto framing = placed->framing.find("9:16"); framing != placed->framing.end()) nearX = static_cast<float>(framing->second.centerXAt(middle));
            }
            Candidate best;
            best.score = -1;
            for (std::size_t i = 0; i < pictures.size(); ++i) {
                if (own >= 0 && frames[i] != own) continue;
                Candidate candidate;
                candidate.frame = clip.timelineFrame + frames[i];
                candidate.clip = look[n];
                const std::size_t other = i + 1 < pictures.size() ? i + 1 : i > 0 ? i - 1 : i;
                const double movement = graphics::findFocus(pictures[i], pictures[other], nearX, candidate.x, candidate.y);
                candidate.score = graphics::judgeFrame(pictures[i], candidate.x, candidate.y) + (clip.hitFrame >= 0 ? 0.18 : 0.0) + 0.25 * movement;
                if (own >= 0) candidate.score = 1e3;  // the user's choice comes first
                if (candidate.score > best.score) candidate.small = pictures[i], best = std::move(candidate);
            }
            found.push_back(std::move(best));
        }
        for (const std::string& warning : renderer.report().warnings) set.warnings.push_back(warning);
    }

    // --- choose: the best first, each unlike those before it ---------------------
    std::stable_sort(found.begin(), found.end(), [](const Candidate& a, const Candidate& b) { return a.score > b.score; });
    std::vector<Candidate> moments;
    for (const double unlike : {0.30, 0.15, 0.0}) {
        for (Candidate& candidate : found) {
            if (candidate.small.empty()) continue;
            const bool fresh = std::all_of(moments.begin(), moments.end(), [&](const Candidate& m) { return graphics::frameDifference(m.small, candidate.small) >= unlike; });
            if (fresh) moments.push_back(std::move(candidate)), candidate.small = {};
        }
    }
    const std::size_t sets = std::max<std::size_t>(1, moments.size() / kMomentsPerSet);
    const std::size_t from = options.frame >= 0 ? 0 : (static_cast<std::size_t>(std::max(options.set, 0)) % sets) * kMomentsPerSet;
    // Which moment each design gets. "Two moments" sets the first against the one that looks least like it.
    std::array<std::size_t, kMomentsPerSet> momentFor{};
    for (std::size_t n = 0; n < kMomentsPerSet; ++n) momentFor[n] = options.frame >= 0 ? 0 : (from + n) % moments.size();
    double furthest = -1.0;
    for (std::size_t i = 0; i < std::min<std::size_t>(moments.size(), 16); ++i) {
        const std::size_t at = (from + i) % moments.size();
        if (at == momentFor[0]) continue;
        const double worth = moments[at].score + 1.5 * graphics::frameDifference(moments[momentFor[0]].small, moments[at].small);
        if (worth > furthest) furthest = worth, momentFor[2] = at;
    }

    // --- take them at full size ----------------------------------------------------
    std::vector<graphics::ThumbnailShot> taken(kMomentsPerSet);
    {
        render.preset = kLarge;
        CutRenderer renderer(clean, brand, render);
        if (std::string error = renderer.prepare(); !error.empty()) return fail(error);
        for (std::size_t n = 0; n < kMomentsPerSet; ++n) {
            if (!progress(0.45 + 0.10 * static_cast<double>(n) / kMomentsPerSet)) return fail("canceled");
            const Candidate& moment = moments[momentFor[n]];
            if (std::string error = renderer.drawFrame(moment.frame, taken[n].picture); !error.empty()) return fail(error);
            taken[n].focusX = moment.x, taken[n].focusY = moment.y;
        }
    }

    // --- draw ------------------------------------------------------------------------
    const std::vector<std::string> automatic = automaticThumbnailWords(brand);
    const std::string typed = !options.words.empty() ? options.words : project.thumbnailWords;
    const std::string first = !typed.empty() ? typed : automatic.empty() ? std::string() : automatic[0];
    const std::string second = automatic.size() > 2 ? automatic[1] : std::string();
    const auto bait = [&](int n) { return !project.clickbaitWords.empty() ? project.clickbaitWords : graphics::clickbaitWords(std::max(options.set, 0) * 2 + n); };
    const double each = 0.45 / static_cast<double>(places.size() * (std::size(graphics::kThumbnailDesigns) + 1));
    double done = 0.55;
    for (const ThumbnailPlace& place : places) {
        char letter = 'A';
        for (const graphics::ThumbnailDesign design : graphics::kThumbnailDesigns) {
            if (!progress(done)) return fail("canceled");
            done += each;
            std::vector<graphics::ThumbnailShot> use;
            std::string words;
            switch (design) {
                case graphics::ThumbnailDesign::BigHit: use = {taken[0]}, words = first; break;
                case graphics::ThumbnailDesign::CloseUp: use = {taken[1]}; break;
                case graphics::ThumbnailDesign::TwoMoments: use = {taken[0], taken[2]}, words = typed.empty() ? second : std::string(); break;
                case graphics::ThumbnailDesign::WholeFight: use = {taken[3]}, words = brand.gameTitle; break;
                case graphics::ThumbnailDesign::ClickbaitCircle: use = {taken[4]}, words = bait(0); break;
                case graphics::ThumbnailDesign::ClickbaitZoom: use = {taken[5]}, words = bait(1); break;
            }
            std::string error;
            const media::Image picture = graphics::composeThumbnail(design, use, words, brand, place.width, place.height, error);
            if (picture.empty()) return fail(error);
            const fs::path file = options.folder / (std::string(place.id) + "-" + letter++ + "-" + graphics::thumbnailDesignId(design) + ".jpg");
            if (error = media::saveJpeg(picture, file); !error.empty()) return fail(error);
            set.files.push_back({file, place.id, graphics::thumbnailDesignId(design)});
        }
        // The game as a big-box release: made of the brand alone.
        if (!progress(done)) return fail("canceled");
        done += each;
        graphics::BoxArtOptions box;
        const int shrink = place.width > 2000 ? 2 : 1;  // drawn supersampled: large ones take long and show no more
        box.width = place.width / shrink, box.height = place.height / shrink;
        std::string error;
        const media::Image picture = graphics::renderBoxArt(brand, box, error);
        if (picture.empty()) {
            set.warnings.push_back("no box art: " + error);
            continue;
        }
        const fs::path file = options.folder / (std::string(place.id) + "-" + letter + "-box-art.jpg");
        if (error = media::saveJpeg(picture, file); !error.empty()) return fail(error);
        set.files.push_back({file, place.id, "box-art"});
    }
    (void)progress(1.0);
    return set;
}

}  // namespace tbr
