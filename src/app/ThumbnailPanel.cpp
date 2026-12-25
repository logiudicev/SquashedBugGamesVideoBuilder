// The thumbnails window: makes a set from the video's best moments, shows
// every picture of it, and opens any of them to move its circles, arrow,
// words and picture about. What is changed is drawn at once and written over
// the picture's file in the background.

#include "app/Editor.hpp"

#include "core/PathText.hpp"
#include "media/ImageFile.hpp"
#include "ui/ImGuiBgfx.hpp"

#include <SDL3/SDL_misc.h>
#include <SDL3/SDL_timer.h>
#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <future>
#include <string>

namespace tbr {
namespace {

namespace fs = std::filesystem;
using graphics::ThumbnailDesign;
using graphics::ThumbnailEdit;
using graphics::ThumbnailHandles;

constexpr ImVec4 kHint{1.0f, 0.78f, 0.35f, 1.0f};
constexpr ImVec4 kBad{1.0f, 0.45f, 0.4f, 1.0f};
constexpr int kDrawnSize = 960;  // of the picture being changed, on its longer side

/// The picture at most `most` pixels a side: a set at full size would take 600 MB.
media::Image shrunk(const media::Image& image, int most) {
    const int step = std::max(1, (std::max(image.width, image.height) + most - 1) / most);
    media::Image out(image.width / step, image.height / step);
    for (int y = 0; y < out.height; ++y) {
        for (int x = 0; x < out.width; ++x) {
            for (int c = 0; c < 4; ++c) {
                int sum = 0;
                for (int j = 0; j < step; ++j) {
                    for (int i = 0; i < step; ++i) sum += image.at(x * step + i, y * step + j)[c];
                }
                out.at(x, y)[c] = static_cast<std::uint8_t>(sum / (step * step));
            }
        }
    }
    return out;
}

bgfx::TextureHandle textureOf(const media::Image& image) {
    return bgfx::createTexture2D(static_cast<std::uint16_t>(image.width), static_cast<std::uint16_t>(image.height), false, 1, bgfx::TextureFormat::RGBA8,
                                 BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP, bgfx::copy(image.pixels.data(), static_cast<std::uint32_t>(image.pixels.size())));
}

void forget(bgfx::TextureHandle& texture) {
    if (bgfx::isValid(texture)) bgfx::destroy(texture);
    texture = BGFX_INVALID_HANDLE;
}

const ThumbnailPlace& placeOf(const ThumbnailPicture& picture) {
    for (const ThumbnailPlace& place : thumbnailPlaces()) {
        if (picture.place == place.id) return place;
    }
    return thumbnailPlaces().front();
}

std::string captionOf(const ThumbnailPicture& picture) {
    const auto design = findThumbnailDesign(picture.design);
    return design ? graphics::thumbnailDesignLabel(*design) : "Box art";
}

bool isBait(const ThumbnailPicture& picture) { return picture.design.rfind("clickbait", 0) == 0; }

/// What can be taken hold of on a picture; the numbers are thumbnailDrag_'s.
enum Hold { kNothing = -1, kPicture, kPicture2, kWords, kCircle, kSpot, kArrow };

}  // namespace

// --- a set ---------------------------------------------------------------------------

void Editor::openThumbnails(const fs::path& folder) {
    finishThumbnails();
    editThumbnail(-1);
    for (ThumbnailView& view : thumbnailViews_) forget(view.texture);
    for (bgfx::TextureHandle& texture : momentTextures_) forget(texture);
    thumbnailViews_.clear();
    momentTextures_.clear();
    momentPictures_.clear();
    album_ = {};
    if (folder.empty()) return;
    std::string error;
    ThumbnailAlbum album = loadThumbnailAlbum(folder, error);
    if (!error.empty()) {
        status(error, true);
        return;
    }
    album_ = std::move(album);
    thumbnailViews_.resize(album_.pictures.size());
    momentPictures_.resize(album_.moments.size());
    momentTextures_.assign(album_.moments.size(), bgfx::TextureHandle(BGFX_INVALID_HANDLE));
}

void Editor::writeThumbnail(std::size_t picture) {
    if (std::find(thumbnailsToWrite_.begin(), thumbnailsToWrite_.end(), picture) == thumbnailsToWrite_.end()) thumbnailsToWrite_.push_back(picture);
}

void Editor::commitThumbnail() {
    if (!thumbnailChanged_ || editedThumbnail_ < 0) return;
    thumbnailChanged_ = false;
    if (const std::string error = saveThumbnailAlbum(album_); !error.empty()) status(error, true);
    writeThumbnail(static_cast<std::size_t>(editedThumbnail_));
}

void Editor::editThumbnail(int picture) {
    commitThumbnail();
    forget(editedTexture_);
    editedThumbnail_ = picture;
    thumbnailDrag_ = kNothing;
    thumbnailHandles_ = {};
    thumbnailRedraw_ = picture >= 0;
}

void Editor::finishThumbnails() {
    commitThumbnail();
    while (thumbnailWriter_.valid() || !thumbnailsToWrite_.empty()) {
        if (thumbnailWriter_.valid()) thumbnailWriter_.wait();
        thumbnailWork();
    }
}

void Editor::thumbnailWork() {
    // Written one after the other, away from the window.
    if (thumbnailWriter_.valid() && thumbnailWriter_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        const std::string error = thumbnailWriter_.get();
        if (!error.empty()) status("The thumbnail was not saved: " + error, true);
        else if (thumbnailWriting_ < thumbnailViews_.size()) thumbnailViews_[thumbnailWriting_].stale = true;
    }
    if (!thumbnailWriter_.valid() && !thumbnailsToWrite_.empty()) {
        thumbnailWriting_ = thumbnailsToWrite_.front();
        thumbnailsToWrite_.erase(thumbnailsToWrite_.begin());
        if (thumbnailWriting_ < album_.pictures.size() && brand()) {
            thumbnailWriter_ = std::async(std::launch::async, [album = album_, picture = album_.pictures[thumbnailWriting_], look = *brand()] { return redrawThumbnail(album, picture, look); });
        }
    }
    if (!showThumbnails_ && thumbnailChanged_) commitThumbnail();
}

// --- the window ------------------------------------------------------------------------

void Editor::thumbnailWindow() {
    const float em = ImGui::GetFontSize();
    const fs::path folder = exportFolder_.empty() ? defaultExportFolder() : exportFolder_;

    // The newest finished set is shown when it is done, made here or with an
    // export; before that, the newest there is of this project.
    const ExportJob* running = nullptr;
    const ExportJob* finished = nullptr;
    const ExportJob* last = nullptr;
    for (const ExportJob& job : exports_.jobs()) {
        if (!job.thumbnails) continue;
        last = &job;
        if (job.state == ExportJob::State::Done) finished = &job;
        if (!running && (job.state == ExportJob::State::Waiting || job.state == ExportJob::State::Running)) running = &job;
    }
    const std::string stem = pathToUtf8(folder) + "/" + thumbnailFolderStem(session_.project(), brand() ? exportPrefix(*brand()) : std::string("video"));
    const bool fresh = finished && finished->output != thumbnailMade_ && editedThumbnail_ < 0;  // (never away from a picture being changed)
    if (stem != thumbnailStem_ || fresh) {
        thumbnailStem_ = stem;
        thumbnailSets_ = thumbnailFolders(folder, stem.substr(pathToUtf8(folder).size() + 1));
        if (fresh) {
            thumbnailMade_ = finished->output;
            openThumbnails(finished->output);
        } else {
            openThumbnails(thumbnailSets_.empty() ? fs::path() : thumbnailSets_.back());
        }
    }

    const ImVec2 screen = ImGui::GetMainViewport()->WorkSize;
    ImGui::SetNextWindowSize(ImVec2(std::min(em * 84, screen.x * 0.9f), std::min(em * 58, screen.y * 0.92f)), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetWorkCenter(), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    if (!ImGui::Begin("Thumbnails", &showThumbnails_)) {
        ImGui::End();
        return;
    }
    if (editedThumbnail_ >= 0 && editedThumbnail_ < static_cast<int>(album_.pictures.size())) {
        thumbnailEditor(em);
        ImGui::End();
        return;
    }

    const bool empty = session_.cut().clips.empty();
    if (empty) ImGui::TextWrapped("Make the video first: thumbnails come from its best moments.");
    ImGui::BeginDisabled(empty);

    // Typed words go on the pictures shown as well, except those with words of their own.
    const auto spread = [&](bool bait, const std::string& typed) {
        const std::vector<std::string> automatic = brand() ? automaticThumbnailWords(*brand()) : std::vector<std::string>{};
        bool any = false;
        for (std::size_t i = 0; i < album_.pictures.size(); ++i) {
            ThumbnailPicture& picture = album_.pictures[i];
            if (picture.ownWords || (bait ? !isBait(picture) : picture.design != "big-hit")) continue;
            std::string words = typed;
            if (words.empty()) words = bait ? graphics::clickbaitWords(album_.set * 2 + (picture.design == "clickbait-zoom" ? 1 : 0)) : automatic.empty() ? "" : automatic.front();
            if (words == picture.words) continue;
            picture.words = words;
            writeThumbnail(i);
            any = true;
        }
        if (any) {
            if (const std::string error = saveThumbnailAlbum(album_); !error.empty()) status(error, true);
        }
    };
    // Three or four words are what people can read at the size of a stamp.
    std::string words = session_.project().thumbnailWords;
    const std::vector<std::string> automatic = brand() ? automaticThumbnailWords(*brand()) : std::vector<std::string>{};
    ImGui::SetNextItemWidth(em * 24);
    if (ImGui::InputTextWithHint("Words", automatic.empty() ? "none" : automatic.front().c_str(), &words)) session_.setThumbnailWords(words, true);
    if (ImGui::IsItemDeactivatedAfterEdit()) spread(false, words);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Large on the \"Big hit\" picture. Four words or fewer read best.\nLeft empty, they come from your callouts.");
    if (std::count(words.begin(), words.end(), ' ') > 4) {
        ImGui::SameLine();
        ImGui::TextColored(kHint, "long: hard to read when small");
    }
    std::string bait = session_.project().clickbaitWords;
    ImGui::SetNextItemWidth(em * 24);
    if (ImGui::InputTextWithHint("Clickbait words", graphics::clickbaitWords(album_.set * 2).c_str(), &bait)) session_.setClickbaitWords(bait, true);
    if (ImGui::IsItemDeactivatedAfterEdit()) spread(true, bait);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("On the two clickbait ones. Left empty, every set gets other lines.");

    const auto make = [&](int set, long long frame) {
        if (const std::string error = exports_.addThumbnails(session_.project(), session_.cut().id, folder, set, frame); !error.empty()) status(error, true);
    };
    ImGui::BeginDisabled(running != nullptr);
    if (ImGui::Button("Make thumbnails")) make(0, -1);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("From the best moments of this video.");
    ImGui::SameLine();
    // After the newest set, not the one looked at: that one's successor is there already.
    if (ImGui::Button("Other moments")) {
        int newest = -1;
        for (const fs::path& each : thumbnailSets_) {
            std::string error;
            newest = std::max(newest, loadThumbnailAlbum(each, error).set);
        }
        make(newest + 1, -1);
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("A new set from other frames of the video.\nThe ones before stay: go back to them with the arrows.");
    ImGui::SameLine();
    if (ImGui::Button("From the frame in the preview")) {
        if (frame_ < session_.cut().bodyFrames()) make(album_.set, frame_);
        else status("Move the playhead to a shot first: this is the end card.", true);
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Pause the video on the moment you want, then press this.");
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    if (!album_.pictures.empty()) {
        ImGui::SameLine();
        if (ImGui::Button("Open the folder") && !SDL_OpenURL(fileUrl(album_.folder).c_str())) status("They are in " + pathToUtf8(album_.folder), false);
    }
    if (thumbnailSets_.size() > 1) {
        const auto at = std::find(thumbnailSets_.begin(), thumbnailSets_.end(), album_.folder);
        const auto index = at == thumbnailSets_.end() ? thumbnailSets_.size() - 1 : static_cast<std::size_t>(at - thumbnailSets_.begin());
        ImGui::SameLine(0, em * 1.5f);
        std::size_t go = index;
        ImGui::BeginDisabled(index == 0);
        if (ImGui::ArrowButton("##earlier", ImGuiDir_Left)) go = index - 1;
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::Text("Set %d of %d", static_cast<int>(index) + 1, static_cast<int>(thumbnailSets_.size()));
        ImGui::SameLine();
        ImGui::BeginDisabled(index + 1 >= thumbnailSets_.size());
        if (ImGui::ArrowButton("##later", ImGuiDir_Right)) go = index + 1;
        ImGui::EndDisabled();
        if (go != index) openThumbnails(fs::path(thumbnailSets_[go]));
    }
    if (running) {
        ImGui::ProgressBar(static_cast<float>(running->progress), ImVec2(-FLT_MIN, 0), running->state == ExportJob::State::Waiting ? "waiting for the exports before it" : "looking for the best moments...");
    } else if (last && last->state == ExportJob::State::Failed) {
        ImGui::PushStyleColor(ImGuiCol_Text, kBad);
        ImGui::TextWrapped("%s", last->message.c_str());
        ImGui::PopStyleColor();
    }

    if (album_.pictures.empty()) {
        if (!empty && !running) {
            ImGui::Spacing();
            ImGui::TextWrapped("Makes seven different ideas, each in the right size for YouTube, TikTok, Reels and Shorts, Instagram, and square: "
                               "the hardest hit with large words, a close-up without words, two moments side by side, the whole fight with the title, two clickbait ones, and the box art.");
        }
    } else {
        thumbnailGrid(em);
    }
    ImGui::End();
}

void Editor::thumbnailGrid(float em) {
    const std::vector<ThumbnailPlace>& places = thumbnailPlaces();
    if (ImGui::BeginTabBar("places")) {
        for (std::size_t i = 0; i < places.size(); ++i) {
            if (ImGui::BeginTabItem(places[i].label)) {
                thumbnailPlace_ = static_cast<int>(i);
                ImGui::EndTabItem();
            }
        }
        ImGui::EndTabBar();
    }
    const ThumbnailPlace& place = places[static_cast<std::size_t>(thumbnailPlace_)];
    ImGui::TextColored(kHint, "Click a picture to change it.");
    ImGui::SameLine();
    if (std::string(place.id) == "youtube") {
        ImGui::TextDisabled("YouTube Studio can test up to three against each other (Test & compare).");
    } else {
        ImGui::TextDisabled("%d x %d", place.width, place.height);
    }
    ImGui::BeginChild("pictures");
    const float shape = static_cast<float>(place.width) / static_cast<float>(place.height);
    const int columns = shape > 1.2f ? 2 : shape < 0.7f ? 5 : 3;
    const float width = std::floor((ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * static_cast<float>(columns - 1)) / static_cast<float>(columns));
    bool loaded = false;  // one a frame, so that the window never stops
    int column = 0, open = -1;
    for (std::size_t i = 0; i < album_.pictures.size(); ++i) {
        const ThumbnailPicture& picture = album_.pictures[i];
        ThumbnailView& view = thumbnailViews_[i];
        if (picture.place != place.id) continue;
        if (view.stale && !loaded) {
            loaded = true;
            view.stale = false;
            std::string error;
            const media::Image image = media::loadImage(picture.file, error);
            view.failed = image.empty();
            if (!view.failed) {
                forget(view.texture);
                view.texture = textureOf(shrunk(image, 1280));
            }
        }
        if (column++ % columns != 0) ImGui::SameLine();
        ImGui::BeginGroup();
        ImGui::PushID(static_cast<int>(i));
        const ImVec2 size(width, width / shape), corner = ImGui::GetCursorScreenPos();
        const bool box = picture.design == "box-art";
        if (ImGui::InvisibleButton("picture", size)) {
            if (!box) open = static_cast<int>(i);
            else if (!SDL_OpenURL(fileUrl(picture.file).c_str())) status("It is " + pathToUtf8(picture.file), false);
        }
        const bool hovered = ImGui::IsItemHovered();
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImVec2 end(corner.x + size.x, corner.y + size.y);
        if (bgfx::isValid(view.texture)) draw->AddImage(imgui_bgfx::textureId(view.texture), corner, end);
        if (hovered) {
            draw->AddRect(corner, end, IM_COL32(255, 255, 255, 230), 0.0f, 0, std::max(2.0f, em * 0.15f));
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            ImGui::SetTooltip("%s", box ? "Click to open the file.\nIts pictures and words are the brand's." : "Click to move the words, the picture and the circles,\nor to use another moment.");
        }
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
        const std::string name = pathToUtf8(picture.file.filename());
        const std::size_t letter = picture.place.size() + 1;
        ImGui::Text("%c  %s%s%s", letter < name.size() ? name[letter] : ' ', captionOf(picture).c_str(), picture.edit != ThumbnailEdit{} || picture.ownWords ? " (changed)" : "",
                    view.failed ? " (could not be read)" : "");
        ImGui::PopTextWrapPos();
        ImGui::PopID();
        ImGui::EndGroup();
    }
    ImGui::EndChild();
    if (open >= 0) editThumbnail(open);
}

void Editor::thumbnailEditor(float em) {
    ThumbnailPicture& picture = album_.pictures[static_cast<std::size_t>(editedThumbnail_)];
    const ThumbnailPlace& place = placeOf(picture);
    ThumbnailEdit& edit = picture.edit;
    const bool two = picture.design == "two-moments";
    const auto changed = [&] {
        thumbnailChanged_ = thumbnailRedraw_ = true;
        thumbnailChangedAt_ = SDL_GetTicks();
    };

    if (ImGui::Button("< All thumbnails")) {
        editThumbnail(-1);
        return;
    }
    ImGui::SameLine();
    ImGui::Text("%s, %s", captionOf(picture).c_str(), place.label);
    ImGui::SameLine();
    const bool writing = thumbnailChanged_ || thumbnailWriter_.valid() || !thumbnailsToWrite_.empty();
    ImGui::TextDisabled(writing ? "saving..." : "saved");

    // The moments' own pictures, smaller, read one a frame: those on this picture first.
    const auto unread = [&](std::size_t moment) { return moment < momentTextures_.size() && !bgfx::isValid(momentTextures_[moment]); };
    std::size_t next = static_cast<std::size_t>(picture.moment[0]);
    if (!unread(next) && two) next = static_cast<std::size_t>(picture.moment[1]);
    for (std::size_t i = 0; i < momentTextures_.size() && !unread(next); ++i) next = i;
    if (unread(next)) {
        std::string error;
        const media::Image image = media::loadImage(album_.moments[next].file, error);
        if (!image.empty()) momentPictures_[next] = shrunk(image, 1280);
        momentTextures_[next] = textureOf(image.empty() ? media::Image(2, 2) : shrunk(image, 320));  // (one that cannot be read is not tried again)
    }

    // --- on the right: what can be set -------------------------------------------------
    const float side = em * 19, gap = ImGui::GetStyle().ItemSpacing.x;
    const ImVec2 room = ImGui::GetContentRegionAvail();
    const float strip = em * 9.0f;
    ImGui::BeginChild("canvas", ImVec2(room.x - side - gap, room.y - strip));
    {
        const ImVec2 space = ImGui::GetContentRegionAvail();
        const float shape = static_cast<float>(place.width) / static_cast<float>(place.height);
        const ImVec2 size(std::min(space.x, space.y * shape), std::min(space.y, space.x / shape));
        const ImVec2 at = ImGui::GetCursorScreenPos(), corner(at.x + (space.x - size.x) * 0.5f, at.y + (space.y - size.y) * 0.5f);
        ImGui::SetCursorScreenPos(corner);
        ImGui::InvisibleButton("thumbnail", ImVec2(std::max(size.x, 1.0f), std::max(size.y, 1.0f)));
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
        const ImGuiIO& io = ImGui::GetIO();
        const float mx = (io.MousePos.x - corner.x) / std::max(size.x, 1.0f), my = (io.MousePos.y - corner.y) / std::max(size.y, 1.0f);

        // What the mouse is over: small things first, the picture itself last.
        const auto round = [&](const ThumbnailHandles::Part& part) {
            return part.shown && std::hypot((mx - part.x) / std::max(part.halfWidth, 1e-4f), (my - part.y) / std::max(part.halfHeight, 1e-4f)) <= 1.15f;
        };
        const auto boxed = [&](const ThumbnailHandles::Part& part) { return part.shown && std::fabs(mx - part.x) <= part.halfWidth && std::fabs(my - part.y) <= part.halfHeight; };
        const ThumbnailHandles& parts = thumbnailHandles_;
        int over = kNothing;
        if (ImGui::IsItemHovered() || ImGui::IsItemActive()) {
            over = round(parts.arrow)   ? kArrow
                   : round(parts.spot)  ? kSpot
                   : boxed(parts.words) ? kWords
                   : round(parts.circle) ? kCircle
                   : two && (place.height > place.width ? my > 0.5f : mx > 0.5f) ? kPicture2
                                                                                 : kPicture;
        }
        if (ImGui::IsItemActivated()) thumbnailDrag_ = over;
        if (!ImGui::IsItemActive()) thumbnailDrag_ = kNothing;
        const int held = thumbnailDrag_ != kNothing ? thumbnailDrag_ : over;
        ThumbnailEdit::Shift* const shifts[] = {&edit.picture[0], &edit.picture[1], &edit.words, &edit.circle, &edit.spot, &edit.arrow};
        if (thumbnailDrag_ != kNothing && (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f)) {
            ThumbnailEdit::Shift& shift = *shifts[thumbnailDrag_];
            // Two frames one above the other are each a little over half as high.
            const float down = thumbnailDrag_ <= kPicture2 && two && place.height > place.width ? 1.0f / 0.58f : 1.0f;
            const float most = thumbnailDrag_ <= kPicture2 ? 4.0f : 1.0f;
            shift.x = std::clamp(shift.x + io.MouseDelta.x / size.x, -most, most);
            shift.y = std::clamp(shift.y + io.MouseDelta.y / size.y * down, -most, most);
            changed();
        }
        if (over != kNothing && over != kArrow && io.MouseWheel != 0.0f) {
            const float step = std::pow(1.06f, io.MouseWheel);
            if (over == kWords) edit.wordsSize = std::clamp(edit.wordsSize * step, 0.3f, 2.5f);
            else if (over == kCircle) edit.circleSize = std::clamp(edit.circleSize * step, 0.3f, 2.5f);
            else if (over == kSpot) edit.spotSize = std::clamp(edit.spotSize * step, 0.3f, 2.5f);
            else edit.zoom[over] = std::clamp(edit.zoom[over] * step, 0.5f, 4.0f);
            changed();
        }

        if (thumbnailRedraw_ && brand()) {
            std::vector<graphics::ThumbnailShot> shots;
            bool ready = true;
            for (int i = 0; i < (two ? 2 : 1); ++i) {
                const auto moment = static_cast<std::size_t>(picture.moment[i]);
                if (moment >= momentPictures_.size() || momentPictures_[moment].empty()) {
                    ready = false;
                    break;
                }
                shots.push_back({momentPictures_[moment], album_.moments[moment].x, album_.moments[moment].y});
            }
            if (ready) {
                thumbnailRedraw_ = false;
                const int longer = std::max(place.width, place.height);
                std::string error;
                const media::Image drawn = drawThumbnail(picture, shots, *brand(), place.width * kDrawnSize / longer, place.height * kDrawnSize / longer, error, &thumbnailHandles_);
                if (drawn.empty()) {
                    status(error, true);
                } else {
                    forget(editedTexture_);
                    editedTexture_ = textureOf(drawn);
                }
            } else if (std::none_of(momentTextures_.begin(), momentTextures_.end(), [](bgfx::TextureHandle t) { return !bgfx::isValid(t); })) {
                thumbnailRedraw_ = false;
                status("The frame of this thumbnail could not be read. Choose another below.", true);
            }
        }
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImVec2 end(corner.x + size.x, corner.y + size.y);
        if (bgfx::isValid(editedTexture_)) draw->AddImage(imgui_bgfx::textureId(editedTexture_), corner, end);
        // An outline around what a drag would move.
        const float line = std::max(1.5f, em * 0.1f);
        const auto outline = [&](const ThumbnailHandles::Part& part, bool circle) {
            const ImVec2 middle(corner.x + part.x * size.x, corner.y + part.y * size.y), half(part.halfWidth * size.x + em * 0.4f, part.halfHeight * size.y + em * 0.4f);
            for (const auto& [color, more] : {std::pair{IM_COL32(0, 0, 0, 200), line * 2.0f}, std::pair{IM_COL32(120, 220, 255, 255), 0.0f}}) {
                if (circle) draw->AddCircle(middle, half.x, color, 0, line + more);
                else draw->AddRect(ImVec2(middle.x - half.x, middle.y - half.y), ImVec2(middle.x + half.x, middle.y + half.y), color, em * 0.3f, 0, line + more);
            }
        };
        if (held == kWords) outline(parts.words, false);
        if (held == kCircle) outline(parts.circle, true);
        if (held == kSpot) outline(parts.spot, true);
        if (held == kArrow) outline(parts.arrow, true);
        if (held != kNothing) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
    }
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("settings", ImVec2(side, room.y - strip));
    ImGui::TextWrapped("Drag anything on the picture. Scroll over it to change its size.");
    ImGui::Spacing();
    const ThumbnailHandles& parts = thumbnailHandles_;
    ImGui::PushItemWidth(em * 11);
    if (picture.design != "close-up") {
        ImGui::TextUnformatted("Words on this one");
        if (ImGui::InputTextMultiline("##words", &picture.words, ImVec2(-FLT_MIN, em * 4.0f))) {
            picture.ownWords = true;
            changed();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("A new line here is a new line on the picture.");
        if (ImGui::SliderFloat("Words size", &edit.wordsSize, 0.3f, 2.5f, "%.2f x", ImGuiSliderFlags_AlwaysClamp)) changed();
    }
    if (isBait(picture)) {
        if (picture.design == "clickbait-circle" && ImGui::Checkbox("Circle", &edit.showCircle)) changed();
        if (picture.design == "clickbait-circle") ImGui::SameLine();
        if (ImGui::Checkbox("Arrow", &edit.showArrow)) changed();
        if (parts.circle.shown && ImGui::SliderFloat(parts.spot.shown ? "Large circle" : "Circle size", &edit.circleSize, 0.3f, 2.5f, "%.2f x", ImGuiSliderFlags_AlwaysClamp)) changed();
        if (parts.spot.shown && ImGui::SliderFloat("Small circle", &edit.spotSize, 0.3f, 2.5f, "%.2f x", ImGuiSliderFlags_AlwaysClamp)) changed();
    }
    if (ImGui::SliderFloat(two ? "Zoom, first" : "Zoom", &edit.zoom[0], 0.5f, 4.0f, "%.2f x", ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_Logarithmic)) changed();
    if (two && ImGui::SliderFloat("Zoom, second", &edit.zoom[1], 0.5f, 4.0f, "%.2f x", ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_Logarithmic)) changed();
    if (ImGui::SliderFloat("Brightness", &edit.brightness, -1.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp)) changed();
    if (ImGui::SliderFloat("Color", &edit.color, 0.0f, 2.0f, "%.2f x", ImGuiSliderFlags_AlwaysClamp)) changed();
    ImGui::PopItemWidth();
    ImGui::Spacing();
    ImGui::BeginDisabled(edit == ThumbnailEdit{});
    if (ImGui::Button("Back to automatic")) {
        edit = {};
        changed();
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Everything where it was. The words and the moment stay.");
    ImGui::EndDisabled();
    if (ImGui::Button("Open the file")) {
        finishThumbnails();
        if (!SDL_OpenURL(fileUrl(picture.file).c_str())) status("It is " + pathToUtf8(picture.file), false);
    }
    ImGui::EndChild();

    // --- below: the moments ----------------------------------------------------------------
    ImGui::TextUnformatted(two ? "Other moments: click for the first, right-click for the second" : "Other moments: click one to use it");
    ImGui::BeginChild("moments", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
    const float height = std::max(em * 2.0f, ImGui::GetContentRegionAvail().y - ImGui::GetStyle().ScrollbarSize);
    for (std::size_t i = 0; i < momentTextures_.size(); ++i) {
        if (i > 0) ImGui::SameLine();
        ImGui::PushID(static_cast<int>(i));
        const ImVec2 corner = ImGui::GetCursorScreenPos(), size(height * 16.0f / 9.0f, height), end(corner.x + size.x, corner.y + size.y);
        ImGui::InvisibleButton("moment", size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
        const bool first = ImGui::IsItemClicked(ImGuiMouseButton_Left), second = two && ImGui::IsItemClicked(ImGuiMouseButton_Right);
        if ((first || second) && !momentPictures_[i].empty()) {
            const int which = second ? 1 : 0;
            picture.moment[which] = static_cast<int>(i);
            // Another frame has its fighters elsewhere: start from the automatic place.
            edit.picture[which] = {};
            edit.zoom[which] = 1.0f;
            edit.spot = {};
            if (picture.design == "clickbait-circle") edit.circle = {};
            changed();
        }
        ImDrawList* draw = ImGui::GetWindowDrawList();
        if (bgfx::isValid(momentTextures_[i])) draw->AddImage(imgui_bgfx::textureId(momentTextures_[i]), corner, end);
        const bool used = picture.moment[0] == static_cast<int>(i) || (two && picture.moment[1] == static_cast<int>(i));
        if (used || ImGui::IsItemHovered()) draw->AddRect(corner, end, used ? IM_COL32(120, 220, 255, 255) : IM_COL32(255, 255, 255, 200), 0.0f, 0, std::max(2.0f, em * 0.15f));
        ImGui::PopID();
    }
    ImGui::EndChild();

    // Kept once the hand rests.
    if (thumbnailChanged_ && !ImGui::IsMouseDown(ImGuiMouseButton_Left) && SDL_GetTicks() - thumbnailChangedAt_ > 500) commitThumbnail();
}

}  // namespace tbr
