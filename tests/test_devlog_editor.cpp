#include "core/Project.hpp"
#include "editor/DevLogEditor.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cmath>

using namespace tbr;
using namespace tbr::editor;
using Catch::Matchers::ContainsSubstring;
namespace fs = std::filesystem;

namespace {

ProjectSource source(const char* id, const char* file) {
    ProjectSource s;
    s.id = id;
    s.file = file;
    return s;
}

Time sec(double s) { return Time::fromSecondsRounded(s); }

/// A voice: talking (-20 dB) everywhere except in the given pauses (-62 dB).
VoiceLevels voice(double seconds, const std::vector<std::pair<double, double>>& pauses) {
    VoiceLevels levels;
    const auto n = static_cast<std::size_t>(std::llround(seconds / VoiceLevels::kStep));
    for (std::size_t i = 0; i < n; ++i) {
        const double t = static_cast<double>(i) * VoiceLevels::kStep;
        const bool quiet = std::any_of(pauses.begin(), pauses.end(), [&](const auto& p) { return t >= p.first && t < p.second; });
        // A little wobble, as a real voice and room have.
        levels.db.push_back(static_cast<float>((quiet ? -62.0 : -20.0) + 2.0 * std::sin(static_cast<double>(i) * 0.37)));
    }
    return levels;
}

/// Gameplay with one lively stretch every twenty seconds.
analysis::FootageAnalysis gameplay(double seconds) {
    analysis::FootageAnalysis footage;
    const auto n = static_cast<std::size_t>(seconds * 4);
    for (std::size_t i = 0; i < n; ++i) {
        analysis::FootageWindow w;
        w.intensity = (i / 20) % 4 == 1 ? 0.9f : 0.2f;
        w.motion = w.intensity;
        footage.windows.push_back(w);
    }
    return footage;
}

DevLog everythingOff() {
    DevLog log;
    log.recording = "rec";
    log.hook = false;
    log.titleCard = false;
    log.trimSilences = false;
    log.zoomPunches = false;
    log.useCutaways = false;
    log.musicBed = false;
    log.chapterCards = false;
    log.progressBar = false;
    log.episodeLowerThird = false;
    return log;
}

DevLogOptions options() {
    DevLogOptions o;
    o.frameRate = rates::fps60;
    o.recordingFile = "/recordings/devlog12.mp4";
    return o;
}

const AutoEditSource kRecording{"rec", nullptr, {}};

bool coveredByCard(const Cut& cut, std::int64_t frame) {
    return std::any_of(cut.overlays.begin(), cut.overlays.end(), [&](const Overlay& o) {
        return (o.kind == OverlayKind::ChapterCard || o.kind == OverlayKind::TitleCard) && frame >= o.timelineFrame && frame < o.endFrame();
    });
}

/// The voice clip playing at a timeline frame, if any.
const AudioClip* voiceAt(const Cut& cut, std::int64_t frame) {
    for (const AudioClip& clip : cut.audioClips) {
        if (frame >= clip.timelineFrame && frame < clip.endFrame()) return &clip;
    }
    return nullptr;
}

}  // namespace

TEST_CASE("pauses longer than the set length are cut and no word is clipped", "[devlog]") {
    // Words 0-5 s, a 2 s pause, words 7-10 s, a short pause, words 10.5-20 s.
    const VoiceLevels levels = voice(20.0, {{5.0, 7.0}, {10.0, 10.5}});
    const std::vector<TimeSpan> kept = findSpeech(levels, 0.8);
    REQUIRE(kept.size() == 2);
    // Every word is inside a kept stretch.
    for (std::size_t i = 0; i < levels.db.size(); ++i) {
        if (levels.db[i] < -40.0f) continue;
        const Time t = sec(static_cast<double>(i) * VoiceLevels::kStep);
        CHECK(std::any_of(kept.begin(), kept.end(), [&](const TimeSpan& s) { return t >= s.in && t < s.out; }));
    }
    // What remains of the long pause is shorter than the set length...
    const double left = (kept[0].out - sec(5.0)).seconds() + (sec(7.0) - kept[1].in).seconds();
    CHECK(left > 0.1);
    CHECK(left < 0.8);
    // ...and the short pause stays as it was.
    CHECK(kept[1].in < sec(10.0));
    CHECK(kept[1].out == sec(20.0));

    // A longer setting keeps the 2 s pause too.
    CHECK(findSpeech(levels, 2.5).size() == 1);
}

