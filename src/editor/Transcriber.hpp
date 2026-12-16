// Speech to words, on this computer: whisper.cpp hears the recording and
// gives every word with when it is said. Nothing leaves the machine; the
// speech model is a file the user downloads once (or picks).
#pragma once

#include "core/Project.hpp"

#include <atomic>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace tbr::editor {

struct Transcript {
    std::vector<CaptionWord> words;  ///< Tidied (see tidyCaptionWords); times in the file.
    std::string error;               ///< Empty when it worked; "canceled" when stopped.
};

/// Hears the speech in `file` with the whisper model at `model` (a ggml .bin,
/// such as ggml-base.en.bin). `progress` gets 0 to 1 and returns false to stop.
Transcript transcribe(const std::filesystem::path& file, const std::filesystem::path& model,
                      const std::function<bool(double)>& progress = {});

/// Reads a file's sound as 16 kHz mono, which is what the model hears.
/// Returns an error, or empty.
std::string readSpeechAudio(const std::filesystem::path& file, std::vector<float>& samples,
                            const std::function<bool(double)>& progress = {});

/// The model's word times are close but loose: ends run on into the pause
/// after a word, and starts can be a little late. This pulls each word to
/// the voice in `samples` (16 kHz mono, as readSpeechAudio gives).
void fitWordsToSpeech(std::vector<CaptionWord>& words, const std::vector<float>& samples);

/// The model the app downloads when asked: small, English, good with names.
struct SpeechModelInfo {
    const char* fileName;
    const char* url;
    std::uintmax_t bytes;
};
SpeechModelInfo defaultSpeechModel();

/// True when this computer's processor can run the speech model: on x86,
/// AVX2, FMA and F16C (Intel since 2013, AMD since 2015); Arm always.
bool processorCanHear();

/// True when `file` looks like a whole model (right size class and header).
bool looksLikeSpeechModel(const std::filesystem::path& file);

}  // namespace tbr::editor
