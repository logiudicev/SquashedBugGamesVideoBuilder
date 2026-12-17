#include "core/Captions.hpp"
#include "core/Project.hpp"
#include "editor/DevLogEditor.hpp"
#include "editor/Transcriber.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>

using namespace tbr;
using namespace tbr::editor;
using Catch::Matchers::ContainsSubstring;
namespace fs = std::filesystem;

namespace {

Time sec(double s) { return Time::fromSecondsRounded(s); }

/// Words from "text@start-end ..." for short tests.
std::vector<CaptionWord> wordsOf(const std::vector<std::tuple<const char*, double, double>>& list) {
    std::vector<CaptionWord> words;
    for (const auto& [text, in, out] : list) words.push_back({text, sec(in), sec(out)});
    return words;
}

/// A long talk: a word every 0.3 s, sentences of 9 words, a 1.5 s pause after each.
std::vector<CaptionWord> talk(double seconds) {
    std::vector<CaptionWord> words;
    double t = 0.5;
    int n = 0;
    while (t < seconds - 1.0) {
        ++n;
        const bool last = n % 9 == 0;
        words.push_back({std::string("word") + std::to_string(n) + (last ? "." : ""), sec(t), sec(t + 0.25)});
        t += last ? 1.8 : 0.3;
    }
    return words;
}

/// A voice: talking (-20 dB) except in the pauses (-62 dB), every 10 ms.
VoiceLevels voice(double seconds, const std::vector<std::pair<double, double>>& pauses) {
    VoiceLevels levels;
    const auto n = static_cast<std::size_t>(std::llround(seconds / VoiceLevels::kStep));
    for (std::size_t i = 0; i < n; ++i) {
        const double t = static_cast<double>(i) * VoiceLevels::kStep;
        const bool quiet = std::any_of(pauses.begin(), pauses.end(), [&](const auto& p) { return t >= p.first && t < p.second; });
        levels.db.push_back(static_cast<float>((quiet ? -62.0 : -20.0) + 2.0 * std::sin(static_cast<double>(i) * 0.37)));
    }
    return levels;
}

fs::path scratch(const char* name, const std::string& contents) {
    const fs::path file = fs::temp_directory_path() / name;
    std::ofstream(file, std::ios::binary) << contents;
    return file;
}

}  // namespace

TEST_CASE("caption phrases are short, in order, and break at sentences and pauses", "[captions]") {
    const auto words = wordsOf({{"Hey", 0.3, 0.6}, {"everyone,", 0.6, 1.3}, {"welcome", 1.4, 1.6}, {"back.", 1.6, 2.6},
                                {"This", 3.4, 3.6}, {"week", 3.6, 3.9}, {"I", 3.9, 4.1}, {"rebuilt", 4.1, 4.5}, {"the", 4.5, 4.7},
                                {"combat", 4.7, 5.1}, {"system", 5.1, 5.6}, {"from", 5.6, 5.8}, {"scratch", 5.8, 6.0},
                                {"after", 7.5, 7.8}, {"a", 7.8, 7.9}, {"pause", 7.9, 8.3}});
    const std::vector<CaptionPhrase> phrases = captionPhrases(words);
    REQUIRE(!phrases.empty());
    // Every word is in exactly one phrase, in order.
    std::size_t next = 0;
    for (const CaptionPhrase& phrase : phrases) {
        CHECK(phrase.first == next);
        CHECK(phrase.last >= phrase.first);
        CHECK(phrase.last - phrase.first + 1 <= 6);
        std::size_t letters = 0;
        for (std::size_t i = phrase.first; i <= phrase.last; ++i) letters += words[i].text.size() + 1;
        CHECK(letters <= 31);
        next = phrase.last + 1;
    }
    CHECK(next == words.size());
    // "back." ends a sentence: "This" starts a new phrase. So does the word after the pause.
    const auto startsPhrase = [&](std::size_t word) {
        return std::any_of(phrases.begin(), phrases.end(), [&](const CaptionPhrase& p) { return p.first == word; });
    };
    CHECK(startsPhrase(4));
    CHECK(startsPhrase(13));
    // On screen: never over the next phrase, never before the words.
    for (std::size_t p = 0; p < phrases.size(); ++p) {
        CHECK(phrases[p].in <= words[phrases[p].first].in);
        CHECK(phrases[p].out >= words[phrases[p].last].out);
        if (p + 1 < phrases.size()) CHECK(phrases[p].out <= phrases[p + 1].in);
    }
}

