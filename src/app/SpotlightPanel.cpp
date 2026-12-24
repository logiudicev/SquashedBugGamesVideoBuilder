// The character spotlight in the editor: the character, the moves and their
// clips, and the window where clips are marked in a capture with I and O.

#include "app/Editor.hpp"
#include "app/PrefilledText.hpp"

#include "core/PathText.hpp"
#include "core/SpotlightText.hpp"
#include "core/VideoDescription.hpp"
#include "media/AudioReader.hpp"

#include "ui/ImGuiBgfx.hpp"

#include <SDL3/SDL_timer.h>
#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cmath>
#include <format>

namespace tbr {
namespace {

namespace fs = std::filesystem;

constexpr ImVec4 kHintColor{1.0f, 0.78f, 0.35f, 1.0f};

/// "1:02.5": minutes, seconds and tenths.
std::string clock(Time t) {
    const double seconds = std::max(0.0, t.seconds());
    const auto tenths = static_cast<long long>(std::llround(seconds * 10.0));
    return std::format("{}:{:02}.{}", tenths / 600, tenths / 10 % 60, tenths % 10);
}

const char* const kCutSpeeds[] = {"Every 2 bars (0.5x)", "Every bar (1x)", "Every 2 beats (2x)", "Every beat (4x)"};
constexpr double kCutSpeedValues[] = {0.5, 1.0, 2.0, 4.0};

int cutSpeedIndex(double speed) {
    for (int i = 0; i < 4; ++i) {
        if (kCutSpeedValues[i] == speed) return i;
    }
    return 1;
}

}  // namespace

bool Editor::spotlightReady() const {
    const Project& project = session_.project();
    if (project.mode == ProjectMode::DevLog) return !project.sources.empty();
    if (project.mode != ProjectMode::Spotlight) return true;
    return std::any_of(project.spotlight.moves.begin(), project.spotlight.moves.end(), [](const Move& m) { return !m.instances.empty(); });
}

void Editor::modePicker() {
    const ProjectMode mode = session_.project().mode;
    int choice = mode == ProjectMode::Spotlight ? 1 : mode == ProjectMode::DevLog ? 2 : 0;
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::Combo("##mode", &choice,
                     "Trailer: the best of all the footage\0Character spotlight: one character's moves\0Dev log: your narrated recording, edited\0")) {
        const ProjectMode wanted = choice == 1 ? ProjectMode::Spotlight : choice == 2 ? ProjectMode::DevLog : ProjectMode::Trailer;
        if (session_.setMode(wanted)) {
            autoNotes_.clear();  // they were about the other kind of video
            // The other kind of video, from the same footage, made straight away when it can be.
            if (!session_.project().sources.empty() && cutIsAutomatic()) autoEditWanted_ = true;
        }
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("A trailer picks the most exciting moments from all your footage.\n"
                          "A character spotlight shows one character's moves in order, from clips you mark.\n"
                          "A dev log keeps your voice and adds a hook, chapter cards, gameplay, zooms and music.");
    }
}

void Editor::changeSpotlight(const Spotlight& spotlight, bool coalesce) {
    if (!session_.setSpotlight(spotlight, coalesce)) {
        status("That change to the spotlight could not be made.", true);
        return;
    }
    spotlightRemake_ = true;
}

