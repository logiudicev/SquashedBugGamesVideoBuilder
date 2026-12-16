// The dev log in the editor: which video is the recording, its chapters and
// hook, the gameplay to cut away to, and each piece of polish.

#include "app/Editor.hpp"

#include "core/Captions.hpp"
#include "core/PathText.hpp"
#include "core/VideoDescription.hpp"
#include "editor/DevLogEditor.hpp"

#include <imgui_stdlib.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <sstream>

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
    finishCaptionJobs();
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
    captionsSection(log);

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

void Editor::startHearing() {
    const fs::path model = speechModelToUse(speechModel_);
    const fs::path recording = devlogRecordingFile(session_.project());
    if (model.empty() || recording.empty() || hearing_) return;
    hearing_ = std::make_unique<Hearing>();
    Hearing* job = hearing_.get();
    job->file = recording;
    job->worker = std::thread([job, model] {
        job->result = editor::transcribe(job->file, model, [job](double done) {
            job->progress = done;
            return !job->cancel.load();
        });
        job->done = true;
    });
    status("Hearing the words on this computer; nothing is uploaded...");
}

void Editor::finishCaptionJobs() {
    if (download_ && download_->done) {
        download_->worker.join();
        const std::string error = download_->error;
        download_.reset();
        if (error == "canceled") status("Download stopped.");
        else if (!error.empty()) status("Could not download the speech model: " + error, true);
        else {
            status("The speech model is ready.");
            startHearing();  // what the download was for
        }
    }
    if (hearing_ && hearing_->done) {
        hearing_->worker.join();
        editor::Transcript heard = std::move(hearing_->result);
        const fs::path file = hearing_->file;
        hearing_.reset();
        if (heard.error == "canceled") {
            status("Stopped hearing the words.");
            return;
        }
        if (!heard.error.empty()) {
            status("Could not hear the words: " + heard.error, true);
            return;
        }
        if (heard.words.empty()) {
            status("No words were heard in the recording.", true);
            return;
        }
        DevLog log = session_.project().devlog;
        log.words = std::move(heard.words);
        log.wordsFrom = file;
        log.captions = true;
        const std::size_t count = log.words.size();
        changeDevLog(log, false);
        status(std::format("{} words heard. Captions are on.", count));
    }
}