TEST_CASE("the word picked out is the one being said, and nothing shows in long pauses", "[captions]") {
    const std::vector<CaptionWord> words = talk(60.0);
    const std::vector<CaptionPhrase> phrases = captionPhrases(words);
    for (std::size_t i = 0; i < words.size(); ++i) {
        const Time mid = words[i].in + Time{(words[i].out - words[i].in).ticks() / 2};
        const auto moment = captionAt(words, phrases, mid);
        REQUIRE(moment);
        CHECK(moment->word == i);
        CHECK(phrases[moment->phrase].first <= i);
        CHECK(phrases[moment->phrase].last >= i);
    }
    // A sentence's last word stays a little, then the pause is clear.
    const std::size_t lastOfFirst = 8;
    REQUIRE(words[lastOfFirst].text.ends_with("."));
    CHECK(captionAt(words, phrases, words[lastOfFirst].out + sec(0.3)));
    CHECK(!captionAt(words, phrases, words[lastOfFirst].out + sec(1.0)));
    CHECK(!captionAt(words, phrases, sec(0.1)));
    CHECK(!captionAt(words, phrases, words.back().out + sec(5)));
    CHECK(!captionAt({}, {}, sec(1)));
}

TEST_CASE("captions follow the voice through the dev log's cuts", "[captions][devlog]") {
    DevLog log;
    log.recording = "rec";
    log.captions = true;
    log.episode = "Devlog #4";
    log.chapters = {{"Intro", Time{}}, {"Bosses", sec(31.0)}};
    // Long pauses get cut; the words sit in the talking parts.
    const std::vector<std::pair<double, double>> pauses{{10.0, 12.6}, {30.0, 32.0}, {45.0, 48.0}};
    log.words = talk(70.0);
    std::erase_if(log.words, [&](const CaptionWord& w) {
        return std::any_of(pauses.begin(), pauses.end(), [&](const auto& p) { return w.out > sec(p.first) && w.in < sec(p.second); });
    });
    DevLogOptions options;
    options.frameRate = rates::fps60;
    options.recordingFile = "/r/talk.mp4";
    log.wordsFrom = options.recordingFile;
    const VoiceLevels levels = voice(70.0, pauses);
    const DevLogResult result = devlogEdit(log, levels, {"rec", nullptr, {}}, {}, options);
    REQUIRE(result.error.empty());
    const Cut& cut = result.cut;
    const auto captions = std::find_if(cut.overlays.begin(), cut.overlays.end(), [](const Overlay& o) { return o.kind == OverlayKind::Captions; });
    REQUIRE(captions != cut.overlays.end());
    CHECK(captions->timelineFrame == 0);
    CHECK(captions->endFrame() == cut.bodyFrames());
    // The lower third moves up out of the captions' way.
    const auto name = std::find_if(cut.overlays.begin(), cut.overlays.end(), [](const Overlay& o) { return o.kind == OverlayKind::MoveName; });
    REQUIRE(name != cut.overlays.end());
    CHECK(name->anchor == Anchor::TopLeft);

    // At every frame where the voice plays, the word picked out is the word said there.
    const std::vector<CaptionPhrase> phrases = captionPhrases(log.words);
    int checked = 0, silent = 0;
    for (std::int64_t frame = 0; frame < cut.bodyFrames(); ++frame) {
        const auto heard = recordingTimeAt(cut, options.recordingFile, rates::fps60, frame);
        if (!heard) {
            ++silent;
            continue;
        }
        for (std::size_t i = 0; i < log.words.size(); ++i) {
            if (*heard >= log.words[i].in && *heard < log.words[i].out) {
                const auto moment = captionAt(log.words, phrases, *heard);
                REQUIRE(moment);
                CHECK(moment->word == i);
                ++checked;
            }
        }
    }
    CHECK(checked > 1000);
    CHECK(silent > 0);  // the title and chapter cards have no voice and no captions
    // Another recording's words caption nothing.
    CHECK(!recordingTimeAt(cut, "/r/other.mp4", rates::fps60, cut.bodyFrames() / 2));

    // Captions on without words: no overlay, and a note says what to do.
    DevLog bare = log;
    bare.words.clear();
    const DevLogResult without = devlogEdit(bare, levels, {"rec", nullptr, {}}, {}, options);
    CHECK(std::none_of(without.cut.overlays.begin(), without.cut.overlays.end(), [](const Overlay& o) { return o.kind == OverlayKind::Captions; }));
    CHECK(std::any_of(without.notes.begin(), without.notes.end(), [](const std::string& n) { return n.find("Hear the words") != std::string::npos; }));
    // Words heard in another recording are not used.
    DevLog stale = log;
    stale.wordsFrom = "/r/older-take.mp4";
    const DevLogResult old = devlogEdit(stale, levels, {"rec", nullptr, {}}, {}, options);
    CHECK(std::none_of(old.cut.overlays.begin(), old.cut.overlays.end(), [](const Overlay& o) { return o.kind == OverlayKind::Captions; }));
    // Captions off: none, and the lower third stays at the bottom.
    DevLog off = log;
    off.captions = false;
    const DevLogResult plain = devlogEdit(off, levels, {"rec", nullptr, {}}, {}, options);
    CHECK(std::none_of(plain.cut.overlays.begin(), plain.cut.overlays.end(), [](const Overlay& o) { return o.kind == OverlayKind::Captions; }));
    for (const Overlay& o : plain.cut.overlays) {
        if (o.kind == OverlayKind::MoveName) CHECK(o.anchor == Anchor::BottomLeft);
    }
}