void Editor::spotlightSetup() {
    const Project& project = session_.project();
    Spotlight spot = project.spotlight;
    const float labelRoom = ImGui::GetFontSize() * 6.5f;
    ImGui::PushItemWidth(-labelRoom);

    ImGui::SeparatorText("The character");
    if (ImGui::InputTextWithHint("Name", "Shown large in the reveal", &spot.character)) changeSpotlight(spot, true);
    if (ImGui::InputTextWithHint("Subtitle", "A style or a role (optional)", &spot.subtitle)) changeSpotlight(spot, true);
    {
        std::error_code ec;
        const bool there = !spot.portrait.empty() && fs::is_regular_file(spot.portrait, ec);
        if (spot.portrait.empty()) {
            ImGui::TextDisabled("No portrait yet");
        } else {
            ImGui::TextColored(there ? ImGui::GetStyleColorVec4(ImGuiCol_Text) : ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "%s%s",
                               pathToUtf8(spot.portrait.filename()).c_str(), there ? "" : " (missing)");
        }
        if (ImGui::Button("Choose portrait...")) {
            pickFiles(PickKind::Picture, false, [this](const std::vector<fs::path>& files) {
                Spotlight changed = session_.project().spotlight;
                changed.portrait = files.front();
                changeSpotlight(changed, false);
            });
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Best: a PNG cut-out of the character with a transparent background.\nAny picture works.");
        if (!spot.portrait.empty()) {
            ImGui::SameLine();
            if (ImGui::Button("Remove##portrait")) {
                spot.portrait.clear();
                changeSpotlight(spot, false);
            }
        }
        float opacity = static_cast<float>(spot.portraitOpacity) * 100.0f;
        if (ImGui::SliderFloat("Portrait", &opacity, 20.0f, 100.0f, "%.0f %% solid")) {
            spot.portraitOpacity = std::clamp(static_cast<double>(opacity) / 100.0, 0.2, 1.0);
            changeSpotlight(spot, true);
        }
        int reveal = static_cast<int>(spot.reveal);
        if (ImGui::Combo("Reveal", &reveal, "Slash\0Portrait strip\0Freeze frame\0Torn\0")) {
            spot.reveal = static_cast<RevealStyle>(reveal);
            changeSpotlight(spot, false);
        }
    }

    ImGui::SeparatorText("Moves, in order");
    if (project.sources.empty()) {
        ImGui::TextWrapped("Drop the gameplay captures that show the character first.");
    }
    int moveToRemove = -1, moveUp = -1;
    for (std::size_t m = 0; m < spot.moves.size(); ++m) {
        Move& move = spot.moves[m];
        ImGui::PushID(move.id.c_str());
        const std::string title = (move.name.empty() ? "Move " + std::to_string(m + 1) : move.name) + "  (" +
                                  std::to_string(move.instances.size()) + (move.instances.size() == 1 ? " clip)" : " clips)");
        const bool open = ImGui::CollapsingHeader((title + "###move").c_str(), ImGuiTreeNodeFlags_DefaultOpen);
        if (open) {
            ImGui::Indent(ImGui::GetFontSize() * 0.5f);
            if (ImGui::InputTextWithHint("Name##move", "Rising Slash", &move.name)) changeSpotlight(spot, true);
            int speed = move.cutSpeed > 0 ? cutSpeedIndex(move.cutSpeed) + 1 : 0;
            if (ImGui::Combo("Cuts", &speed, "As the whole video\0Every 2 bars (0.5x)\0Every bar (1x)\0Every 2 beats (2x)\0Every beat (4x)\0")) {
                move.cutSpeed = speed == 0 ? 0.0 : kCutSpeedValues[speed - 1];
                changeSpotlight(spot, false);
            }
            int instanceToRemove = -1;
            for (std::size_t i = 0; i < move.instances.size(); ++i) {
                const MoveInstance& instance = move.instances[i];
                ImGui::PushID(static_cast<int>(i));
                const ProjectSource* source = project.findSource(instance.source);
                const std::string label = std::format("{}  {} - {}  ({:.1f} s)", source ? pathToUtf8(source->file.stem()) : instance.source,
                                                      clock(instance.in), clock(instance.out), instance.length().seconds());
                if (ImGui::SmallButton("x")) instanceToRemove = static_cast<int>(i);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Remove this clip from the move");
                ImGui::SameLine();
                if (ImGui::Selectable(label.c_str(), markerMove_ == move.id && markerSource_ == instance.source && markIn_ == instance.in)) {
                    openMarker(move.id, instance.source);
                    markIn_ = instance.in;
                    markOut_ = instance.out;
                    markerSeekTo_ = instance.in;
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Show this clip in the marking window");
                ImGui::PopID();
            }
            if (instanceToRemove >= 0) {
                move.instances.erase(move.instances.begin() + instanceToRemove);
                changeSpotlight(spot, false);
            }
            ImGui::BeginDisabled(project.sources.empty());
            if (ImGui::Button("Mark clips...")) openMarker(move.id, move.instances.empty() ? std::string{} : move.instances.back().source);
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                ImGui::SetTooltip("Play a capture, press I where the move starts and O where it ends, then Add.\nEvery clip of a move is shown in full.");
            }
            ImGui::SameLine();
            ImGui::BeginDisabled(m == 0);
            if (ImGui::Button("Up")) moveUp = static_cast<int>(m);
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button("Remove move")) moveToRemove = static_cast<int>(m);
            ImGui::Unindent(ImGui::GetFontSize() * 0.5f);
        }
        ImGui::PopID();
    }
    if (moveUp > 0) {
        std::swap(spot.moves[static_cast<std::size_t>(moveUp)], spot.moves[static_cast<std::size_t>(moveUp - 1)]);
        changeSpotlight(spot, false);
    }
    if (moveToRemove >= 0) {
        spot.moves.erase(spot.moves.begin() + moveToRemove);
        changeSpotlight(spot, false);
    }
    ImGui::BeginDisabled(spot.moves.size() >= kMaxMoves);
    if (ImGui::Button("Add a move", ImVec2(-FLT_MIN, 0))) {
        Move move;
        for (int n = 1;; ++n) {
            move.id = "m" + std::to_string(n);
            if (std::none_of(spot.moves.begin(), spot.moves.end(), [&](const Move& each) { return each.id == move.id; })) break;
        }
        spot.moves.push_back(move);
        changeSpotlight(spot, false);
        if (!project.sources.empty()) openMarker(move.id, {});
    }
    ImGui::EndDisabled();

    ImGui::SeparatorText("Rhythm");
    int speed = cutSpeedIndex(spot.cutSpeed);
    if (ImGui::Combo("Cuts", &speed, kCutSpeeds, 4)) {
        spot.cutSpeed = kCutSpeedValues[speed];
        changeSpotlight(spot, false);
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("How often the picture cuts to the move's next clip.\nEach move can have its own.");
    int intensity = static_cast<int>(spot.intensity);
    if (ImGui::Combo("Intensity", &intensity, "Calm\0Punchy\0Wild\0")) {
        spot.intensity = static_cast<Intensity>(intensity);
        changeSpotlight(spot, false);
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Calm: flashes and zooms between moves.\nPunchy: slashes, whips and hit-stops between moves.\n"
                          "Wild: harder still, with shakes and color splits inside the moves too.");
    }
    int look = static_cast<int>(spot.look);
    if (ImGui::Combo("Look", &look, "Clean: the game's own colors\0Metal: dark and cold\0Arcade: strong color\0")) {
        spot.look = static_cast<SpotlightLook>(look);
        changeSpotlight(spot, false);
    }
    if (ImGui::Checkbox("Cut on the beat", &spot.beatSync)) changeSpotlight(spot, false);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Off: every clip plays whole at normal speed, one after another.");
    if (ImGui::Checkbox("Open on the best moment", &spot.coldOpen)) changeSpotlight(spot, false);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("A few seconds of the strongest clip before the title.");
    ImGui::PopItemWidth();

    ImGui::SeparatorText("End card");
    ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x * 0.6f);
    float holds = static_cast<float>(spot.endCardSeconds);
    if (ImGui::SliderFloat("Holds for", &holds, 1.0f, 30.0f, "%.1f s", ImGuiSliderFlags_Logarithmic)) {
        // Kept with the spotlight for the next build, and applied to this
        // one now: no need to rebuild the edit for a longer end card.
        spot.endCardSeconds = std::clamp(std::round(static_cast<double>(holds) * 10.0) / 10.0, 1.0, 30.0);
        if (session_.setSpotlight(spot, true)) {
            EndCard card = session_.cut().endCard;
            card.durationFrames = std::max<std::int64_t>(1, std::llround(spot.endCardSeconds * project.frameRate.perSecond()));
            session_.setEndCard(card, true);
        }
    }
    ImGui::PopItemWidth();
    linksEditor();

    // Chapters are kept with the spotlight, so they are here after reopening it too.
    if (const std::string description = videoDescription(project, session_.cut()); !description.empty()) {
        ImGui::SeparatorText("Video description");
        ImGui::TextWrapped("%s", description.c_str());
        if (ImGui::SmallButton("Copy")) ImGui::SetClipboardText(description.c_str());
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The links and YouTube chapters, for the video's description.\nExports also write it next to each movie as a .txt file.");
    }
}

void Editor::spotlightPanel() {
    ImGui::Begin("Spotlight");
    spotlightSetup();
    ImGui::End();
}