TEST_CASE("a recording without clear pauses is kept whole", "[devlog]") {
    VoiceLevels flat;
    flat.db.assign(1000, -30.0f);
    const std::vector<TimeSpan> kept = findSpeech(flat, 0.8);
    REQUIRE(kept.size() == 1);
    CHECK(kept[0].in == Time{});
    CHECK(kept[0].out == sec(10.0));
}

TEST_CASE("chapters are proposed at long pauses, well apart", "[devlog]") {
    const VoiceLevels levels = voice(200.0, {{30.0, 31.5}, {61.0, 63.0}, {70.0, 71.5}, {130.0, 133.0}});
    const std::vector<DevLogChapter> chapters = suggestChapters(levels);
    REQUIRE(chapters.size() == 2);
    // The first 45 s have none; of the two pauses near a minute the longer wins.
    CHECK(chapters[0].at > sec(61.0));
    CHECK(chapters[0].at < sec(63.0));
    CHECK(chapters[1].at > sec(130.0));
    CHECK(chapters[1].at < sec(133.0));
    CHECK(chapters[0].title == "Part 2");
}

TEST_CASE("with every option off the dev log is the recording as it was", "[devlog]") {
    const VoiceLevels levels = voice(30.0, {{5.0, 8.0}});
    const DevLogResult result = devlogEdit(everythingOff(), levels, kRecording, {}, options());
    REQUIRE(result.error.empty());
    REQUIRE(result.cut.clips.size() == 1);
    const Clip& clip = result.cut.clips[0];
    CHECK(clip.source == "rec");
    CHECK(clip.sourceIn == Time{});
    CHECK(clip.timelineFrame == 0);
    CHECK(clip.durationFrames == 1800);
    CHECK(clip.speed == 1.0);
    CHECK(clip.framing.empty());
    REQUIRE(result.cut.audioClips.size() == 1);
    const AudioClip& sound = result.cut.audioClips[0];
    CHECK(sound.file == fs::path("/recordings/devlog12.mp4"));
    CHECK(sound.sourceIn == Time{});
    CHECK(sound.timelineFrame == 0);
    CHECK(sound.durationFrames == 1800);
    CHECK(sound.gainDb == 0.0);
    CHECK(result.cut.overlays.empty());

    // Turning chapter cards back on adds only the cards.
    DevLog cards = everythingOff();
    cards.chapterCards = true;
    cards.chapters = {{"Combat", sec(5.0)}};
    const DevLogResult withCards = devlogEdit(cards, levels, kRecording, {}, options());
    REQUIRE(withCards.error.empty());
    REQUIRE(withCards.cut.overlays.size() == 1);
    CHECK(withCards.cut.overlays[0].kind == OverlayKind::ChapterCard);
    CHECK(withCards.cut.overlays[0].text == "Combat");
    CHECK(withCards.cut.overlays[0].durationFrames == 105);  // 1.75 s
    // The voice still covers the whole recording, in two parts around the card.
    double heard = 0;
    for (const AudioClip& part : withCards.cut.audioClips) heard += static_cast<double>(part.durationFrames) / 60.0;
    CHECK(heard == 30.0);
}