TEST_CASE("the words to caption with are the recording's own", "[captions]") {
    Project project;
    ProjectSource a, b;
    a.id = "a";
    a.file = "/r/a.mp4";
    b.id = "b";
    b.file = "/r/b.mp4";
    project.sources = {a, b};
    CHECK(devlogRecordingFile(project) == fs::path("/r/a.mp4"));  // the first, when none is chosen
    project.devlog.recording = "b";
    CHECK(devlogRecordingFile(project) == fs::path("/r/b.mp4"));
    CHECK(devlogCaptionWords(project) == nullptr);
    project.devlog.words = wordsOf({{"hello", 1.0, 1.4}});
    CHECK(devlogCaptionWords(project) != nullptr);  // nothing says where they came from
    project.devlog.wordsFrom = "/r/b.mp4";
    CHECK(devlogCaptionWords(project) != nullptr);
    project.devlog.wordsFrom = "/r/a.mp4";
    CHECK(devlogCaptionWords(project) == nullptr);
}

TEST_CASE("subtitles from elsewhere become caption words", "[captions]") {
    SECTION("SRT with a byte order mark, Windows line ends, tags and hours") {
        const fs::path file = scratch("tbr_test.srt",
                                      "\xEF\xBB\xBF" "1\r\n00:00:01,000 --> 00:00:02,000\r\nHello <i>there</i>\r\n\r\n"
                                      "2\r\n00:00:03,500 --> 00:00:05,500\r\nThis is\r\na test.\r\n\r\n"
                                      "3\r\n01:00:00,000 --> 01:00:01,000\r\n[MUSIC]\r\n");
        std::vector<CaptionWord> words;
        REQUIRE(readSubtitleWords(file, words).empty());
        REQUIRE(words.size() == 6);
        CHECK(words[0].text == "Hello");
        CHECK(words[1].text == "there");
        CHECK(words[0].in == sec(1.0));
        CHECK(words[1].out <= sec(2.0));
        CHECK(words[2].in == sec(3.5));
        CHECK(words[5].text == "test.");
        CHECK(words[5].out <= sec(5.5));
        CHECK(words[5].in > words[4].in);
        // Longer words take longer.
        CHECK((words[5].out - words[5].in) > (words[3].out - words[3].in));
        fs::remove(file);
    }
    SECTION("WebVTT with a header, cue settings and short times") {
        const fs::path file = scratch("tbr_test.vtt",
                                      "WEBVTT\n\nNOTE made elsewhere\n\n00:01.000 --> 00:02.500 align:start position:10%\n<v Dev>Boss fight</v>\n\n"
                                      "intro\n00:04.000 --> 00:05.000\nnext\n");
        std::vector<CaptionWord> words;
        REQUIRE(readSubtitleWords(file, words).empty());
        REQUIRE(words.size() == 3);
        CHECK(words[0].text == "Boss");
        CHECK(words[1].text == "fight");
        CHECK(words[2].text == "next");
        CHECK(words[2].in == sec(4.0));
        fs::remove(file);
    }
    SECTION("files that are not subtitles say so") {
        std::vector<CaptionWord> words;
        CHECK_THAT(readSubtitleWords("/no/such/file.srt", words), ContainsSubstring("could not open"));
        const fs::path empty = scratch("tbr_empty.srt", "just some text\nwith no times\n");
        CHECK_THAT(readSubtitleWords(empty, words), ContainsSubstring("no words"));
        const fs::path bad = scratch("tbr_bad.srt", "1\nsoon --> later\nhi\n");
        CHECK_THAT(readSubtitleWords(bad, words), ContainsSubstring("could not be read"));
        fs::remove(empty);
        fs::remove(bad);
    }
}

TEST_CASE("what the model hears is tidied", "[captions]") {
    const std::vector<CaptionWord> tidy = tidyCaptionWords(wordsOf({{" Hello", 1.0, 1.2}, {",", 1.2, 1.25}, {" [MUSIC]", 1.3, 2.0},
                                                                     {"(laughs)", 2.0, 2.5}, {" world", 2.6, 2.4}, {".", 2.6, 2.7}, {"  ", 3.0, 3.1}}));
    REQUIRE(tidy.size() == 2);
    CHECK(tidy[0].text == "Hello,");
    CHECK(tidy[0].out == sec(1.25));
    CHECK(tidy[1].text == "world.");
    CHECK(tidy[1].in <= tidy[1].out);
}

