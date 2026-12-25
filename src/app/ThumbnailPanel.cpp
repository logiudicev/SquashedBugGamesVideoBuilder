// The thumbnails window: makes a set from the video's best moments, shows
// every picture of it, and takes other words, other moments or a frame of
// the user's choosing.

#include "app/Editor.hpp"

#include "core/PathText.hpp"
#include "media/ImageFile.hpp"
#include "render/ThumbnailMaker.hpp"
#include "ui/ImGuiBgfx.hpp"

#include <SDL3/SDL_misc.h>
#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cmath>
#include <string>

namespace tbr {
namespace {

namespace fs = std::filesystem;

/// A texture of the picture at most `most` pixels a side: a set at full size would take 600 MB.
bgfx::TextureHandle smallTexture(const media::Image& image, int most) {
    const int step = std::max(1, (std::max(image.width, image.height) + most - 1) / most);
    const int width = image.width / step, height = image.height / step;
    const bgfx::Memory* memory = bgfx::alloc(static_cast<std::uint32_t>(width * height * 4));
    std::uint8_t* out = memory->data;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            for (int c = 0; c < 4; ++c) {
                int sum = 0;
                for (int j = 0; j < step; ++j) {
                    for (int i = 0; i < step; ++i) sum += image.at(x * step + i, y * step + j)[c];
                }
                *out++ = static_cast<std::uint8_t>(sum / (step * step));
            }
        }
    }
    return bgfx::createTexture2D(static_cast<std::uint16_t>(width), static_cast<std::uint16_t>(height), false, 1, bgfx::TextureFormat::RGBA8,
                                 BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP, memory);
}

/// What to say under "youtube-A-big-hit.jpg".
std::string captionFor(const std::string& file) {
    for (const graphics::ThumbnailDesign design : graphics::kThumbnailDesigns) {
        if (file.find(graphics::thumbnailDesignId(design)) != std::string::npos) return graphics::thumbnailDesignLabel(design);
    }
    return "Box art";
}

}  // namespace

void Editor::openThumbnails(const fs::path& folder) {
    for (ThumbnailView& view : thumbnailViews_) {
        if (bgfx::isValid(view.texture)) bgfx::destroy(view.texture);
    }
    thumbnailViews_.clear();
    thumbnailFolder_ = folder;
    if (folder.empty()) return;
    std::error_code ec;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->path().extension() != ".jpg") continue;
        ThumbnailView view;
        view.file = it->path();
        thumbnailViews_.push_back(std::move(view));
    }
    std::sort(thumbnailViews_.begin(), thumbnailViews_.end(), [](const ThumbnailView& a, const ThumbnailView& b) { return a.file < b.file; });
}