void Editor::captionsSection(DevLog& log) {
    const Project& project = session_.project();
    ImGui::SeparatorText("Captions");
    const std::vector<CaptionWord>* words = devlogCaptionWords(project);
    if (ImGui::Checkbox("Word-by-word captions", &log.captions)) {
        changeDevLog(log, false);
        if (log.captions && !words && !hearing_ && !download_ && editor::processorCanHear() && !speechModelToUse(speechModel_).empty()) startHearing();
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("What you say, a few words at a time, the word being said picked out in your color.\nMost people watch with the sound off.");
    const float wide = ImGui::GetContentRegionAvail().x;
    const float mb = 1024.0f * 1024.0f;

    if (download_) {
        const auto total = static_cast<float>(std::max<std::uintmax_t>(1, download_->state.total));
        const auto got = static_cast<float>(download_->state.received.load());
        const std::string label = std::format("{:.0f} of {:.0f} MB", got / mb, total / mb);
        ImGui::ProgressBar(got / total, ImVec2(wide * 0.7f, 0), label.c_str());
        ImGui::SameLine();
        ImGui::BeginDisabled(download_->state.cancel.load());
        if (ImGui::SmallButton("Stop##download")) download_->state.cancel = true;
        ImGui::EndDisabled();
        ImGui::TextDisabled("Downloading the speech model, once.");
        return;
    }
    if (hearing_) {
        const auto done = static_cast<float>(hearing_->progress.load());
        const bool stopping = hearing_->cancel.load();
        const std::string label = stopping ? std::string("Stopping...") : std::format("Hearing the words... {:.0f}%", done * 100.0f);
        ImGui::ProgressBar(done, ImVec2(wide * 0.7f, 0), label.c_str());
        ImGui::SameLine();
        ImGui::BeginDisabled(stopping);
        if (ImGui::SmallButton("Stop##hearing")) hearing_->cancel = true;
        ImGui::EndDisabled();
        ImGui::TextDisabled("On this computer; nothing is uploaded.");
        return;
    }

    const fs::path model = speechModelToUse(speechModel_);
    const bool canHear = editor::processorCanHear();
    if (words) {
        ImGui::TextDisabled("%d words.", static_cast<int>(words->size()));
        ImGui::SameLine();
        if (ImGui::SmallButton(editingWords_ ? "Done fixing" : "Fix words")) editingWords_ = !editingWords_;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Correct a name or a misheard word.");
        if (!model.empty() && canHear) {
            ImGui::SameLine();
            if (ImGui::SmallButton("Hear again")) startHearing();
        }
    } else if (!log.words.empty()) {
        ImGui::TextWrapped("The words were heard in another recording; hear this one's.");
    } else {
        ImGui::TextWrapped("Your words are heard on this computer by a speech model; nothing is uploaded.");
    }
    if (!canHear) {
        ImGui::TextWrapped("This computer's processor is too old for the speech model (it needs AVX2). Import subtitles made elsewhere instead.");
    } else if (model.empty()) {
        const editor::SpeechModelInfo info = editor::defaultSpeechModel();
        if (ImGui::Button(std::format("Download the speech model ({:.0f} MB)", static_cast<double>(info.bytes) / 1e6).c_str())) {
            download_ = std::make_unique<Download>();
            Download* job = download_.get();
            job->state.total = info.bytes;
            job->worker = std::thread([job] {
                job->error = downloadSpeechModel(job->state);
                job->done = true;
            });
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Once, from huggingface.co (whisper.cpp's English model). Kept for every project.");
    } else if (!words) {
        if (ImGui::Button("Hear the words")) startHearing();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("About a minute for every few minutes of talking.");
    }
    if (canHear && ImGui::SmallButton("Choose a model file...")) {
        pickFiles(PickKind::SpeechModel, false, [this](const std::vector<fs::path>& files) {
            if (files.empty()) return;
            if (!editor::looksLikeSpeechModel(files.front())) {
                status(pathToUtf8(files.front().filename()) + " is not a whisper.cpp speech model (ggml-*.bin).", true);
                return;
            }
            speechModel_ = files.front();
            rememberPreferences();
            status("Using the speech model " + pathToUtf8(speechModel_.filename()) + ".");
        });
    }
    if (canHear && ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", speechModel_.empty() ? "Any whisper.cpp model: larger ones hear better and take longer.\nOther languages need a model without .en."
                                                     : ("Using " + pathToUtf8(speechModel_)).c_str());
    }
    if (canHear) ImGui::SameLine();
    if (ImGui::SmallButton("Import subtitles...")) {
        pickFiles(PickKind::Subtitles, false, [this](const std::vector<fs::path>& files) {
            if (files.empty()) return;
            std::vector<CaptionWord> read;
            if (const std::string error = readSubtitleWords(files.front(), read); !error.empty()) {
                status("Could not read the subtitles: " + error, true);
                return;
            }
            DevLog next = session_.project().devlog;
            next.words = std::move(read);
            next.wordsFrom = devlogRecordingFile(session_.project());
            next.captions = true;
            const std::size_t count = next.words.size();
            changeDevLog(next, false);
            status(std::format("{} words from {}. Captions are on.", count, pathToUtf8(files.front().filename())));
        });
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Subtitles you already have (.srt or .vtt), timed to the recording.");
    if (!speechModel_.empty() && canHear) {
        ImGui::SameLine();
        if (ImGui::SmallButton("Use the downloaded model")) {
            speechModel_.clear();
            rememberPreferences();
        }
    }

    if (words && editingWords_) wordEditor(log);
}

void Editor::wordEditor(DevLog& log) {
    const std::vector<CaptionPhrase> phrases = captionPhrases(log.words);
    // The fields hold the phrases' words; made again when the words change elsewhere.
    std::uint64_t print = log.words.size();
    for (const CaptionWord& word : log.words) print = print * 1099511628211ull ^ std::hash<std::string>{}(word.text) ^ static_cast<std::uint64_t>(word.in.ticks());
    if (print != phraseTextsFor_ || phraseTexts_.size() != phrases.size()) {
        phraseTexts_.clear();
        for (const CaptionPhrase& phrase : phrases) {
            std::string text;
            for (std::size_t i = phrase.first; i <= phrase.last; ++i) text += (i > phrase.first ? " " : "") + log.words[i].text;
            phraseTexts_.push_back(std::move(text));
        }
        phraseTextsFor_ = print;
    }
    const fs::path recording = devlogRecordingFile(session_.project());
    const Cut& cut = session_.cut();
    const Rate rate = session_.project().frameRate;
    ImGui::BeginChild("words", ImVec2(0, ImGui::GetTextLineHeightWithSpacing() * 12.0f), ImGuiChildFlags_Borders);
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(phrases.size()));
    while (clipper.Step()) {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
            const CaptionPhrase& phrase = phrases[static_cast<std::size_t>(row)];
            ImGui::PushID(row);
            // The time in the recording; clicking it plays the phrase where it is in the video.
            std::optional<std::int64_t> frame;
            for (const AudioClip& clip : cut.audioClips) {
                const Time in = log.words[phrase.first].in;
                if (clip.file != recording || in < clip.sourceIn || in >= clip.sourceIn + rate.timeOf(clip.durationFrames)) continue;
                frame = clip.timelineFrame + rate.indexAt(in - clip.sourceIn);
                break;
            }
            ImGui::BeginDisabled(!frame);
            if (ImGui::SmallButton(clock(log.words[phrase.first].in).c_str()) && frame) seek(*frame);
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                ImGui::SetTooltip("%s", frame ? "Go to these words in the video." : "These words were cut with a long pause.");
            }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(-1.0f);
            ImGui::InputText("##phrase", &phraseTexts_[static_cast<std::size_t>(row)]);
            if (ImGui::IsItemDeactivatedAfterEdit()) {
                // The phrase's words again: the same count keeps every word's time;
                // a different count shares the phrase's time out by length.
                std::vector<std::string> typed;
                std::istringstream split(phraseTexts_[static_cast<std::size_t>(row)]);
                for (std::string word; split >> word;) typed.push_back(word);
                const std::size_t had = phrase.last - phrase.first + 1;
                std::vector<CaptionWord> replaced;
                if (typed.size() == had) {
                    for (std::size_t i = 0; i < had; ++i) replaced.push_back({typed[i], log.words[phrase.first + i].in, log.words[phrase.first + i].out});
                } else if (!typed.empty()) {
                    const Time from = log.words[phrase.first].in, to = std::max(from, log.words[phrase.last].out);
                    double letters = 0.0;
                    for (const std::string& word : typed) letters += static_cast<double>(word.size()) + 1.0;
                    double at = 0.0;
                    for (const std::string& word : typed) {
                        const double share = (to - from).seconds() * (static_cast<double>(word.size()) + 1.0) / letters;
                        replaced.push_back({word, from + Time::fromSecondsRounded(at), from + Time::fromSecondsRounded(at + share)});
                        at += share;
                    }
                }
                DevLog changed = log;
                changed.words.erase(changed.words.begin() + static_cast<std::ptrdiff_t>(phrase.first),
                                    changed.words.begin() + static_cast<std::ptrdiff_t>(phrase.last + 1));
                changed.words.insert(changed.words.begin() + static_cast<std::ptrdiff_t>(phrase.first), replaced.begin(), replaced.end());
                // Captions are drawn from the words as they are: no need to build the dev log again.
                if (session_.setDevLog(changed, false)) log = changed;
                else status("That change to the words could not be made.", true);
            }
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
}

void Editor::devlogPanel() {
    ImGui::Begin("Dev log");
    devlogSetup();
    ImGui::End();
}

}  // namespace tbr