TEST_CASE("word times are pulled to the voice", "[captions]") {
    // 16 kHz: a tone where each word is said, near silence between.
    const std::vector<std::pair<double, double>> said{{0.50, 0.90}, {0.95, 1.40}, {3.00, 3.50}, {3.55, 4.20}};
    std::vector<float> samples(16000 * 6);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        const double t = static_cast<double>(i) / 16000.0;
        const bool on = std::any_of(said.begin(), said.end(), [&](const auto& s) { return t >= s.first && t < s.second; });
        samples[i] = static_cast<float>((on ? 0.3 : 0.0005) * std::sin(t * 2.0 * 3.14159265 * 220.0));
    }
    // As the model gives them: the second word runs on into the pause, the third starts late.
    std::vector<CaptionWord> words = wordsOf({{"one", 0.50, 0.95}, {"two.", 0.95, 3.10}, {"three", 3.10, 3.55}, {"four.", 3.55, 4.80}});
    fitWordsToSpeech(words, samples);
    const auto near = [](Time a, double b) { return std::abs(a.seconds() - b) <= 0.07; };
    CHECK(near(words[0].in, 0.50));
    CHECK(near(words[1].out, 1.40));
    CHECK(near(words[2].in, 3.00));
    CHECK(near(words[3].out, 4.20));
    for (const CaptionWord& word : words) CHECK(word.out >= word.in);
    // A recording with no clear voice keeps the times as they were.
    std::vector<float> hiss(16000 * 3);
    for (std::size_t i = 0; i < hiss.size(); ++i) hiss[i] = static_cast<float>(0.1 * std::sin(static_cast<double>(i) * 0.7));
    std::vector<CaptionWord> kept = wordsOf({{"a", 0.5, 2.0}});
    fitWordsToSpeech(kept, hiss);
    CHECK(kept[0].out == sec(2.0));
}

TEST_CASE("the speech model must be a whole model file", "[captions]") {
    CHECK(!looksLikeSpeechModel("/no/such/model.bin"));
    const fs::path small = scratch("tbr_tiny_model.bin", "lmgg and not much else");
    CHECK(!looksLikeSpeechModel(small));
    const Transcript heard = transcribe("/no/such/recording.mp4", small);
    CHECK_THAT(heard.error, ContainsSubstring("missing or incomplete"));
    fs::remove(small);
    const SpeechModelInfo model = defaultSpeechModel();
    CHECK(std::string(model.url).starts_with("https://"));
    CHECK(std::string(model.url).ends_with(model.fileName));
}

TEST_CASE("caption words survive saving and are checked", "[captions][project]") {
    Project project;
    project.mode = ProjectMode::DevLog;
    ProjectSource rec;
    rec.id = "rec";
    rec.file = "/r/talk.mp4";
    project.sources = {rec};
    project.devlog.recording = "rec";
    project.devlog.captions = true;
    project.devlog.words = wordsOf({{"Hello,", 0.25, 0.6}, {"\"quoted\"", 0.7, 1.0}, {"world.", 1.0, 1.5}});
    project.devlog.wordsFrom = "/r/talk.mp4";
    Cut cut;
    cut.id = "main";
    cut.name = "Main";
    project.cuts.push_back(cut);
    REQUIRE(validateProject(project).empty());
    const std::string json = projectToJson(project, fs::path("/r"));
    CHECK_THAT(json, ContainsSubstring("\"words_from\": \"talk.mp4\""));
    const ProjectLoadResult loaded = parseProject(json, fs::path("/r"));
    REQUIRE(loaded.ok());
    CHECK(loaded.project->devlog.words == project.devlog.words);
    CHECK(loaded.project->devlog.wordsFrom == project.devlog.wordsFrom);

    Project broken = project;
    std::swap(broken.devlog.words[0], broken.devlog.words[2]);
    CHECK_THAT(validateProject(broken), ContainsSubstring("starts before"));
    broken = project;
    broken.devlog.words[1].out = sec(0.1);
    CHECK_THAT(validateProject(broken), ContainsSubstring("ends before"));
    // A word written wrongly in the file names the place.
    std::string bad = json;
    const std::size_t at = bad.find("\"Hello,\"");
    REQUIRE(at != std::string::npos);
    bad.replace(at, 8, "42");
    const ProjectLoadResult wrong = parseProject(bad, fs::path("/r"));
    REQUIRE(!wrong.ok());
    CHECK_THAT(wrong.error, ContainsSubstring("words"));
}
