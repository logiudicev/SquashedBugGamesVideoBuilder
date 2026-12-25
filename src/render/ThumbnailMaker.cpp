#include "render/ThumbnailMaker.hpp"

#include "core/PathText.hpp"
#include "graphics/BoxArt.hpp"
#include "media/ImageFile.hpp"
#include "render/ProjectRenderer.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <fstream>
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
constexpr std::size_t kMostLooks = 60;    // places in the video looked at, spread over it
constexpr std::size_t kMomentsKept = 12;  // beside a set, to choose from by hand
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

namespace {

using Json = nlohmann::ordered_json;
constexpr const char* kAlbumFile = "thumbnails.json";

float number(const Json& node, const char* key, float fallback, float least, float most) {
    const auto it = node.find(key);
    return it != node.end() && it->is_number() ? std::clamp(it->get<float>(), least, most) : fallback;
}
std::string text(const Json& node, const char* key) {
    const auto it = node.find(key);
    return it != node.end() && it->is_string() ? it->get<std::string>() : std::string();
}
bool yes(const Json& node, const char* key, bool fallback) {
    const auto it = node.find(key);
    return it != node.end() && it->is_boolean() ? it->get<bool>() : fallback;
}
/// A name inside the set's folder, never a way out of it.
fs::path inside(const fs::path& folder, const std::string& name) {
    const fs::path path = pathFromUtf8(name).lexically_normal();
    if (path.empty() || path.is_absolute() || path.has_root_name() || *path.begin() == "..") return {};
    return folder / path;
}

/// Every number of an edit with its name and range, to write and to read by one list.
template <typename Edit, typename Visit>
void eachNumber(Edit& e, Visit&& visit) {
    visit("picture_x", e.picture[0].x, -4.0f, 4.0f), visit("picture_y", e.picture[0].y, -4.0f, 4.0f);
    visit("picture2_x", e.picture[1].x, -4.0f, 4.0f), visit("picture2_y", e.picture[1].y, -4.0f, 4.0f);
    visit("zoom", e.zoom[0], 0.5f, 4.0f), visit("zoom2", e.zoom[1], 0.5f, 4.0f);
    visit("words_x", e.words.x, -1.0f, 1.0f), visit("words_y", e.words.y, -1.0f, 1.0f), visit("words_size", e.wordsSize, 0.3f, 2.5f);
    visit("circle_x", e.circle.x, -1.0f, 1.0f), visit("circle_y", e.circle.y, -1.0f, 1.0f), visit("circle_size", e.circleSize, 0.3f, 2.5f);
    visit("spot_x", e.spot.x, -1.0f, 1.0f), visit("spot_y", e.spot.y, -1.0f, 1.0f), visit("spot_size", e.spotSize, 0.3f, 2.5f);
    visit("arrow_x", e.arrow.x, -1.0f, 1.0f), visit("arrow_y", e.arrow.y, -1.0f, 1.0f);
    visit("brightness", e.brightness, -1.0f, 1.0f), visit("color", e.color, 0.0f, 2.0f);
}

}  // namespace

std::optional<graphics::ThumbnailDesign> findThumbnailDesign(const std::string& id) {
    for (const graphics::ThumbnailDesign design : graphics::kThumbnailDesigns) {
        if (id == graphics::thumbnailDesignId(design)) return design;
    }
    return std::nullopt;
}

std::string saveThumbnailAlbum(const ThumbnailAlbum& album) {
    Json root;
    root["version"] = 1;
    root["set"] = album.set;
    root["moments"] = Json::array();
    for (const ThumbnailMoment& moment : album.moments) {
        root["moments"].push_back({{"file", "moments/" + pathToUtf8(moment.file.filename())}, {"frame", moment.frame}, {"x", moment.x}, {"y", moment.y}});
    }
    root["pictures"] = Json::array();
    for (const ThumbnailPicture& picture : album.pictures) {
        Json node{{"file", pathToUtf8(picture.file.filename())}, {"place", picture.place}, {"design", picture.design}};
        node["moments"] = {picture.moment[0], picture.moment[1]};
        node["words"] = picture.words;
        if (picture.ownWords) node["own_words"] = true;
        if (picture.edit != graphics::ThumbnailEdit{}) {
            Json edit;
            eachNumber(picture.edit, [&](const char* key, float value, float, float) { edit[key] = value; });
            edit["arrow"] = picture.edit.showArrow;
            edit["circle"] = picture.edit.showCircle;
            node["edit"] = std::move(edit);
        }
        root["pictures"].push_back(std::move(node));
    }
    const fs::path file = album.folder / kAlbumFile;
    fs::path part = file;
    part += ".part";
    {
        std::ofstream stream(part, std::ios::binary);
        stream << root.dump(2, ' ', false, Json::error_handler_t::replace) << "\n";
        stream.flush();
        if (!stream) return "cannot write " + pathToUtf8(file);
    }
    std::error_code ec;
    fs::rename(part, file, ec);
    return ec ? "cannot write " + pathToUtf8(file) + ": " + ec.message() : std::string();
}