void Editor::stopMarkerPlayback() {
    if (!markerPlaying_) return;
    markerPlaying_ = false;
    audio_.clear();
}

void Editor::openMarker(const std::string& moveId, const std::string& sourceId) {
    showMarker_ = true;
    pause();  // one picture moving at a time
    stopMarkerPlayback();
    newChapter_ = -1;
    markerMove_ = moveId;
    markerDrawAreas_ = false;
    areaDragging_ = false;
    markIn_.reset();
    markOut_.reset();
    if (!sourceId.empty()) {
        markerSource_ = sourceId;
    } else if (!session_.project().findSource(markerSource_) && !session_.project().sources.empty()) {
        markerSource_ = session_.project().sources.front().id;
    }
    ImGui::SetWindowFocus("Mark clips");
}

void Editor::markerWindow() {
    if (!showMarker_) {
        markerFocused_ = false;
        stopMarkerPlayback();
        if (markerRenderer_) {
            markerRenderer_.reset();
            markerRendererSource_.clear();
        }
        return;
    }
    const Project& project = session_.project();
    const Move* target = nullptr;
    for (const Move& move : project.spotlight.moves) {
        if (move.id == markerMove_) target = &move;
    }
    ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 44, ImGui::GetFontSize() * 34), ImGuiCond_FirstUseEver);
    const bool chapters = devlogMarking();
    const bool footageMarks = footageMarking();
    if (!ImGui::Begin(chapters ? "Mark chapters###Mark clips" : footageMarks ? "Mark footage###Mark clips" : "Mark clips###Mark clips", &showMarker_)) {
        markerFocused_ = false;
        stopMarkerPlayback();
        ImGui::End();
        return;
    }
    markerFocused_ = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (!project.findSource(markerSource_)) {
        markerSource_ = project.sources.empty() ? std::string{} : project.sources.front().id;
    }
    // Which move the clips go to (a dev log marks its own recording).
    if (chapters) {
        const ProjectSource* shown = project.findSource(markerSource_);
        ImGui::Text("Chapters and hook in %s", shown ? pathToUtf8(shown->file.filename()).c_str() : "(no recording)");
    } else if (footageMarks) {
        ImGui::TextUnformatted("Capture");
    } else {
        const std::size_t index = static_cast<std::size_t>(std::find_if(project.spotlight.moves.begin(), project.spotlight.moves.end(),
                                                                         [&](const Move& m) { return m.id == markerMove_; }) -
                                                            project.spotlight.moves.begin());
        const auto moveLabel = [&](std::size_t i) {
            const Move& move = project.spotlight.moves[i];
            return move.name.empty() ? "Move " + std::to_string(i + 1) : move.name;
        };
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14);
        if (ImGui::BeginCombo("Move", target ? moveLabel(index).c_str() : "(choose)")) {
            for (std::size_t i = 0; i < project.spotlight.moves.size(); ++i) {
                if (ImGui::Selectable(moveLabel(i).c_str(), i == index)) markerMove_ = project.spotlight.moves[i].id;
            }
            ImGui::EndCombo();
        }
    }
    if (!chapters) {
        ImGui::SameLine();
        const ProjectSource* shown = project.findSource(markerSource_);
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::BeginCombo("##capture", shown ? pathToUtf8(shown->file.filename()).c_str() : "(no captures)")) {
            for (const ProjectSource& source : project.sources) {
                if (ImGui::Selectable(pathToUtf8(source.file.filename()).c_str(), source.id == markerSource_)) {
                    markerSource_ = source.id;
                    markIn_.reset();
                    markOut_.reset();
                }
            }
            ImGui::EndCombo();
        }
    }
    const ProjectSource* source = project.findSource(markerSource_);
    const media::MediaInfo* info = source ? sourceInfo(source->id) : nullptr;
    const Rate rate = project.frameRate;
    if (!source || !info || info->duration <= Time{}) {
        ImGui::TextDisabled(source ? "This capture cannot be read." : "Add gameplay captures first.");
        ImGui::End();
        return;
    }

    // The capture alone, at normal speed, as the preview would show it in 16:9.
    // Made again only for another capture, or when the capture's trim or blur changes: not while typing.
    // Areas that are not action do not change the picture, so drawing one does not make the renderer again.
    const auto pictureChanged = [&] {
        ProjectSource shown = markerShownSource_, now = *source;
        shown.ignore.clear();
        now.ignore.clear();
        return shown != now;
    };
    if (!markerRenderer_ || markerRendererSource_ != source->id || pictureChanged() || markerShownFootage_ != footageMarks) {
        const std::int64_t frames = std::max<std::int64_t>(1, rate.indexAt(info->duration));
        markerRenderer_.reset();
        markerProject_ = project;
        markerProject_.mode = ProjectMode::Trailer;
        markerProject_.music.clear();
        markerProject_.musicCredit.show = false;
        Cut cut;
        cut.id = "marker";
        Clip clip;
        clip.id = "whole";
        clip.source = source->id;
        clip.durationFrames = frames;
        clip.gameAudioGainDb = 0.0;  // heard as recorded
        if (footageMarks) {
            // The whole capture, uncropped, so an area drawn on it lands where it is in the file.
            Framing whole;
            whole.mode = FramingMode::Fit;
            clip.framing[aspectKey(AspectClass::Landscape16x9)] = whole;
            for (ProjectSource& each : markerProject_.sources) {
                if (each.id != source->id) continue;
                each.trim = {};
                each.hudCrop = 1.0;
            }
        }
        cut.clips.push_back(clip);
        cut.endCard.enabled = false;
        markerProject_.cuts = {cut};
        markerShownFootage_ = footageMarks;
        markerRendererSource_ = source->id;
        markerShownSource_ = *source;
        markerError_.clear();
        if (brand_.ok()) {
            RenderOptions options;
            options.cutId = "marker";
            for (const OutputPreset& each : outputPresets()) {
                if (each.aspect == AspectClass::Landscape16x9) {
                    options.preset = each;
                    break;
                }
            }
            const double scale = 640.0 / std::max(options.preset.width, 1);
            options.preset.width = std::max(2, static_cast<int>(std::lround(options.preset.width * scale / 2.0)) * 2);
            options.preset.height = std::max(2, static_cast<int>(std::lround(options.preset.height * scale / 2.0)) * 2);
            options.sourceHeightLimit = 540;
            auto renderer = std::make_unique<CutRenderer>(markerProject_, *brand_.config, options);
            if (std::string error = renderer->prepare(); !error.empty()) {
                markerError_ = error;
            } else {
                markerRenderer_ = std::move(renderer);
                markerTotal_ = markerRenderer_->totalFrames();
            }
        }
    }
    if (markerSeekTo_) {
        markerFrame_ = rate.indexAt(rate.snapNearest(*markerSeekTo_));
        markerSeekTo_.reset();
        stopMarkerPlayback();
    }
    if (markerPlaying_ && markerRenderer_) {
        // The capture's own sound, so a voice can be followed while marking.
        // As in the preview, the sound card is the clock.
        while (markerQueued_ < markerTotal_ && audio_.queued() < 4800) {
            if (!markerRenderer_->mixAudio(markerQueued_, markerMix_).empty()) break;
            for (float& sample : markerMix_) sample = std::clamp(sample, -1.0f, 1.0f);
            if (audio_.running() && audio_.push(markerMix_) < markerMix_.size() / 2) break;
            ++markerQueued_;
            if (!audio_.running()) break;
        }
        if (audio_.running()) {
            markerFrame_ = rate.indexAt(rate.timeOf(markerPlayFrom_) + media::kAudioRate.timeOf(audio_.played()));
        } else {
            const double seconds = static_cast<double>(SDL_GetTicksNS() - markerPlayTicks_) / 1e9;
            markerFrame_ = markerPlayFrom_ + static_cast<std::int64_t>(seconds * rate.perSecond());
            markerQueued_ = markerFrame_;
        }
        if (markerFrame_ >= markerTotal_ - 1) {
            markerFrame_ = markerTotal_ - 1;
            stopMarkerPlayback();
        }
    }
    markerFrame_ = std::clamp<std::int64_t>(markerFrame_, 0, std::max<std::int64_t>(markerTotal_ - 1, 0));
    const Time now = rate.timeOf(markerFrame_);

    // The picture.
    const float controls = ImGui::GetFrameHeightWithSpacing() * (footageMarks ? 5.2f : 4.2f);
    ImVec2 area = ImGui::GetContentRegionAvail();
    area.y -= controls;
    if (area.x > 16 && area.y > 16) {
        const float fit = std::min(area.x / 16.0f, area.y / 9.0f);
        const ImVec2 size(16.0f * fit, 9.0f * fit);
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const ImVec2 min(std::floor(origin.x + (area.x - size.x) * 0.5f), origin.y);
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(min, ImVec2(min.x + size.x, min.y + size.y), IM_COL32(0, 0, 0, 255));
        bgfx::TextureHandle texture = BGFX_INVALID_HANDLE;
        bool flipped = false;
        std::string error = markerError_;
        if (markerRenderer_ && error.empty()) error = markerRenderer_->drawFrameLive(markerFrame_, texture, flipped);
        if (bgfx::isValid(texture) && error.empty()) {
            draw->AddImage(imgui_bgfx::textureId(texture), min, ImVec2(min.x + size.x, min.y + size.y), ImVec2(0, flipped ? 1.0f : 0.0f),
                           ImVec2(1, flipped ? 0.0f : 1.0f));
        } else if (!error.empty()) {
            draw->AddText(ImVec2(min.x + 8, min.y + 8), IM_COL32(255, 120, 100, 255), error.c_str());
        }
        if (footageMarks && info->video) footageAreas(*source, *info, min, size);
        ImGui::SetCursorScreenPos(origin);
        ImGui::Dummy(ImVec2(area.x, size.y));
    }

    // The strip: where the move's clips already are in this capture, and the marks.
    {
        const ImVec2 p0 = ImGui::GetCursorScreenPos();
        const float width = ImGui::GetContentRegionAvail().x, height = ImGui::GetFontSize() * 0.6f;
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(p0, ImVec2(p0.x + width, p0.y + height), IM_COL32(50, 50, 55, 255));
        const double total = info->duration.seconds();
        const auto x = [&](Time t) { return p0.x + static_cast<float>(std::clamp(t.seconds() / total, 0.0, 1.0)) * width; };
        if (chapters) {
            const DevLog& log = project.devlog;
            if (log.hookOut > log.hookIn) {
                draw->AddRectFilled(ImVec2(x(log.hookIn), p0.y), ImVec2(std::max(x(log.hookOut), x(log.hookIn) + 2.0f), p0.y + height),
                                    IM_COL32(80, 170, 255, 255));
            }
            for (const DevLogChapter& chapter : log.chapters) {
                draw->AddRectFilled(ImVec2(x(chapter.at) - 1.5f, p0.y - 3.0f), ImVec2(x(chapter.at) + 1.5f, p0.y + height + 3.0f),
                                    IM_COL32(230, 80, 60, 255));
            }
        }
        if (footageMarks) {
            // What the program skips as still or dark: a darker band with stripes.
            if (const auto found = skipped_.find(source->id); found != skipped_.end()) {
                for (const auto& [from, to] : found->second) {
                    const float a = x(from), b = std::max(x(to), x(from) + 2.0f);
                    draw->AddRectFilled(ImVec2(a, p0.y), ImVec2(b, p0.y + height), IM_COL32(25, 25, 28, 255));
                    draw->PushClipRect(ImVec2(a, p0.y), ImVec2(b, p0.y + height), true);
                    for (float stripe = a - height; stripe < b; stripe += 6.0f) {
                        draw->AddLine(ImVec2(stripe, p0.y + height), ImVec2(stripe + height, p0.y), IM_COL32(90, 90, 95, 255));
                    }
                    draw->PopClipRect();
                }
            }
            for (const SourceMark& mark : source->marks) {
                const ImU32 color = mark.kind == MarkKind::Never  ? IM_COL32(220, 60, 50, 255)
                                    : mark.kind == MarkKind::Must ? IM_COL32(70, 200, 110, 255)
                                                                  : IM_COL32(80, 150, 240, 255);
                draw->AddRectFilled(ImVec2(x(mark.in), p0.y), ImVec2(std::max(x(mark.out), x(mark.in) + 2.0f), p0.y + height), color);
            }
        }
        for (const Move& move : project.spotlight.moves) {
            if (chapters || footageMarks) break;
            for (const MoveInstance& instance : move.instances) {
                if (instance.source != source->id) continue;
                const ImU32 color = &move == target ? IM_COL32(230, 80, 60, 255) : IM_COL32(120, 120, 130, 255);
                draw->AddRectFilled(ImVec2(x(instance.in), p0.y), ImVec2(std::max(x(instance.out), x(instance.in) + 2.0f), p0.y + height), color);
            }
        }
        if (markIn_ || markOut_) {
            const Time a = markIn_.value_or(Time{}), b = markOut_.value_or(info->duration);
            draw->AddRectFilled(ImVec2(x(a), p0.y), ImVec2(std::max(x(b), x(a) + 2.0f), p0.y + height), IM_COL32(255, 200, 60, 200));
        }
        draw->AddLine(ImVec2(x(now), p0.y - 2), ImVec2(x(now), p0.y + height + 2), IM_COL32(255, 255, 255, 255), 2.0f);
        ImGui::InvisibleButton("strip", ImVec2(width, height));
        if (ImGui::IsItemActive()) {
            const float fraction = std::clamp((ImGui::GetIO().MousePos.x - p0.x) / std::max(width, 1.0f), 0.0f, 1.0f);
            markerFrame_ = static_cast<std::int64_t>(static_cast<double>(fraction) * static_cast<double>(markerTotal_ - 1));
            stopMarkerPlayback();
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip(chapters       ? "Red: chapters. Blue: the hook. Yellow: what is marked."
                              : footageMarks ? "Red: never used. Green: must be used. Blue: allowed.\n"
                                               "Striped: skipped as still or dark (Allow or Must use brings it back). Yellow: what is marked."
                                             : "Red: this move's clips. Gray: other moves'. Yellow: what is marked.");
        }
    }

    // Transport and marks. Space plays, the arrows step, I and O mark.
    const auto togglePlay = [&] {
        if (markerPlaying_) {
            stopMarkerPlayback();
            return;
        }
        markerPlaying_ = true;
        if (markerFrame_ >= markerTotal_ - 1) markerFrame_ = 0;
        audio_.clear();
        markerPlayFrom_ = markerQueued_ = markerFrame_;
        markerPlayTicks_ = SDL_GetTicksNS();
    };
    const auto step = [&](std::int64_t frames) {
        stopMarkerPlayback();
        markerFrame_ = std::clamp<std::int64_t>(markerFrame_ + frames, 0, std::max<std::int64_t>(markerTotal_ - 1, 0));
    };
    const auto markIn = [&] {
        markIn_ = now;
        if (markOut_ && *markOut_ <= now) markOut_.reset();
    };
    const auto markOut = [&] {
        markOut_ = now;
        if (markIn_ && *markIn_ >= now) markIn_.reset();
    };
    const bool canAdd = (target || chapters || footageMarks) && markIn_ && markOut_ && *markOut_ > *markIn_;
    // Footage: the marked part becomes a never-use or must-use mark. A new mark
    // replaces whatever older marks it overlaps, so a part can be re-marked.
    const auto addMark = [&](MarkKind kind) {
        if (!markIn_ || !markOut_ || *markOut_ <= *markIn_) return;
        std::vector<SourceMark> marks;
        for (const SourceMark& mark : source->marks) {
            if (mark.out <= *markIn_ || *markOut_ <= mark.in) marks.push_back(mark);
        }
        if (marks.size() >= kMaxSourceMarks) {
            status("A capture can have at most " + std::to_string(kMaxSourceMarks) + " marks.", true);
            return;
        }
        marks.push_back({kind, *markIn_, *markOut_});
        session_.setSourceMarks(source->id, marks);
        status(std::format("{}: {} - {}", kind == MarkKind::Never ? "Never used" : kind == MarkKind::Must ? "Must be used" : "Allowed",
                           clock(*markIn_), clock(*markOut_)));
        markIn_.reset();
        markOut_.reset();
    };
    // A dev log: C puts a chapter where the recording is, and its title is typed next.
    const auto addChapter = [&] {
        DevLog log = project.devlog;
        if (log.chapters.size() >= kMaxDevLogChapters) {
            status("A dev log can have at most " + std::to_string(kMaxDevLogChapters) + " chapters.", true);
            return;
        }
        if (std::any_of(log.chapters.begin(), log.chapters.end(), [&](const DevLogChapter& c) { return std::abs((c.at - now).seconds()) < 1.0; })) {
            status("There is a chapter here already.", true);
            return;
        }
        const auto at = std::upper_bound(log.chapters.begin(), log.chapters.end(), now, [](Time t, const DevLogChapter& c) { return t < c.at; });
        newChapter_ = static_cast<int>(at - log.chapters.begin());
        log.chapters.insert(at, {"", now});
        changeDevLog(log, false);
        focusChapterTitle_ = true;
        status("Chapter added at " + clock(now) + ": type its title.");
    };
    const auto add = [&] {
        if (!canAdd) return;
        if (chapters) {
            DevLog log = project.devlog;
            log.hookIn = *markIn_;
            log.hookOut = *markOut_;
            changeDevLog(log, false);
            status(std::format("Hook set: {} - {}", clock(*markIn_), clock(*markOut_)));
            markIn_.reset();
            markOut_.reset();
            return;
        }
        Spotlight spot = project.spotlight;
        for (Move& move : spot.moves) {
            if (move.id != markerMove_) continue;
            if (move.instances.size() >= kMaxInstances) {
                status("A move can have at most " + std::to_string(kMaxInstances) + " clips.", true);
                return;
            }
            move.instances.push_back({source->id, *markIn_, *markOut_});
        }
        changeSpotlight(spot, false);
        status(std::format("Clip added: {} - {}", clock(*markIn_), clock(*markOut_)));
        markIn_.reset();
        markOut_.reset();
    };
    if (markerFocused_ && !ImGui::GetIO().WantTextInput) {
        if (ImGui::IsKeyPressed(ImGuiKey_Space, false)) togglePlay();
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) step(ImGui::GetIO().KeyShift ? -10 : -1);
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) step(ImGui::GetIO().KeyShift ? 10 : 1);
        if (ImGui::IsKeyPressed(ImGuiKey_I, false)) markIn();
        if (ImGui::IsKeyPressed(ImGuiKey_O, false)) markOut();
        if (chapters && ImGui::IsKeyPressed(ImGuiKey_C, false)) addChapter();
        if (footageMarks && ImGui::IsKeyPressed(ImGuiKey_N, false)) addMark(MarkKind::Never);
        if (footageMarks && ImGui::IsKeyPressed(ImGuiKey_M, false)) addMark(MarkKind::Must);
        if (footageMarks && ImGui::IsKeyPressed(ImGuiKey_A, false)) addMark(MarkKind::Allow);
        if (!footageMarks && (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false))) add();
    }
    if (ImGui::Button(markerPlaying_ ? "Pause##marker" : "Play##marker", ImVec2(ImGui::GetFontSize() * 4.5f, 0))) togglePlay();
    ImGui::SameLine();
    ImGui::Text("%s / %s", clock(now).c_str(), clock(info->duration).c_str());
    ImGui::SameLine();
    if (ImGui::Button("Mark in (I)")) markIn();
    ImGui::SameLine();
    if (ImGui::Button("Mark out (O)")) markOut();
    ImGui::SameLine();
    ImGui::BeginDisabled(!canAdd);
    if (footageMarks) {
        if (ImGui::Button("Never use (N)")) addMark(MarkKind::Never);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Keeps this part out of every automatic edit:\na bug, a spoiler, a loading screen.");
        ImGui::SameLine();
        if (ImGui::Button("Must use (M)")) addMark(MarkKind::Must);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Puts this part in the automatic edit, on one of its strongest moments.");
        ImGui::SameLine();
        if (ImGui::Button("Allow (A)")) addMark(MarkKind::Allow);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip("Lets the automatic edit use this part although it looks still or dark\n(a slow, moody moment, a dark level). It is not forced in.");
        }
    } else if (ImGui::Button(chapters ? "Use as the hook (Enter)" : "Add to the move (Enter)")) {
        add();
    }
    ImGui::EndDisabled();
    if (chapters) {
        ImGui::SameLine();
        if (ImGui::Button("Chapter here (C)")) addChapter();
        // The title of the chapter just added, typed straight away.
        if (newChapter_ >= 0 && newChapter_ < static_cast<int>(project.devlog.chapters.size())) {
            DevLog log = project.devlog;
            DevLogChapter& chapter = log.chapters[static_cast<std::size_t>(newChapter_)];
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 18);
            if (focusChapterTitle_) {
                ImGui::SetKeyboardFocusHere();
                focusChapterTitle_ = false;
            }
            if (ImGui::InputTextWithHint(("Title at " + clock(chapter.at)).c_str(), "Chapter title, then Enter", &chapter.title,
                                         ImGuiInputTextFlags_EnterReturnsTrue)) {
                newChapter_ = -1;
            }
            if (ImGui::IsItemEdited()) changeDevLog(log, true);
        }
    }
    if (footageMarks) {
        ImGui::Checkbox("Draw areas that are not action", &markerDrawAreas_);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Drag over the picture around a health bar, a timer or a kill feed:\n"
                              "the automatic edit stops judging motion there. They stay in the video.\n"
                              "Click an area to remove it.");
        }
    }
    if (markIn_ || markOut_) {
        ImGui::Text("In %s   Out %s", markIn_ ? clock(*markIn_).c_str() : "-", markOut_ ? clock(*markOut_).c_str() : "-");
        if (canAdd) {
            ImGui::SameLine();
            ImGui::TextDisabled("(%.1f s)", (*markOut_ - *markIn_).seconds());
        }
    } else if (chapters) {
        ImGui::TextDisabled("Space plays, the arrows step (Shift: ten frames). C adds a chapter here; I and O mark the opening hook.");
    } else if (footageMarks && markerDrawAreas_) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("Drag over the picture to mark an area that is not action; click one to remove it. %zu of %zu areas.",
                           source->ignore.size(), kMaxCovers);
        ImGui::PopStyleColor();
    } else if (footageMarks) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("Space plays, the arrows step (Shift: ten frames). I and O mark a part; N never uses it, M must use it, A allows it.");
        ImGui::PopStyleColor();
    } else if (!target) {
        ImGui::TextColored(kHintColor, "Choose the move these clips show.");
    } else {
        ImGui::TextDisabled("Space plays, the arrows step a frame (Shift: ten), I marks where the move starts, O where it ends.");
    }
    if (footageMarks) footageMarksList(*source);
    ImGui::End();
}