TEST_CASE("a dev log opens on the hook, then the title card, then the recording from its start", "[devlog]") {
    DevLog log;
    log.recording = "rec";
    log.episode = "Devlog #12";
    log.useCutaways = false;
    const VoiceLevels levels = voice(120.0, {{20.0, 23.0}, {50.0, 52.0}, {90.0, 94.0}});
    const DevLogResult result = devlogEdit(log, levels, kRecording, {}, options());
    REQUIRE(result.error.empty());
    const double hook = result.hook.length().seconds();
    CHECK(hook >= 3.0);
    CHECK(hook <= 5.1);
    const Clip& first = result.cut.clips.front();
    CHECK(first.timelineFrame == 0);
    CHECK(first.sourceIn == result.hook.in);
    const auto title = std::find_if(result.cut.overlays.begin(), result.cut.overlays.end(),
                                    [](const Overlay& o) { return o.kind == OverlayKind::TitleCard; });
    REQUIRE(title != result.cut.overlays.end());
    CHECK(title->text == "Devlog #12");
    CHECK(title->timelineFrame == std::llround(hook * 60.0));
    CHECK(title->durationFrames == 120);
    // After the title, the recording plays from its start.
    const AudioClip* afterTitle = voiceAt(result.cut, title->endFrame());
    REQUIRE(afterTitle);
    CHECK(afterTitle->sourceIn == Time{});
    // The episode's name appears as a lower third, and the bar runs under the body.
    CHECK(std::any_of(result.cut.overlays.begin(), result.cut.overlays.end(),
                      [](const Overlay& o) { return o.kind == OverlayKind::MoveName && o.text == "Devlog #12"; }));
    CHECK(std::any_of(result.cut.overlays.begin(), result.cut.overlays.end(),
                      [](const Overlay& o) { return o.kind == OverlayKind::ProgressBar; }));
    CHECK(result.cut.chapters.front().frame == 0);
    CHECK(result.cut.chapters.front().title == "Intro");
}