void Editor::thumbnailWindow() {
    // The newest finished set is the one to show, made here or with an export.
    const ExportJob* running = nullptr;
    const ExportJob* finished = nullptr;
    const ExportJob* last = nullptr;
    for (const ExportJob& job : exports_.jobs()) {
        if (!job.thumbnails) continue;
        last = &job;
        if (job.state == ExportJob::State::Done) finished = &job;
        if (!running && (job.state == ExportJob::State::Waiting || job.state == ExportJob::State::Running)) running = &job;
    }
    if (finished && finished->output != thumbnailFolder_) openThumbnails(finished->output);

    const float em = ImGui::GetFontSize();
    const ImVec2 screen = ImGui::GetMainViewport()->WorkSize;
    ImGui::SetNextWindowSize(ImVec2(std::min(em * 62, screen.x * 0.9f), std::min(em * 46, screen.y * 0.9f)), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetWorkCenter(), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    if (!ImGui::Begin("Thumbnails", &showThumbnails_)) {
        ImGui::End();
        return;
    }
    const bool empty = session_.cut().clips.empty();
    if (empty) ImGui::TextWrapped("Make the video first: thumbnails come from its best moments.");
    ImGui::BeginDisabled(empty);

    // Three or four words are what people can read at the size of a stamp.
    std::string words = session_.project().thumbnailWords;
    const std::vector<std::string> automatic = brand() ? automaticThumbnailWords(*brand()) : std::vector<std::string>{};
    ImGui::SetNextItemWidth(em * 24);
    if (ImGui::InputTextWithHint("Words", automatic.empty() ? "none" : automatic.front().c_str(), &words)) session_.setThumbnailWords(words, true);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Large on the \"Big hit\" picture. Four words or fewer read best.\nLeft empty, they come from your callouts.");
    if (std::count(words.begin(), words.end(), ' ') > 4) {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.35f, 1.0f), "long: hard to read when small");
    }

    std::string bait = session_.project().clickbaitWords;
    ImGui::SetNextItemWidth(em * 24);
    if (ImGui::InputTextWithHint("Clickbait words", graphics::clickbaitWords(thumbnailSet_ * 2).c_str(), &bait)) session_.setClickbaitWords(bait, true);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("On the two clickbait ones. Left empty, every set gets other lines.");

    const fs::path folder = exportFolder_.empty() ? defaultExportFolder() : exportFolder_;
    const auto make = [&](int set, long long frame) {
        thumbnailSet_ = set;
        if (const std::string error = exports_.addThumbnails(session_.project(), session_.cut().id, folder, set, frame); !error.empty()) status(error, true);
    };
    ImGui::BeginDisabled(running != nullptr);
    if (ImGui::Button("Make thumbnails")) make(0, -1);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("From the best moments of this video.");
    ImGui::SameLine();
    if (ImGui::Button("Other moments")) make(thumbnailSet_ + 1, -1);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("A new set from the next best moments. The one before stays in its folder.");
    ImGui::SameLine();
    if (ImGui::Button("From the frame in the preview")) {
        if (frame_ < session_.cut().bodyFrames()) make(thumbnailSet_, frame_);
        else status("Move the playhead to a shot first: this is the end card.", true);
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Pause the video on the moment you want, then press this.");
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    if (!thumbnailFolder_.empty()) {
        ImGui::SameLine();
        if (ImGui::Button("Open the folder") && !SDL_OpenURL(fileUrl(thumbnailFolder_).c_str())) status("They are in " + pathToUtf8(thumbnailFolder_), false);
    }
    if (running) {
        ImGui::ProgressBar(static_cast<float>(running->progress), ImVec2(-FLT_MIN, 0), running->state == ExportJob::State::Waiting ? "waiting for the exports before it" : "looking for the best moments...");
    } else if (last && last->state == ExportJob::State::Failed) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.45f, 0.4f, 1.0f));
        ImGui::TextWrapped("%s", last->message.c_str());
        ImGui::PopStyleColor();
    }

    if (thumbnailViews_.empty()) {
        if (!empty && !running) {
            ImGui::Spacing();
            ImGui::TextWrapped("Makes seven different ideas, each in the right size for YouTube, TikTok, Reels and Shorts, Instagram, and square: "
                               "the hardest hit with large words, a close-up without words, two moments side by side, the whole fight with the title, two clickbait ones, and the box art.");
        }
        ImGui::End();
        return;
    }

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
    if (std::string(place.id) == "youtube") {
        ImGui::TextDisabled("YouTube Studio can test up to three against each other (Test & compare): try A, B and C.");
    } else {
        ImGui::TextDisabled("%d x %d", place.width, place.height);
    }
    ImGui::BeginChild("pictures");
    const float shape = static_cast<float>(place.width) / static_cast<float>(place.height);
    const int columns = shape > 1.2f ? 2 : shape < 0.7f ? 5 : 3;
    const float width = std::floor((ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * static_cast<float>(columns - 1)) / static_cast<float>(columns));
    bool loaded = false;  // one a frame, so that the window never stops
    int column = 0;
    for (ThumbnailView& view : thumbnailViews_) {
        const std::string name = pathToUtf8(view.file.filename());
        if (name.rfind(std::string(place.id) + "-", 0) != 0) continue;
        if (!bgfx::isValid(view.texture) && !view.failed && !loaded) {
            loaded = true;
            std::string error;
            const media::Image picture = media::loadImage(view.file, error);
            if (picture.empty()) view.failed = true;
            else view.texture = smallTexture(picture, 1280);
        }
        if (column++ % columns != 0) ImGui::SameLine();
        ImGui::BeginGroup();
        ImGui::PushID(name.c_str());
        const ImVec2 size(width, width / shape);
        if (bgfx::isValid(view.texture)) {
            ImGui::Image(imgui_bgfx::textureId(view.texture), size);
        } else {
            ImGui::Dummy(size);
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s\nClick to open it.", name.c_str());
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !SDL_OpenURL(fileUrl(view.file).c_str())) status("It is " + pathToUtf8(view.file), false);
        }
        const std::size_t letter = std::string(place.id).size() + 1;
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
        ImGui::Text("%c  %s%s", name[letter], captionFor(name).c_str(), view.failed ? " (could not be read)" : "");
        ImGui::PopTextWrapPos();
        ImGui::PopID();
        ImGui::EndGroup();
    }
    ImGui::EndChild();
    ImGui::End();
}

}  // namespace tbr
