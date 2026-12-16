#pragma once

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "core/Project.hpp"

namespace tbr {

/// A run of caption words shown together: words[first] to words[last].
struct CaptionPhrase {
    std::size_t first = 0, last = 0;
    Time in{}, out{};    ///< When it is on screen, in the recording.
    bool operator==(const CaptionPhrase&) const = default;
};

/// Groups words into phrases short enough to read at a glance: a phrase
/// ends at a sentence's end, at a pause, at a comma once it has a few words,
/// or when it grows past six words or about thirty letters. Each phrase stays
/// up a little after its last word, but never over the next one.
std::vector<CaptionPhrase> captionPhrases(const std::vector<CaptionWord>& words);

/// What the captions show at one moment: the phrase, and the word being
/// said (or the last one said, between words).
struct CaptionMoment {
    std::size_t phrase = 0;
    std::size_t word = 0;
};
std::optional<CaptionMoment> captionAt(const std::vector<CaptionWord>& words, const std::vector<CaptionPhrase>& phrases, Time recording);

/// Where in the recording a frame of the cut is: through the sound clip that
/// plays the recording at that frame. Empty when none does (a card, the hook
/// before the voice comes in, the end card).
std::optional<Time> recordingTimeAt(const Cut& cut, const std::filesystem::path& recording, Rate rate, std::int64_t frame);

/// The dev log's recording: the chosen source, else the first. Empty if none.
std::filesystem::path devlogRecordingFile(const Project& project);

/// The words to caption with: the dev log's, when they were heard in its
/// recording (or nothing says where they came from); otherwise none.
const std::vector<CaptionWord>* devlogCaptionWords(const Project& project);

/// Reads subtitles (.srt or .vtt) as caption words: each line's words share
/// its time, longer words taking longer. For a transcript made elsewhere.
/// Returns an error, or empty.
std::string readSubtitleWords(const std::filesystem::path& file, std::vector<CaptionWord>& words);

/// Words with sound effects and noise markers ("[MUSIC]", "(laughs)") dropped
/// and spaces trimmed; what the speech model hears is tidied this way.
std::vector<CaptionWord> tidyCaptionWords(std::vector<CaptionWord> words);

}  // namespace tbr