TEST_CASE("the picture stays in step with the voice through every cut, zoom and cut-away", "[devlog]") {
    DevLog log;
    log.recording = "rec";
    log.episode = "Devlog #3";
    log.chapters = {{"Intro", Time{}}, {"Quick news", sec(3.0)}, {"New enemies", sec(61.0)}, {"Bosses", sec(150.0)}};
    const VoiceLevels levels = voice(240.0, {{12.0, 14.0}, {33.0, 34.5}, {60.0, 62.5}, {100.0, 101.0}, {149.0, 152.0}, {200.0, 205.0}});
    const analysis::FootageAnalysis footage = gameplay(300.0);
    const std::vector<AutoEditSource> cutaways{{"game", &footage, {}}};
    const DevLogResult result = devlogEdit(log, levels, kRecording, cutaways, options());
    REQUIRE(result.error.empty());
    const Cut& cut = result.cut;

    // Clips the editor made are marked so, to be made again when settings change.
    for (const Clip& clip : cut.clips) CHECK(clip.id.starts_with("auto"));
    // The clips run end to end with no gaps.
    for (std::size_t i = 1; i < cut.clips.size(); ++i) CHECK(cut.clips[i].timelineFrame == cut.clips[i - 1].endFrame());
    std::int64_t lastPunch = -100000;
    int punches = 0, cutaways_ = 0;
    for (const Clip& clip : cut.clips) {
        CHECK(clip.gameAudioMuted);
        if (clip.source == "rec" && clip.speed == 1.0 && !coveredByCard(cut, clip.timelineFrame)) {
            // The voice playing here comes from the same moment of the recording.
            const AudioClip* sound = voiceAt(cut, clip.timelineFrame);
            REQUIRE(sound);
            CHECK(clip.sourceIn == sound->sourceIn + rates::fps60.timeOf(clip.timelineFrame - sound->timelineFrame));
            CHECK(clip.endFrame() <= sound->endFrame());
        }
        if (clip.source == "game") {
            ++cutaways_;
            CHECK(!clip.framing.count("16:9"));
            if (coveredByCard(cut, clip.timelineFrame)) continue;
            // The voice carries on under a cut-away.
            CHECK(voiceAt(cut, clip.timelineFrame) != nullptr);
            CHECK(clip.durationFrames >= 150);
            CHECK(clip.durationFrames <= 300);
        }
        if (clip.framing.count("16:9") && clip.framing.at("16:9").zoom > 1.0) {
            const double zoom = clip.framing.at("16:9").zoom;
            CHECK(zoom >= 1.10);
            CHECK(zoom <= 1.15);
            CHECK(clip.source == "rec");
            CHECK_FALSE(coveredByCard(cut, clip.timelineFrame));
            // A zoom split in two counts once: only a new start is a new punch.
            if (clip.timelineFrame != lastPunch) {
                const bool continues = std::any_of(cut.clips.begin(), cut.clips.end(), [&](const Clip& c) {
                    return c.endFrame() == clip.timelineFrame && c.framing.count("16:9") && c.framing.at("16:9").zoom == zoom;
                });
                if (!continues) {
                    CHECK(clip.timelineFrame - lastPunch >= 480);  // at most one every 8 s
                    lastPunch = clip.timelineFrame;
                    ++punches;
                }
            }
        }
    }
    CHECK(punches >= 5);
    CHECK(cutaways_ >= 3);

    // A card at each chapter but the first (which starts the body).
    int cards = 0;
    for (const Overlay& o : cut.overlays) cards += o.kind == OverlayKind::ChapterCard ? 1 : 0;
    CHECK(cards == 4);
    // Nothing else on screen while a card is up but the progress bar.
    for (const Overlay& o : cut.overlays) {
        if (o.kind == OverlayKind::ChapterCard || o.kind == OverlayKind::TitleCard || o.kind == OverlayKind::ProgressBar) continue;
        for (std::int64_t f = o.timelineFrame; f < o.endFrame(); ++f) CHECK_FALSE(coveredByCard(cut, f));
    }
    REQUIRE(cut.chapters.size() == 5);  // Intro (the hook) and the four
    CHECK(cut.chapters[1].title == "Intro");
    CHECK(cut.chapters[3].title == "New enemies");
    // Chapters moved to the pause where the speech comes back.
    REQUIRE(result.usedChapters.size() == 4);
    CHECK(result.usedChapters[2].at > sec(62.0));
    CHECK(result.usedChapters[2].at < sec(62.6));
    // The end card holds as set.
    CHECK(cut.endCard.durationFrames == 480);

    // It all makes a valid project.
    Project project;
    project.mode = ProjectMode::DevLog;
    project.devlog = log;
    project.sources = {source("rec", "/recordings/devlog12.mp4"), source("game", "/recordings/game.mp4")};
    project.cuts = {cut};
    project.cuts[0].id = "main";
    project.cuts[0].name = "Main";
    CHECK(validateProject(project).empty());
}

TEST_CASE("a ten-minute dev log builds", "[devlog]") {
    DevLog log;
    log.recording = "rec";
    log.episode = "Devlog #10";
    std::vector<std::pair<double, double>> pauses;
    // A short pause every 9 s and a long one every 27 s.
    int n = 0;
    for (double t = 7.0; t < 590.0; t += 9.0) pauses.push_back({t, t + (++n % 3 == 0 ? 2.0 : 0.5)});
    const VoiceLevels levels = voice(600.0, pauses);
    const analysis::FootageAnalysis footage = gameplay(400.0);
    const DevLogResult result = devlogEdit(log, levels, kRecording, {{"game", &footage, {}}}, options());
    REQUIRE(result.error.empty());
    CHECK(result.cut.chapters.size() >= 3);  // proposed at long pauses
    CHECK(std::any_of(result.notes.begin(), result.notes.end(), [](const std::string& note) { return note.starts_with("Pauses cut"); }));
    Project project;
    project.mode = ProjectMode::DevLog;
    project.devlog = log;
    project.sources = {source("rec", "/recordings/devlog12.mp4"), source("game", "/recordings/game.mp4")};
    project.cuts = {result.cut};
    project.cuts[0].id = "main";
    project.cuts[0].name = "Main";
    CHECK(validateProject(project).empty());
    const double minutes = static_cast<double>(result.cut.totalFrames()) / 60.0 / 60.0;
    CHECK(minutes > 8.0);
    CHECK(minutes < 10.5);
}

