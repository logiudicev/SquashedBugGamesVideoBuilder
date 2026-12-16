#include "core/Captions.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>

namespace tbr {

namespace {

constexpr double kPauseSeconds = 0.5;   ///< A gap this long starts a new phrase.
constexpr std::size_t kMaxWords = 6;
constexpr std::size_t kMaxLetters = 30;
constexpr double kHoldSeconds = 0.6;    ///< How long a phrase stays after its last word.
constexpr double kLeadSeconds = 0.08;   ///< How early a phrase comes up before its first word.

bool endsWith(const std::string& text, const char* marks) {
    if (text.empty()) return false;
    // Skip closing quotes and brackets: "done." and done.) both end a sentence.
    std::size_t i = text.size();
    while (i > 0 && (text[i - 1] == '"' || text[i - 1] == '\'' || text[i - 1] == ')')) --i;
    if (i == 0) return false;
    for (const char* m = marks; *m; ++m) {
        if (text[i - 1] == *m) return true;
    }
    return false;
}

std::string trim(const std::string& text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const auto last = text.find_last_not_of(" \t\r\n");
    return text.substr(first, last - first + 1);
}

}  // namespace

std::vector<CaptionPhrase> captionPhrases(const std::vector<CaptionWord>& words) {
    std::vector<CaptionPhrase> phrases;
    std::size_t letters = 0;
    for (std::size_t i = 0; i < words.size(); ++i) {
        bool fresh = phrases.empty();
        if (!fresh) {
            const CaptionPhrase& open = phrases.back();
            const CaptionWord& before = words[i - 1];
            const std::size_t count = i - open.first;
            fresh = endsWith(before.text, ".?!") || (words[i].in - before.out).seconds() >= kPauseSeconds ||
                    (count >= 3 && endsWith(before.text, ",;:")) || count >= kMaxWords ||
                    letters + 1 + words[i].text.size() > kMaxLetters;
        }
        if (fresh) {
            phrases.push_back({i, i, words[i].in, words[i].out});
            letters = words[i].text.size();
        } else {
            phrases.back().last = i;
            letters += 1 + words[i].text.size();
        }
    }
    // A phrase comes up a moment before its first word, but never while the
    // word before it is still being said; it stays a little after its last.
    const Time lead = Time::fromSecondsRounded(kLeadSeconds), hold = Time::fromSecondsRounded(kHoldSeconds);
    for (std::size_t p = 0; p < phrases.size(); ++p) {
        const Time first = words[phrases[p].first].in;
        const Time earliest = p > 0 ? std::min(first, words[phrases[p - 1].last].out) : Time{};
        phrases[p].in = std::max(earliest, first - lead);
    }
    for (std::size_t p = 0; p < phrases.size(); ++p) {
        CaptionPhrase& phrase = phrases[p];
        const Time last = std::max(words[phrase.last].out, phrase.in);
        phrase.out = last + hold;
        if (p + 1 < phrases.size()) phrase.out = std::max(phrase.in, std::min(phrase.out, phrases[p + 1].in));
    }
    return phrases;
}

std::optional<CaptionMoment> captionAt(const std::vector<CaptionWord>& words, const std::vector<CaptionPhrase>& phrases, Time recording) {
    // The last phrase that has come up by now.
    const auto after = std::upper_bound(phrases.begin(), phrases.end(), recording,
                                        [](Time t, const CaptionPhrase& phrase) { return t < phrase.in; });
    if (after == phrases.begin()) return std::nullopt;
    const CaptionPhrase& phrase = *(after - 1);
    if (recording >= phrase.out) return std::nullopt;
    CaptionMoment moment{static_cast<std::size_t>(after - 1 - phrases.begin()), phrase.first};
    for (std::size_t i = phrase.first; i <= phrase.last && i < words.size(); ++i) {
        if (words[i].in <= recording) moment.word = i;
    }
    return moment;
}

std::optional<Time> recordingTimeAt(const Cut& cut, const std::filesystem::path& recording, Rate rate, std::int64_t frame) {
    if (recording.empty()) return std::nullopt;
    for (const AudioClip& clip : cut.audioClips) {
        if (frame < clip.timelineFrame || frame >= clip.endFrame() || clip.file != recording) continue;
        return clip.sourceIn + rate.timeOf(frame - clip.timelineFrame);
    }
    return std::nullopt;
}

namespace {

/// "00:01:02,500" or "01:02.500" (hours optional, comma or point) to a time.
std::optional<Time> subtitleTime(const std::string& text) {
    int parts[3] = {0, 0, 0}, count = 0;
    std::size_t i = 0;
    double seconds = 0.0;
    for (;;) {
        std::size_t end = i;
        while (end < text.size() && text[end] >= '0' && text[end] <= '9') ++end;
        if (end == i) return std::nullopt;
        if (end < text.size() && text[end] == ':') {
            if (count == 2) return std::nullopt;
            parts[count++] = std::stoi(text.substr(i, end - i));
            i = end + 1;
            continue;
        }
        std::string last = text.substr(i);
        for (char& c : last) {
            if (c == ',') c = '.';
        }
        try {
            std::size_t used = 0;
            seconds = std::stod(last, &used);
            if (used != last.size()) return std::nullopt;
        } catch (...) {
            return std::nullopt;
        }
        break;
    }
    if (count == 0) return std::nullopt;
    const double hours = count == 2 ? parts[0] : 0, minutes = count == 2 ? parts[1] : parts[0];
    return Time::fromSecondsRounded(hours * 3600.0 + minutes * 60.0 + seconds);
}

std::string withoutTags(const std::string& line) {
    std::string out;
    bool inTag = false;
    for (char c : line) {
        if (c == '<') inTag = true;
        else if (c == '>') inTag = false;
        else if (!inTag) out += c;
    }
    return out;
}

}  // namespace

std::string readSubtitleWords(const std::filesystem::path& file, std::vector<CaptionWord>& words) {
    words.clear();
    std::ifstream in(file, std::ios::binary);
    if (!in) return "could not open " + file.filename().string();
    std::string line;
    std::optional<Time> cueIn, cueOut;
    std::vector<std::string> cueWords;
    const auto finish = [&] {
        if (cueIn && cueOut && *cueOut > *cueIn && !cueWords.empty()) {
            // Longer words take longer: each gets its share by letters, plus one for the gap.
            double letters = 0.0;
            for (const std::string& word : cueWords) letters += static_cast<double>(word.size()) + 1.0;
            const double span = (*cueOut - *cueIn).seconds();
            double at = 0.0;
            for (const std::string& word : cueWords) {
                const double share = span * (static_cast<double>(word.size()) + 1.0) / letters;
                words.push_back({word, *cueIn + Time::fromSecondsRounded(at), *cueIn + Time::fromSecondsRounded(at + share * 0.9)});
                at += share;
            }
        }
        cueIn.reset();
        cueOut.reset();
        cueWords.clear();
    };
    bool first = true;
    while (std::getline(in, line)) {
        if (first && line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF) line.erase(0, 3);  // a UTF-8 mark
        first = false;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (const std::size_t arrow = line.find("-->"); arrow != std::string::npos) {
            finish();
            std::string from = line.substr(0, arrow), to = line.substr(arrow + 3);
            const auto trimmed = [](std::string text) {
                const auto a = text.find_first_not_of(" \t");
                if (a == std::string::npos) return std::string{};
                text = text.substr(a);
                return text.substr(0, text.find_first_of(" \t"));  // a VTT cue's settings follow a space
            };
            cueIn = subtitleTime(trimmed(from));
            cueOut = subtitleTime(trimmed(to));
            if (!cueIn || !cueOut) return "a time in " + file.filename().string() + " could not be read: " + line;
            continue;
        }
        if (line.find_first_not_of(" \t") == std::string::npos) {
            finish();
            continue;
        }
        if (!cueIn) continue;  // a cue number, the WEBVTT header, a note
        std::istringstream split(withoutTags(line));
        for (std::string word; split >> word;) cueWords.push_back(word);
    }
    finish();
    std::stable_sort(words.begin(), words.end(), [](const CaptionWord& a, const CaptionWord& b) { return a.in < b.in; });
    words = tidyCaptionWords(std::move(words));
    if (words.empty()) return "no words were found in " + file.filename().string();
    if (words.size() > kMaxCaptionWords) words.resize(kMaxCaptionWords);
    return {};
}

std::filesystem::path devlogRecordingFile(const Project& project) {
    if (const ProjectSource* source = project.findSource(project.devlog.recording)) return source->file;
    if (project.devlog.recording.empty() && !project.sources.empty()) return project.sources.front().file;
    return {};
}

const std::vector<CaptionWord>* devlogCaptionWords(const Project& project) {
    const DevLog& log = project.devlog;
    if (log.words.empty()) return nullptr;
    if (!log.wordsFrom.empty() && log.wordsFrom != devlogRecordingFile(project)) return nullptr;
    return &log.words;
}

std::vector<CaptionWord> tidyCaptionWords(std::vector<CaptionWord> words) {
    std::vector<CaptionWord> kept;
    kept.reserve(words.size());
    for (CaptionWord& word : words) {
        word.text = trim(word.text);
        if (word.text.empty()) continue;
        const char first = word.text.front(), last = word.text.back();
        if ((first == '[' && last == ']') || (first == '(' && last == ')') || (first == '*' && last == '*') || first == '<') continue;
        // A lone mark the model split off ("," or "."): it joins the word before.
        const bool mark = word.text.find_first_not_of(".,!?;:'\"-") == std::string::npos;
        if (mark) {
            if (!kept.empty()) {
                kept.back().text += word.text;
                kept.back().out = std::max(kept.back().out, word.out);
            }
            continue;
        }
        if (word.out < word.in) word.out = word.in;
        if (!kept.empty() && word.in < kept.back().in) word.in = kept.back().in;
        if (word.out < word.in) word.out = word.in;
        kept.push_back(std::move(word));
    }
    return kept;
}

}  // namespace tbr