ThumbnailAlbum loadThumbnailAlbum(const fs::path& folder, std::string& error) {
    error.clear();
    ThumbnailAlbum album;
    album.folder = folder;
    std::ifstream stream(folder / kAlbumFile, std::ios::binary);
    if (!stream) {
        error = "there is no set of thumbnails in " + pathToUtf8(folder);
        return album;
    }
    const Json root = Json::parse(stream, nullptr, false);
    if (!root.is_object() || !root.contains("pictures") || !root["pictures"].is_array() || !root.contains("moments") || !root["moments"].is_array()) {
        error = "the list of thumbnails in " + pathToUtf8(folder) + " cannot be read";
        return album;
    }
    album.set = static_cast<int>(number(root, "set", 0.0f, 0.0f, 1e6f));
    for (const Json& node : root["moments"]) {
        if (!node.is_object()) continue;
        ThumbnailMoment moment;
        moment.file = inside(folder, text(node, "file"));
        if (const auto it = node.find("frame"); it != node.end() && it->is_number_integer()) moment.frame = it->get<std::int64_t>();
        moment.x = number(node, "x", 0.5f, 0.0f, 1.0f), moment.y = number(node, "y", 0.55f, 0.0f, 1.0f);
        album.moments.push_back(std::move(moment));  // kept even when unusable: pictures count them
    }
    for (const Json& node : root["pictures"]) {
        if (!node.is_object()) continue;
        ThumbnailPicture picture;
        picture.file = inside(folder, text(node, "file"));
        picture.place = text(node, "place"), picture.design = text(node, "design"), picture.words = text(node, "words");
        picture.ownWords = yes(node, "own_words", false);
        const bool known = std::any_of(thumbnailPlaces().begin(), thumbnailPlaces().end(), [&](const ThumbnailPlace& place) { return picture.place == place.id; });
        if (picture.file.empty() || !known || (picture.design != "box-art" && !findThumbnailDesign(picture.design))) continue;
        if (const auto it = node.find("moments"); it != node.end() && it->is_array()) {
            for (std::size_t i = 0; i < std::min<std::size_t>(it->size(), 2); ++i) {
                if ((*it)[i].is_number_integer()) picture.moment[i] = static_cast<int>(std::clamp<std::int64_t>((*it)[i].get<std::int64_t>(), 0, std::max<std::int64_t>(0, static_cast<std::int64_t>(album.moments.size()) - 1)));
            }
        }
        if (const auto it = node.find("edit"); it != node.end() && it->is_object()) {
            eachNumber(picture.edit, [&](const char* key, float& value, float least, float most) { value = number(*it, key, value, least, most); });
            picture.edit.showArrow = yes(*it, "arrow", true), picture.edit.showCircle = yes(*it, "circle", true);
        }
        album.pictures.push_back(std::move(picture));
    }
    return album;
}

media::Image drawThumbnail(const ThumbnailPicture& picture, std::span<const graphics::ThumbnailShot> shots, const BrandConfig& brand, int width, int height,
                           std::string& error, graphics::ThumbnailHandles* handles) {
    const auto design = findThumbnailDesign(picture.design);
    if (!design) {
        error = "this picture is not made from the video";
        return {};
    }
    return graphics::composeThumbnail(*design, shots, picture.words, brand, width, height, error, picture.edit, handles);
}