TEST_CASE("dev log settings and voice clips survive saving", "[devlog][project]") {
    Project project;
    project.mode = ProjectMode::DevLog;
    project.sources = {source("rec", "/r/a.mp4"), source("game", "/r/b.mp4")};
    project.devlog.recording = "rec";
    project.devlog.cutaways = {"game"};
    project.devlog.chapters = {{"Start", Time{}}, {"Bosses", sec(61.5)}};
    project.devlog.hookIn = sec(30);
    project.devlog.hookOut = sec(34);
    project.devlog.episode = "Devlog #12";
    project.devlog.trimSilences = false;
    project.devlog.silenceSeconds = 1.5;
    project.devlog.musicDuckDb = 22.0;
    project.devlog.titleCard = false;
    project.devlog.endCardSeconds = 12.0;
    Cut cut;
    cut.id = "main";
    cut.name = "Main";
    Clip clip;
    clip.id = "c1";
    clip.source = "rec";
    clip.durationFrames = 600;
    cut.clips.push_back(clip);
    AudioClip voiceClip;
    voiceClip.id = "v1";
    voiceClip.file = "/r/a.mp4";
    voiceClip.timelineFrame = 0;
    voiceClip.durationFrames = 600;
    voiceClip.sourceIn = sec(12.5);
    voiceClip.duckDb = 18.0;
    cut.audioClips.push_back(voiceClip);
    project.cuts.push_back(cut);
    REQUIRE(validateProject(project).empty());
    const ProjectLoadResult loaded = parseProject(projectToJson(project, fs::path("/")), fs::path("/"));
    REQUIRE(loaded.ok());
    const Project& back = *loaded.project;
    CHECK(back.devlog == project.devlog);
    CHECK(back.cuts[0].audioClips[0].sourceIn == sec(12.5));
    CHECK(back.cuts[0].audioClips[0].duckDb == 18.0);

    Project broken = project;
    broken.devlog.recording = "nope";
    CHECK_THAT(validateProject(broken), ContainsSubstring("devlog.recording"));
    broken = project;
    std::swap(broken.devlog.chapters[0], broken.devlog.chapters[1]);
    CHECK_THAT(validateProject(broken), ContainsSubstring("chapters"));
}

TEST_CASE("a dev log never cuts away to footage marked never use, nor to a still screen", "[devlog][marks]") {
    DevLog log;
    log.recording = "rec";
    const VoiceLevels levels = voice(240.0, {{12.0, 14.0}, {60.0, 62.5}, {149.0, 152.0}});
    analysis::FootageAnalysis footage = gameplay(300.0);
    // A menu from 100 s to 140 s; and the liveliest stretches up to 60 s are a spoiler.
    for (std::size_t i = 400; i < 560; ++i) footage.windows[i].usable = false;
    const std::vector<SourceMark> marks{{MarkKind::Never, Time{}, sec(60.0)}};
    const std::vector<AutoEditSource> cutaways{{"game", &footage, marks}};
    const DevLogResult result = devlogEdit(log, levels, kRecording, cutaways, options());
    REQUIRE(result.error.empty());
    int shown = 0;
    for (const Clip& clip : result.cut.clips) {
        if (clip.source != "game") continue;
        ++shown;
        const Time out = clip.sourceIn + rates::fps60.timeOf(clip.durationFrames);
        CHECK(clip.sourceIn >= sec(60.0));
        CHECK_FALSE((clip.sourceIn < sec(140.0) && sec(100.0) < out));
    }
    CHECK(shown > 0);
}