void Editor::footageAreas(const ProjectSource& source, const media::MediaInfo& info, ImVec2 min, ImVec2 size) {
    // Where the capture sits inside the 16:9 picture (it is fitted whole, over black).
    double width = info.video->width, height = info.video->height;
    if (info.video->rotationDegrees % 180 != 0) std::swap(width, height);
    if (width <= 0 || height <= 0) return;
    const double scale = std::min(size.x / width, size.y / height);
    const ImVec2 shown(static_cast<float>(width * scale), static_cast<float>(height * scale));
    const ImVec2 at(min.x + (size.x - shown.x) * 0.5f, min.y + (size.y - shown.y) * 0.5f);
    const auto screen = [&](double x, double y) {
        return ImVec2(at.x + static_cast<float>(x) * shown.x, at.y + static_cast<float>(y) * shown.y);
    };
    const auto fraction = [&](ImVec2 p) {
        return std::pair{std::clamp(static_cast<double>((p.x - at.x) / shown.x), 0.0, 1.0),
                         std::clamp(static_cast<double>((p.y - at.y) / shown.y), 0.0, 1.0)};
    };
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->PushClipRect(min, ImVec2(min.x + size.x, min.y + size.y), true);
    for (const CoverRect& cover : source.covers) {
        draw->AddRect(screen(cover.x, cover.y), screen(cover.x + cover.width, cover.y + cover.height), IM_COL32(120, 200, 255, 200), 0, 0, 1.5f);
    }
    for (const CoverRect& area : source.ignore) {
        const ImVec2 a = screen(area.x, area.y), b = screen(area.x + area.width, area.y + area.height);
        draw->AddRectFilled(a, b, IM_COL32(230, 60, 60, markerDrawAreas_ ? 90 : 55));
        draw->AddRect(a, b, IM_COL32(255, 90, 90, 230), 0, 0, 1.5f);
    }
    if (markerDrawAreas_) {
        ImGui::SetCursorScreenPos(min);
        ImGui::InvisibleButton("##areas", size);
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        if (ImGui::IsItemActivated()) {
            std::tie(areaDragX_, areaDragY_) = fraction(mouse);
            areaDragging_ = true;
        }
        if (areaDragging_) {
            const auto [x, y] = fraction(mouse);
            const CoverRect drawn{std::min(x, areaDragX_), std::min(y, areaDragY_), std::abs(x - areaDragX_), std::abs(y - areaDragY_)};
            if (ImGui::IsItemActive()) {
                draw->AddRectFilled(screen(drawn.x, drawn.y), screen(drawn.x + drawn.width, drawn.y + drawn.height), IM_COL32(255, 200, 60, 70));
                draw->AddRect(screen(drawn.x, drawn.y), screen(drawn.x + drawn.width, drawn.y + drawn.height), IM_COL32(255, 200, 60, 255), 0, 0, 1.5f);
            } else {
                areaDragging_ = false;
                std::vector<CoverRect> areas = source.ignore;
                if (drawn.width >= 0.01 && drawn.height >= 0.01) {
                    if (areas.size() < kMaxCovers) {
                        areas.push_back(drawn);
                        session_.setSourceIgnore(source.id, areas);
                    } else {
                        status("A capture can have " + std::to_string(kMaxCovers) + " areas that are not action. Remove one first.", true);
                    }
                } else {
                    // A click: remove the area under it (the last drawn, when they overlap).
                    for (std::size_t i = areas.size(); i-- > 0;) {
                        const CoverRect& area = areas[i];
                        if (x >= area.x && x <= area.x + area.width && y >= area.y && y <= area.y + area.height) {
                            areas.erase(areas.begin() + static_cast<std::ptrdiff_t>(i));
                            session_.setSourceIgnore(source.id, areas);
                            break;
                        }
                    }
                }
            }
        } else if (ImGui::IsItemHovered()) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
        }
    }
    draw->PopClipRect();
}