std::string redrawThumbnail(const ThumbnailAlbum& album, const ThumbnailPicture& picture, const BrandConfig& brand) {
    std::vector<graphics::ThumbnailShot> shots;
    std::string error;
    for (int i = 0; i < (picture.design == "two-moments" ? 2 : 1); ++i) {
        const auto at = static_cast<std::size_t>(picture.moment[i]);
        if (at >= album.moments.size()) return "the frame for this picture is missing";
        graphics::ThumbnailShot shot;
        shot.picture = media::loadImage(album.moments[at].file, error);
        if (shot.picture.empty()) return error;
        shot.focusX = album.moments[at].x, shot.focusY = album.moments[at].y;
        shots.push_back(std::move(shot));
    }
    for (const ThumbnailPlace& place : thumbnailPlaces()) {
        if (picture.place != place.id) continue;
        const media::Image drawn = drawThumbnail(picture, shots, brand, place.width, place.height, error);
        return drawn.empty() ? error : media::saveJpeg(drawn, picture.file);
    }
    return "no such place for a thumbnail";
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
        // Where to look: at every blow, and between them as often as time allows. A
        // video of a few long shots has as many good frames as one of many short ones.
        struct Look {
            std::size_t clip;
            std::int64_t at;  // frame of the clip
            bool hit;
        };
        std::vector<Look> look;
        const Clip* chosen = options.frame >= 0 ? shots.clipAt(options.frame) : nullptr;
        const std::size_t count = std::min(shots.clips.size(), kMostLooks), each = std::max<std::size_t>(1, kMostLooks / count);
        // (Closer together in a very short video, so that there is always enough to choose from.)
        for (const double seconds : {0.4, 0.2, 0.1}) {
            look.clear();
            const std::int64_t apart = std::max<std::int64_t>(1, clean.frameRate.indexAt(Time::fromSecondsRounded(seconds)));
            for (std::size_t i = 0; i < count; ++i) {
                const std::size_t at = i * shots.clips.size() / count;
                const Clip& clip = shots.clips[at];
                const bool hit = clip.hitFrame >= 0 && clip.hitFrame < clip.durationFrames;
                if (hit) look.push_back({at, clip.hitFrame, true});
                const std::int64_t most = static_cast<std::int64_t>(each) - (hit ? 1 : 0), least = hit ? 0 : 1;
                const std::int64_t more = std::max(least, std::min(most, clip.durationFrames / apart));
                for (std::int64_t k = 0; k < more; ++k) {
                    const std::int64_t frame = clip.durationFrames * (2 * k + 1) / (2 * more);
                    if (!hit || std::abs(frame - clip.hitFrame) >= apart) look.push_back({at, frame, false});
                }
            }
            if (look.size() >= 3 * kMomentsPerSet) break;
        }
        if (chosen) look.insert(look.begin(), {static_cast<std::size_t>(chosen - shots.clips.data()), options.frame - chosen->timelineFrame, false});
        const auto step = std::max<std::int64_t>(1, clean.frameRate.indexAt(Time::fromSecondsRounded(0.05)));
        for (std::size_t n = 0; n < look.size(); ++n) {
            if (!progress(0.45 * static_cast<double>(n) / static_cast<double>(look.size()))) return fail("canceled");
            const Clip& clip = shots.clips[look[n].clip];
            const Clip* placed = nullptr;  // the edit's own idea of where the hero is
            for (const Clip& c : cut->clips) {
                if (c.id == clip.id) placed = &c;
            }
            // Around the blow, where arms and blood fly.
            const std::int64_t middle = look[n].at;
            std::vector<media::Image> pictures;
            std::vector<std::int64_t> frames;
            for (std::int64_t k = look[n].hit ? -1 : 0; k <= (look[n].hit ? 4 : 2); ++k) {
                const std::int64_t at = std::clamp<std::int64_t>(middle + k * step, 0, clip.durationFrames - 1);
                if (frames.empty() || at > frames.back()) frames.push_back(at);
            }
            const std::int64_t own = chosen && n == 0 ? middle : -1;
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
                candidate.clip = look[n].clip;
                const std::size_t other = i + 1 < pictures.size() ? i + 1 : i > 0 ? i - 1 : i;
                const double movement = graphics::findFocus(pictures[i], pictures[other], nearX, candidate.x, candidate.y);
                candidate.score = graphics::judgeFrame(pictures[i], candidate.x, candidate.y) + (look[n].hit ? 0.18 : 0.0) + 0.25 * movement;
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
    // Each set goes on where the one before it stopped; when all have had their
    // turn it starts over, one further on, so that a design gets another frame.
    const std::size_t turn = static_cast<std::size_t>(std::max(options.set, 0)), rounds = std::max<std::size_t>(1, moments.size() / kMomentsPerSet);
    const std::size_t from = options.frame >= 0 ? 0 : (turn % rounds) * kMomentsPerSet + turn / rounds;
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

    // --- take them at full size, and a few more to choose from by hand ----------------
    ThumbnailAlbum album;
    album.folder = options.folder;
    album.set = std::max(options.set, 0);
    std::vector<std::size_t> kept;
    std::array<int, kMomentsPerSet> keptAs{};
    const auto keep = [&](std::size_t moment) {
        const auto at = std::find(kept.begin(), kept.end(), moment);
        if (at != kept.end()) return static_cast<int>(at - kept.begin());
        kept.push_back(moment);
        return static_cast<int>(kept.size()) - 1;
    };
    for (std::size_t n = 0; n < kMomentsPerSet; ++n) keptAs[n] = keep(momentFor[n]);
    for (std::size_t i = 0; i < moments.size() && kept.size() < kMomentsKept; ++i) (void)keep((from + i) % moments.size());
    std::vector<graphics::ThumbnailShot> taken(kMomentsPerSet);
    fs::create_directories(options.folder / "moments", ec);
    if (ec) return fail("cannot create a folder in " + pathToUtf8(options.folder) + ": " + ec.message());
    {
        render.preset = kLarge;
        CutRenderer renderer(clean, brand, render);
        if (std::string error = renderer.prepare(); !error.empty()) return fail(error);
        for (std::size_t n = 0; n < kept.size(); ++n) {
            if (!progress(0.45 + 0.15 * static_cast<double>(n) / static_cast<double>(kept.size()))) return fail("canceled");
            const Candidate& moment = moments[kept[n]];
            graphics::ThumbnailShot shot;
            if (std::string error = renderer.drawFrame(moment.frame, shot.picture); !error.empty()) return fail(error);
            shot.focusX = moment.x, shot.focusY = moment.y;
            ThumbnailMoment record;
            record.file = options.folder / "moments" / ("moment-" + std::to_string(n + 1) + ".jpg");
            record.frame = moment.frame, record.x = moment.x, record.y = moment.y;
            if (std::string error = media::saveJpeg(shot.picture, record.file); !error.empty()) return fail(error);
            album.moments.push_back(record);
            if (n < taken.size()) taken[n] = std::move(shot);  // the designs' own come first
        }
    }

    // --- draw ------------------------------------------------------------------------
    const std::vector<std::string> automatic = automaticThumbnailWords(brand);
    const std::string typed = !options.words.empty() ? options.words : project.thumbnailWords;
    const std::string first = !typed.empty() ? typed : automatic.empty() ? std::string() : automatic[0];
    const std::string second = automatic.size() > 2 ? automatic[1] : std::string();
    const auto bait = [&](int n) { return !project.clickbaitWords.empty() ? project.clickbaitWords : graphics::clickbaitWords(std::max(options.set, 0) * 2 + n); };
    const double each = 0.40 / static_cast<double>(places.size() * (std::size(graphics::kThumbnailDesigns) + 1));
    double done = 0.60;
    for (const ThumbnailPlace& place : places) {
        char letter = 'A';
        for (const graphics::ThumbnailDesign design : graphics::kThumbnailDesigns) {
            if (!progress(done)) return fail("canceled");
            done += each;
            ThumbnailPicture picture;
            picture.place = place.id;
            picture.design = graphics::thumbnailDesignId(design);
            picture.file = options.folder / (picture.place + "-" + letter++ + "-" + picture.design + ".jpg");
            switch (design) {
                case graphics::ThumbnailDesign::BigHit: picture.moment[0] = keptAs[0], picture.words = first; break;
                case graphics::ThumbnailDesign::CloseUp: picture.moment[0] = keptAs[1]; break;
                case graphics::ThumbnailDesign::TwoMoments: picture.moment[0] = keptAs[0], picture.moment[1] = keptAs[2], picture.words = typed.empty() ? second : std::string(); break;
                case graphics::ThumbnailDesign::WholeFight: picture.moment[0] = keptAs[3], picture.words = brand.gameTitle; break;
                case graphics::ThumbnailDesign::ClickbaitCircle: picture.moment[0] = keptAs[4], picture.words = bait(0); break;
                case graphics::ThumbnailDesign::ClickbaitZoom: picture.moment[0] = keptAs[5], picture.words = bait(1); break;
            }
            // (Lent to the drawing and taken back: they are 33 MB each.)
            std::vector<graphics::ThumbnailShot> use;
            const int shown = design == graphics::ThumbnailDesign::TwoMoments ? 2 : 1;
            for (int i = 0; i < shown; ++i) {
                graphics::ThumbnailShot& shot = taken[static_cast<std::size_t>(picture.moment[i])];
                if (i == 1 && picture.moment[1] == picture.moment[0]) use.push_back(use.front());
                else use.push_back(std::move(shot));
            }
            std::string error;
            const media::Image drawn = drawThumbnail(picture, use, brand, place.width, place.height, error);
            for (int i = 0; i < shown; ++i) {
                if (i == 0 || picture.moment[1] != picture.moment[0]) taken[static_cast<std::size_t>(picture.moment[i])] = std::move(use[static_cast<std::size_t>(i)]);
            }
            if (drawn.empty()) return fail(error);
            const fs::path file = picture.file;
            if (error = media::saveJpeg(drawn, file); !error.empty()) return fail(error);
            album.pictures.push_back(std::move(picture));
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
        ThumbnailPicture record;
        record.file = file, record.place = place.id, record.design = "box-art";
        album.pictures.push_back(std::move(record));
    }
    if (std::string error = saveThumbnailAlbum(album); !error.empty()) return fail(error);
    (void)progress(1.0);
    return set;
}

}  // namespace tbr
