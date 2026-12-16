// The dev log in the editor: which video is the recording, its chapters and
// hook, the gameplay to cut away to, and each piece of polish.

#include "app/Editor.hpp"

#include "core/PathText.hpp"
#include "core/VideoDescription.hpp"
#include "editor/DevLogEditor.hpp"

#include <imgui_stdlib.h>

#include <algorithm>
#include <cmath>
#include <format>

namespace tbr {
namespace {

namespace fs = std::filesystem;

/// "1:02.5": minutes, seconds and tenths.
std::string clock(Time t) {
    const double seconds = std::max(0.0, t.seconds());
    const auto tenths = static_cast<long long>(std::llround(seconds * 10.0));
    return std::format("{}:{:02}.{}", tenths / 600, tenths / 10 % 60, tenths % 10);
}

}  // namespace

void Editor::changeDevLog(const DevLog& devlog, bool coalesce) {
    if (!session_.setDevLog(devlog, coalesce)) {
        status("That change to the dev log could not be made.", true);
        return;
    }
    spotlightRemake_ = true;  // made again once typing stops
}

void Editor::openDevLogMarker() {
    const Project& project = session_.project();
    std::string recording = project.devlog.recording;
    if (!project.findSource(recording) && !project.sources.empty()) recording = project.sources.front().id;
    openMarker(kDevLogMarker, recording);
    ImGui::SetWindowFocus("Mark clips");
}

void Editor::startChapterSuggestion() {
    const Project& project = session_.project();
    std::string id = project.devlog.recording;
    if (!project.findSource(id) && !project.sources.empty()) id = project.sources.front().id;
    const ProjectSource* source = project.findSource(id);
    if (!source || suggestion_) return;
    suggestion_ = std::make_unique<ChapterSuggestion>();
    ChapterSuggestion* job = suggestion_.get();
    job->worker = std::thread([job, file = source->file] {
        editor::VoiceLevels levels;
        job->error = editor::measureVoice(file, levels);
        if (job->error.empty()) job->chapters = editor::suggestChapters(levels);
        job->done = true;
    });
    status("Listening to the recording for long pauses...");
}

void Editor::finishChapterSuggestion() {
    if (!suggestion_ || !suggestion_->done) return;
    suggestion_->worker.join();
    const std::vector<DevLogChapter> found = std::move(suggestion_->chapters);
    const std::string error = std::move(suggestion_->error);
    suggestion_.reset();
    if (!error.empty()) {
        status("Could not listen to the recording: " + error, true);
        return;
    }
    DevLog log = session_.project().devlog;
    // Added beside the chapters already there, never on top of one.
    int added = 0;
    for (const DevLogChapter& chapter : found) {
        const bool near = std::any_of(log.chapters.begin(), log.chapters.end(), [&](const DevLogChapter& each) {
            return std::abs((each.at - chapter.at).seconds()) < 20.0;
        });
        if (near || log.chapters.size() >= kMaxDevLogChapters) continue;
        log.chapters.push_back(chapter);
        ++added;
    }
    std::stable_sort(log.chapters.begin(), log.chapters.end(), [](const DevLogChapter& a, const DevLogChapter& b) { return a.at < b.at; });
    if (added == 0) {
        status("No long pauses away from the chapters already there.");
        return;
    }
    changeDevLog(log, false);
    status(std::format("{} chapter{} suggested at long pauses: give them titles.", added, added == 1 ? "" : "s"));
}

void Editor::devlogSetup() {
    finishChapterSuggestion();
    const Project& project = session_.project();
    DevLog log = project.devlog;
    const float labelRoom = ImGui::GetFontSize() * 7.5f;
    ImGui::PushItemWidth(-labelRoom);

    ImGui::SeparatorText("The recording");
    if (project.sources.empty()) {
        ImGui::TextWrapped("Drop the narrated video first, then any gameplay to cut away to.");
    } else {
        const ProjectSource* recording = project.findSource(log.recording);
        if (!recording) recording = &project.sources.front();
        if (ImGui::BeginCombo("Recording", pathToUtf8(recording->file.filename()).c_str())) {
            for (const ProjectSource& source : project.sources) {
                if (ImGui::Selectable(pathToUtf8(source.file.filename()).c_str(), &source == recording)) {
                    log.recording = source.id;
                    std::erase(log.cutaways, source.id);  // it cannot be its own cut-away
                    changeDevLog(log, false);
                }
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The video with your voice: a talking head, a narrated screen recording.");
        if (log.recording.empty()) {
            // Settled now, so cut-aways and chapters refer to it.
            log.recording = recording->id;
            session_.setDevLog(log, true);
        }
    }
    if (ImGui::InputTextWithHint("Episode", "Devlog #12", &log.episode)) changeDevLog(log, true);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("On the title card, and as a lower third as the recording starts.");

    ImGui::SeparatorText("Chapters");
    int remove = -1;
    for (std::size_t i = 0; i < log.chapters.size(); ++i) {
        DevLogChapter& chapter = log.chapters[i];
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::SmallButton("x")) remove = static_cast<int>(i);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Remove this chapter");
        ImGui::SameLine();
        if (ImGui::SmallButton(clock(chapter.at).c_str())) {
            openDevLogMarker();
            markerSeekTo_ = chapter.at;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Hear it in the marking window");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::InputTextWithHint("##title", "Chapter title", &chapter.title)) changeDevLog(log, true);
        ImGui::PopID();
    }
    if (remove >= 0) {
        log.chapters.erase(log.chapters.begin() + remove);
        changeDevLog(log, false);
    }
    ImGui::BeginDisabled(project.sources.empty());
    if (ImGui::Button("Mark chapters...")) openDevLogMarker();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("Play the recording and press C where each chapter starts.\nI and O mark the opening hook.");
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(suggestion_ != nullptr);
    if (ImGui::Button(suggestion_ ? "Listening..." : "Suggest chapters")) startChapterSuggestion();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Adds chapters at the long pauses in your talk, at least 45 s apart.");
    ImGui::EndDisabled();
    if (log.chapters.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("None yet: suggested at long pauses when the video is made.");
        ImGui::PopStyleColor();
    }

    ImGui::SeparatorText("Opening hook");
    if (log.hookOut > log.hookIn) {
        ImGui::Text("%s - %s (%.1f s)", clock(log.hookIn).c_str(), clock(log.hookOut).c_str(), (log.hookOut - log.hookIn).seconds());
        ImGui::SameLine();
        if (ImGui::SmallButton("Automatic")) {
            log.hookIn = log.hookOut = Time{};
            changeDevLog(log, false);
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Let the liveliest few seconds be found instead.");
    } else {
        ImGui::TextDisabled("Automatic: the liveliest few seconds of your talk.");
    }
    if (ImGui::Checkbox("Open on the hook", &log.hook)) changeDevLog(log, false);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Three to five seconds before the title, then the recording from its start.\nMark your own with I and O in the marking window.");

    ImGui::SeparatorText("Cut-aways");
    if (ImGui::Checkbox("Cut away to gameplay", &log.useCutaways)) changeDevLog(log, false);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Three to five seconds of the liveliest gameplay over your voice, about every half minute.");
    if (log.useCutaways) {
        ImGui::Indent(ImGui::GetFontSize() * 0.5f);
        int others = 0;
        for (const ProjectSource& source : project.sources) {
            if (source.id == log.recording || (log.recording.empty() && &source == &project.sources.front())) continue;
            ++others;
            bool on = log.cutaways.empty() || std::find(log.cutaways.begin(), log.cutaways.end(), source.id) != log.cutaways.end();
            if (ImGui::Checkbox(pathToUtf8(source.file.filename()).c_str(), &on)) {
                // An empty list means every other video; spelled out once one is left out.
                if (log.cutaways.empty()) {
                    for (const ProjectSource& each : project.sources) {
                        if (each.id != log.recording && !(log.recording.empty() && &each == &project.sources.front())) log.cutaways.push_back(each.id);
                    }
                }
                if (on) {
                    log.cutaways.push_back(source.id);
                } else {
                    std::erase(log.cutaways, source.id);
                }
                std::sort(log.cutaways.begin(), log.cutaways.end());
                log.cutaways.erase(std::unique(log.cutaways.begin(), log.cutaways.end()), log.cutaways.end());
                if (static_cast<int>(log.cutaways.size()) == others || log.cutaways.empty()) {
                    // All of them is the default; none of them is turning cut-aways off.
                    if (log.cutaways.empty()) log.useCutaways = false;
                    log.cutaways.clear();
                }
                changeDevLog(log, false);
            }
        }
        if (others == 0) ImGui::TextDisabled("Add gameplay videos to cut away to.");
        ImGui::Unindent(ImGui::GetFontSize() * 0.5f);
    }

    ImGui::SeparatorText("Polish");
    if (ImGui::Checkbox("Cut long pauses", &log.trimSilences)) changeDevLog(log, false);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Jump cuts where you stop talking, keeping room around every word.");
    if (log.trimSilences) {
        float longest = static_cast<float>(log.silenceSeconds);
        if (ImGui::SliderFloat("Longest pause", &longest, 0.3f, 5.0f, "%.1f s", ImGuiSliderFlags_Logarithmic)) {
            log.silenceSeconds = std::clamp(std::round(static_cast<double>(longest) * 10.0) / 10.0, 0.3, 5.0);
            changeDevLog(log, true);
        }
    }
    if (ImGui::Checkbox("Zoom punches", &log.zoomPunches)) changeDevLog(log, false);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Push in 10 to 15 %% at jump cuts, at most once every 8 seconds.");
    if (ImGui::Checkbox("Music bed", &log.musicBed)) changeDevLog(log, false);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("The music plays under your voice and comes up in the pauses and on the cards.");
    if (log.musicBed) {
        float under = static_cast<float>(log.musicDuckDb);
        if (ImGui::SliderFloat("Under the voice", &under, 6.0f, 40.0f, "%.0f dB")) {
            log.musicDuckDb = std::clamp(std::round(static_cast<double>(under)), 6.0, 40.0);
            changeDevLog(log, true);
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("How far below your voice the music sits while you talk.\n15 dB or more keeps every word clear.");
        if (project.music.empty()) ImGui::TextDisabled("Choose music for the bed.");
    }
    if (ImGui::Checkbox("Title card", &log.titleCard)) changeDevLog(log, false);
    if (ImGui::Checkbox("Chapter cards", &log.chapterCards)) changeDevLog(log, false);
    if (ImGui::Checkbox("Progress bar", &log.progressBar)) changeDevLog(log, false);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("A thin bar along the bottom, marked where each chapter starts.");
    if (ImGui::Checkbox("Episode lower third", &log.episodeLowerThird)) changeDevLog(log, false);
    ImGui::PopItemWidth();

    ImGui::SeparatorText("End card");
    ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x * 0.6f);
    float holds = static_cast<float>(log.endCardSeconds);
    if (ImGui::SliderFloat("Holds for", &holds, 1.0f, 30.0f, "%.1f s", ImGuiSliderFlags_Logarithmic)) {
        // Kept for the next build, and applied to this one now.
        log.endCardSeconds = std::clamp(std::round(static_cast<double>(holds) * 10.0) / 10.0, 1.0, 30.0);
        if (session_.setDevLog(log, true)) {
            EndCard card = session_.cut().endCard;
            card.durationFrames = std::max<std::int64_t>(1, std::llround(log.endCardSeconds * project.frameRate.perSecond()));
            session_.setEndCard(card, true);
        }
    }
    ImGui::PopItemWidth();
    linksEditor();

    if (const std::string description = videoDescription(project, session_.cut()); !description.empty()) {
        ImGui::SeparatorText("Video description");
        ImGui::TextWrapped("%s", description.c_str());
        if (ImGui::SmallButton("Copy")) ImGui::SetClipboardText(description.c_str());
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The links and YouTube chapters, for the video's description.\nExports also write it next to each movie as a .txt file.");
    }
}

void Editor::devlogPanel() {
    ImGui::Begin("Dev log");
    devlogSetup();
    ImGui::End();
}

}  // namespace tbr