void Editor::footageMarksButton(const std::string& sourceId) {
    if (ImGui::Button("Mark footage...")) openMarker(kFootageMarker, sourceId);
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Play a capture and mark parts the automatic edit must never use\n(a bug, a spoiler) or must always use (a moment that has to be seen).");
    }
}

void Editor::footageMarksSummary() {
    int never = 0, must = 0, allowed = 0;
    for (const ProjectSource& source : session_.project().sources) {
        for (const SourceMark& mark : source.marks) (mark.kind == MarkKind::Never ? never : mark.kind == MarkKind::Must ? must : allowed) += 1;
    }
    if (never + must + allowed == 0) return;
    std::string text;
    if (never > 0) text = std::to_string(never) + (never == 1 ? " part never used" : " parts never used");
    if (must > 0) text += (text.empty() ? "" : ", ") + std::to_string(must) + " must be used";
    if (allowed > 0) text += (text.empty() ? "" : ", ") + std::to_string(allowed) + " allowed";
    // Beside the buttons when it fits, below them when the panel is narrow.
    ImGui::SameLine();
    if (ImGui::CalcTextSize(text.c_str()).x > ImGui::GetContentRegionAvail().x) ImGui::NewLine();
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
}

void Editor::footageMarksList(const ProjectSource& source) {
    // What the program skips here, and a way to let it all back in.
    if (const auto found = skipped_.find(source.id); found != skipped_.end() && !found->second.empty()) {
        std::vector<std::pair<Time, Time>> open;  // skipped stretches no mark covers yet
        double seconds = 0;
        for (const auto& range : found->second) {
            seconds += (range.second - range.first).seconds();
            const bool marked = std::any_of(source.marks.begin(), source.marks.end(),
                                            [&](const SourceMark& m) { return m.in < range.second && range.first < m.out; });
            if (!marked) open.push_back(range);
        }
        ImGui::TextDisabled("Skipped as still or dark: %d %s, %.1f s.", static_cast<int>(found->second.size()),
                            found->second.size() == 1 ? "part" : "parts", seconds);
        if (!open.empty()) {
            ImGui::SameLine();
            if (ImGui::SmallButton("Allow all skipped parts")) {
                std::vector<SourceMark> marks = source.marks;
                for (const auto& [from, to] : open) {
                    if (marks.size() >= kMaxSourceMarks) break;
                    marks.push_back({MarkKind::Allow, from, to});
                }
                if (marks.size() - source.marks.size() < open.size()) status("Some skipped parts were left: a capture can have at most " + std::to_string(kMaxSourceMarks) + " marks.", true);
                session_.setSourceMarks(source.id, marks);
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Lets the automatic edit use every skipped part of this capture.\nUseful when the game is slow or dark by design.");
        }
    }
    if (source.marks.empty()) {
        ImGui::TextDisabled("No marks on this capture: the automatic edit picks by action alone.");
        return;
    }
    std::optional<std::size_t> remove;
    for (std::size_t i = 0; i < source.marks.size(); ++i) {
        const SourceMark& mark = source.marks[i];
        ImGui::PushID(static_cast<int>(i));
        ImGui::TextColored(mark.kind == MarkKind::Never  ? ImVec4(0.95f, 0.45f, 0.4f, 1.0f)
                           : mark.kind == MarkKind::Must ? ImVec4(0.4f, 0.85f, 0.5f, 1.0f)
                                                         : ImVec4(0.45f, 0.65f, 1.0f, 1.0f),
                           "%s", mark.kind == MarkKind::Never ? "Never use" : mark.kind == MarkKind::Must ? "Must use" : "Allowed");
        ImGui::SameLine();
        ImGui::Text("%s - %s", clock(mark.in).c_str(), clock(mark.out).c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton("Go")) {
            if (showMarker_ && markerSource_ == source.id) {
                markerSeekTo_ = mark.in;
            } else {
                openMarker(kFootageMarker, source.id);
                markerSeekTo_ = mark.in;
            }
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Show this part in the marking window.");
        ImGui::SameLine();
        if (ImGui::SmallButton("Remove")) remove = i;
        ImGui::PopID();
    }
    if (remove) {
        std::vector<SourceMark> marks = source.marks;
        marks.erase(marks.begin() + static_cast<std::ptrdiff_t>(*remove));
        session_.setSourceMarks(source.id, marks);
    }
}

void Editor::moreCreditsEditor() {
    for (std::size_t track = 1; track <= session_.project().moreMusic.size(); ++track) {
        const Project& project = session_.project();
        const MusicCredit shown = creditFor(project, track);  // with the blanks filled in
        MusicCredit credit = track <= project.moreCredits.size() ? project.moreCredits[track - 1] : MusicCredit{};
        ImGui::PushID(static_cast<int>(track + 4000));
        if (ImGui::TreeNode("song", "Song %d: %s", static_cast<int>(track + 1), shown.title.c_str())) {
            bool changed = prefilledText("Song", shown.title, credit.title);
            changed |= prefilledText("Artist", shown.artist, credit.artist);
            changed |= prefilledText("Album", shown.album, credit.album);
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::TextWrapped("Clear a box to go back to the file's name, or the first song's artist and album.");
            ImGui::PopStyleColor();
            if (changed) session_.setSongCredit(track, credit, true);
            ImGui::TreePop();
        }
        ImGui::PopID();
    }
}

void Editor::moreMusicEditor() {
    const Project& project = session_.project();
    std::vector<fs::path> songs = project.moreMusic;
    std::optional<std::size_t> remove, raise;
    for (std::size_t i = 0; i < songs.size(); ++i) {
        ImGui::PushID(static_cast<int>(i + 3000));
        if (ImGui::SmallButton("x")) remove = i;
        ImGui::SameLine();
        ImGui::BeginDisabled(i == 0);
        if (ImGui::SmallButton("Up")) raise = i;
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::TextWrapped("then %s%s", pathToUtf8(songs[i].filename()).c_str(), i + 1 == songs.size() && (project.mode != ProjectMode::Trailer || autoSongSeconds_ == 0.0) ? " (loops)" : "");
        ImGui::PopID();
    }
    if (remove) songs.erase(songs.begin() + static_cast<std::ptrdiff_t>(*remove));
    if (raise) std::swap(songs[*raise], songs[*raise - 1]);
    if (remove || raise) session_.setMoreMusic(songs);
    ImGui::BeginDisabled(songs.size() >= kMaxMoreMusic);
    if (ImGui::Button("Add songs after it...")) {
        pickFiles(PickKind::Audio, true, [this](const std::vector<fs::path>& files) {
            std::vector<fs::path> list = session_.project().moreMusic;
            for (const fs::path& file : files) {
                if (list.size() < kMaxMoreMusic) list.push_back(file);
            }
            if (session_.setMoreMusic(list)) status("Make the edit again to join the new songs in.");
        });
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("Songs join on bar lines, so the beat never stumbles.\nThe last one loops for as long as the video runs.");
    }
    if (!songs.empty() && project.mode == ProjectMode::Trailer) {
        const std::pair<double, const char*> turns[] = {{-1.0, "Share the video evenly"}, {8.0, "Every 8 seconds"}, {15.0, "Every 15 seconds"}, {30.0, "Every 30 seconds"}, {60.0, "Every minute"}, {0.0, "When each song ends"}};
        std::string shown = std::format("Every {:.0f} seconds", autoSongSeconds_);
        for (const auto& [seconds, label] : turns) {
            if (seconds == autoSongSeconds_) shown = label;
        }
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.6f);
        if (ImGui::BeginCombo("Change song", shown.c_str())) {
            for (const auto& [seconds, label] : turns) {
                if (ImGui::Selectable(label, seconds == autoSongSeconds_)) autoSongSeconds_ = seconds;
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("How long each song plays before the next one takes over, on a bar line.\nEach plays its strongest part, not its beginning.");
    }
    if (!songs.empty() || project.mode == ProjectMode::Spotlight) {
        float crossfade = static_cast<float>(project.musicCrossfadeSeconds);
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.6f);
        if (ImGui::SliderFloat("Crossfade", &crossfade, 0.0f, 4.0f, "%.2f s")) {
            session_.setMusicCrossfade(std::clamp(std::round(static_cast<double>(crossfade) * 100.0) / 100.0, 0.0, 4.0), true);
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("How long two songs overlap where they join (and where the last one loops).");
    }
}

void Editor::keepEndCardForSpotlight(float seconds) {
    if (session_.project().mode != ProjectMode::Spotlight) return;
    Spotlight spot = session_.project().spotlight;
    spot.endCardSeconds = std::clamp(std::round(static_cast<double>(seconds) * 10.0) / 10.0, 1.0, 30.0);
    (void)session_.setSpotlight(spot, true);
}

void Editor::linksEditor() {
    std::vector<Link> links = session_.project().links;
    bool changed = false;
    std::optional<std::size_t> remove;
    ImGui::TextUnformatted("Links");
    for (std::size_t i = 0; i < links.size(); ++i) {
        ImGui::PushID(static_cast<int>(i + 2000));
        Link& link = links[i];
        if (ImGui::SmallButton("x")) remove = i;
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.38f);
        changed |= ImGui::InputTextWithHint("##label", "Wishlist on Steam", &link.label);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-FLT_MIN);
        changed |= ImGui::InputTextWithHint("##url", "store.steampowered.com/app/...", &link.url);
        ImGui::Indent(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x);
        changed |= ImGui::Checkbox("QR code", &link.qr);
        if (!link.url.empty()) {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", shortAddress(link.url).c_str());
        }
        ImGui::Unindent(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x);
        ImGui::PopID();
    }
    if (remove) {
        links.erase(links.begin() + static_cast<std::ptrdiff_t>(*remove));
        changed = true;
    }
    ImGui::BeginDisabled(links.size() >= kMaxLinks);
    if (ImGui::Button("Add a link")) {
        links.push_back({});
        changed = true;
    }
    ImGui::EndDisabled();
    if (changed) session_.setLinks(links, true);

    const bool anyCode = std::any_of(links.begin(), links.end(), [](const Link& l) { return l.qr && !l.url.empty(); });
    if (!links.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("The first two with a QR code are shown beside the title. Phone (9:16) videos show the address and \"Link in description\" instead.");
        ImGui::PopStyleColor();
    }
    const Project& project = session_.project();
    const double holds = project.mode == ProjectMode::Spotlight
                             ? project.spotlight.endCardSeconds
                             : static_cast<double>(session_.cut().endCard.durationFrames) / project.frameRate.perSecond();
    if (anyCode && holds < 7.0) {
        ImGui::PushStyleColor(ImGuiCol_Text, kHintColor);
        ImGui::TextWrapped("Viewers need about 7 seconds to scan a code: hold the end card longer.");
        ImGui::PopStyleColor();
    }
}

}  // namespace tbr
