#include "editor/Transcriber.hpp"

#include "core/Captions.hpp"
#include "core/PathText.hpp"
#include "media/AudioReader.hpp"
#include "media/MediaInfo.hpp"

#include <whisper.h>

#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
#include <intrin.h>
#endif

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <fstream>
#include <memory>
#include <thread>

namespace tbr::editor {

namespace {

constexpr int kSpeechRate = 16000;

/// A 47-tap low-pass at about 7 kHz (windowed sinc, Blackman) for taking
/// 48 kHz down to 16 kHz without folding hiss into the speech band.
std::array<float, 47> lowPass() {
    std::array<float, 47> taps{};
    constexpr double kPi = 3.14159265358979323846;
    constexpr double cutoff = 7000.0 / 48000.0;
    constexpr int mid = 23;
    double sum = 0.0;
    for (int i = 0; i < 47; ++i) {
        const int n = i - mid;
        const double sinc = n == 0 ? 2.0 * cutoff : std::sin(2.0 * kPi * cutoff * n) / (kPi * n);
        const double window = 0.42 - 0.5 * std::cos(2.0 * kPi * i / 46.0) + 0.08 * std::cos(4.0 * kPi * i / 46.0);
        taps[static_cast<std::size_t>(i)] = static_cast<float>(sinc * window);
        sum += sinc * window;
    }
    for (float& tap : taps) tap = static_cast<float>(tap / sum);
    return taps;
}

void quiet(ggml_log_level, const char*, void*) {}

/// The attention heads that line words up, by the model's size (from its file name).
whisper_alignment_heads_preset alignmentHeads(const std::filesystem::path& model) {
    std::string name = pathToUtf8(model.filename());
    for (char& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    const bool english = name.find(".en") != std::string::npos;
    const auto has = [&](const char* part) { return name.find(part) != std::string::npos; };
    if (has("large-v3-turbo") || has("large-v3_turbo")) return WHISPER_AHEADS_LARGE_V3_TURBO;
    if (has("large-v3")) return WHISPER_AHEADS_LARGE_V3;
    if (has("large-v2")) return WHISPER_AHEADS_LARGE_V2;
    if (has("large-v1")) return WHISPER_AHEADS_LARGE_V1;
    if (has("medium")) return english ? WHISPER_AHEADS_MEDIUM_EN : WHISPER_AHEADS_MEDIUM;
    if (has("small")) return english ? WHISPER_AHEADS_SMALL_EN : WHISPER_AHEADS_SMALL;
    if (has("base")) return english ? WHISPER_AHEADS_BASE_EN : WHISPER_AHEADS_BASE;
    if (has("tiny")) return english ? WHISPER_AHEADS_TINY_EN : WHISPER_AHEADS_TINY;
    return WHISPER_AHEADS_N_TOP_MOST;  // works with any model, a little less exactly
}

struct Context {
    whisper_context* ctx = nullptr;
    ~Context() {
        if (ctx) whisper_free(ctx);
    }
};

struct Progress {
    std::atomic<bool> stop{false};
    double from = 0.0, span = 1.0;
    double hundredths = 1.0;  ///< The recording's length, as the model counts time.
    double reached = 0.0;     ///< The furthest fraction reported.
    void report(double fraction) {
        fraction = std::clamp(fraction, 0.0, 1.0);
        if (fraction <= reached) return;
        reached = fraction;
        if (this->reportTo && !(*this->reportTo)(from + span * fraction)) stop = true;
    }
    /// Asked often while the model works: true when the caller wants it stopped.
    bool stopping() {
        if (!stop && reportTo && !(*reportTo)(from + span * reached)) stop = true;
        return stop;
    }
    const std::function<bool(double)>* reportTo = nullptr;
};

}  // namespace

void fitWordsToSpeech(std::vector<CaptionWord>& words, const std::vector<float>& samples) {
    constexpr std::size_t kWindow = kSpeechRate / 100;  // 10 ms
    std::vector<float> db;
    db.reserve(samples.size() / kWindow + 1);
    for (std::size_t i = 0; i + kWindow <= samples.size(); i += kWindow) {
        double sum = 0.0;
        for (std::size_t k = 0; k < kWindow; ++k) sum += static_cast<double>(samples[i + k]) * samples[i + k];
        db.push_back(static_cast<float>(10.0 * std::log10(sum / kWindow + 1e-12)));
    }
    if (db.size() < 50) return;
    std::vector<float> sorted = db;
    std::sort(sorted.begin(), sorted.end());
    const float quiet = std::max(sorted[sorted.size() / 10], -80.0f), loud = sorted[sorted.size() * 95 / 100];
    if (loud - quiet < 12.0f) return;  // the voice can't be told from the room: leave the times
    const float voiced = std::max(quiet + 10.0f, loud - 35.0f);
    const auto index = [&](Time t) { return static_cast<std::size_t>(std::clamp(std::llround(t.seconds() * 100.0), 0LL, static_cast<long long>(db.size()))); };
    const auto time = [](std::size_t i) { return Time::fromSecondsRounded(static_cast<double>(i) / 100.0); };
    constexpr std::size_t kGap = 15;   // 150 ms of quiet is a pause, not a consonant
    constexpr std::size_t kReach = 25; // how far a start may move either way
    std::size_t previousEnd = 0;
    for (CaptionWord& word : words) {
        std::size_t from = index(word.in);
        const std::size_t to = std::max(index(word.out), from + 1);
        if (from < db.size() && db[from] < voiced) {
            // A start in silence: later, to where the voice comes in.
            for (std::size_t i = from; i < std::min({db.size(), from + kReach, to}); ++i) {
                if (db[i] >= voiced) {
                    from = i;
                    break;
                }
            }
        } else if (from < db.size()) {
            // A start in the middle of sound that began a moment before after
            // a pause: back to where it began (the model tends to be late).
            std::size_t i = from;
            while (i > previousEnd && from - i < kReach && db[i - 1] >= voiced) --i;
            if (i > previousEnd && from - i < kReach) from = i;
        }
        // The end: where the first real pause in the word's span begins.
        std::size_t end = to, quietRun = 0;
        for (std::size_t i = from; i < to && i < db.size(); ++i) {
            quietRun = db[i] < voiced ? quietRun + 1 : 0;
            if (quietRun == kGap) {
                end = i + 1 - kGap + 5;  // 50 ms of tail
                break;
            }
        }
        end = std::max(end, from + 10);  // at least 0.1 s
        word.in = time(from);
        word.out = std::max(word.in, std::min(word.out, time(end)));
        previousEnd = std::min(db.size(), index(word.out));
    }
}

bool processorCanHear() {
#if defined(__x86_64__) || defined(__i386__)
    __builtin_cpu_init();
    return __builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma") && __builtin_cpu_supports("f16c");
#elif defined(_M_X64) || defined(_M_IX86)
    int info[4] = {};
    __cpuid(info, 1);
    const bool fma = (info[2] & (1 << 12)) != 0, f16c = (info[2] & (1 << 29)) != 0, osxsave = (info[2] & (1 << 27)) != 0;
    if (!fma || !f16c || !osxsave) return false;
    // The system must save the wide registers too.
    if ((_xgetbv(0) & 0x6) != 0x6) return false;
    __cpuidex(info, 7, 0);
    return (info[1] & (1 << 5)) != 0;  // AVX2
#else
    return true;
#endif
}

SpeechModelInfo defaultSpeechModel() {
    return {"ggml-base.en.bin", "https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-base.en.bin", 147964211};
}

bool looksLikeSpeechModel(const std::filesystem::path& file) {
    std::error_code ec;
    const std::uintmax_t size = std::filesystem::file_size(file, ec);
    if (ec || size < 30'000'000) return false;  // the smallest (tiny) is about 75 MB
    std::ifstream in(file, std::ios::binary);
    std::array<unsigned char, 4> magic{};
    if (!in.read(reinterpret_cast<char*>(magic.data()), 4)) return false;
    // "ggml" as a little-endian number.
    return magic == std::array<unsigned char, 4>{0x6c, 0x6d, 0x67, 0x67};
}

std::string readSpeechAudio(const std::filesystem::path& file, std::vector<float>& samples, const std::function<bool(double)>& progress) {
    samples.clear();
    const media::ProbeResult probed = media::probe(file);
    if (!probed.ok()) return probed.error;
    if (!probed.info->audio) return "the recording has no sound";
    std::string error;
    std::unique_ptr<media::AudioReader> reader = media::AudioReader::open(*probed.info, error);
    if (!reader) return error;
    static const std::array<float, 47> taps = lowPass();
    constexpr std::size_t kChunk = 48000;
    std::vector<float> chunk(kChunk * 2);
    // 48 kHz mono, led by half the filter's length of silence so that output
    // sample j is centered on input sample 3j: the times line up exactly.
    std::vector<float> mono(taps.size() / 2, 0.0f);
    const double total = std::max(1.0, probed.info->duration.seconds() * 48000.0);
    samples.reserve(static_cast<std::size_t>(probed.info->duration.seconds() * kSpeechRate) + kSpeechRate);
    std::size_t read = 0;
    for (;;) {
        const std::size_t got = reader->read(chunk.data(), kChunk);
        for (std::size_t i = 0; i < got; ++i) mono.push_back(0.5f * (chunk[i * 2] + chunk[i * 2 + 1]));
        std::size_t at = 0;
        for (; at + taps.size() <= mono.size(); at += 3) {
            float sum = 0.0f;
            for (std::size_t k = 0; k < taps.size(); ++k) sum += taps[k] * mono[at + k];
            samples.push_back(sum);
        }
        mono.erase(mono.begin(), mono.begin() + static_cast<std::ptrdiff_t>(at));
        read += got;
        if (got < kChunk) break;
        if (progress && !progress(std::min(1.0, static_cast<double>(read) / total))) return "canceled";
    }
    return reader->error();
}

Transcript transcribe(const std::filesystem::path& file, const std::filesystem::path& model, const std::function<bool(double)>& progress) {
    Transcript result;
    if (!processorCanHear()) {
        result.error = "this computer's processor is too old for the speech model (it needs AVX2); import subtitles instead";
        return result;
    }
    if (!looksLikeSpeechModel(model)) {
        result.error = "the speech model " + pathToUtf8(model.filename()) + " is missing or incomplete";
        return result;
    }
    // Reading the sound is the quick part; hearing it is most of the wait.
    std::vector<float> samples;
    const auto readProgress = [&](double done) { return !progress || progress(done * 0.05); };
    result.error = readSpeechAudio(file, samples, readProgress);
    if (!result.error.empty()) return result;
    if (samples.size() < static_cast<std::size_t>(kSpeechRate / 2)) return result;  // nothing to hear

    whisper_log_set(quiet, nullptr);
    whisper_context_params contextParams = whisper_context_default_params();
    contextParams.use_gpu = false;
    // Word times from the model's attention (DTW): far closer to when each
    // word is said than the plain token times, which bunch up and run late.
    contextParams.dtw_token_timestamps = true;
    contextParams.flash_attn = false;  // the word times need the attention weights it skips
    contextParams.dtw_aheads_preset = alignmentHeads(model);
    Context context;
    context.ctx = whisper_init_from_file_with_params(pathToUtf8(model).c_str(), contextParams);
    if (!context.ctx) {
        result.error = "the speech model " + pathToUtf8(model.filename()) + " could not be read";
        return result;
    }

    whisper_full_params params = whisper_full_default_params(WHISPER_SAMPLING_GREEDY);
    params.n_threads = static_cast<int>(std::clamp(std::thread::hardware_concurrency(), 1u, 8u));
    params.print_progress = false;
    params.print_realtime = false;
    params.print_timestamps = false;
    params.print_special = false;
    params.translate = false;
    params.language = whisper_is_multilingual(context.ctx) ? "auto" : "en";
    params.token_timestamps = true;
    params.suppress_nst = true;

    Progress state;
    state.reportTo = progress ? &progress : nullptr;
    state.from = 0.05;
    state.span = 0.95;
    state.hundredths = std::max(1.0, static_cast<double>(samples.size()) / (kSpeechRate / 100.0));
    // The model says how far it is every 30 s window; each phrase it finishes says more often.
    params.progress_callback = [](whisper_context*, whisper_state*, int percent, void* user) {
        static_cast<Progress*>(user)->report(std::clamp(percent, 0, 100) / 100.0);
    };
    params.progress_callback_user_data = &state;
    params.new_segment_callback = [](whisper_context* ctx, whisper_state*, int, void* user) {
        auto* s = static_cast<Progress*>(user);
        const int count = whisper_full_n_segments(ctx);
        if (count > 0) s->report(static_cast<double>(whisper_full_get_segment_t1(ctx, count - 1)) / s->hundredths);
    };
    params.new_segment_callback_user_data = &state;
    params.abort_callback = [](void* user) { return static_cast<Progress*>(user)->stopping(); };
    params.abort_callback_user_data = &state;

    const int status = whisper_full(context.ctx, params, samples.data(), static_cast<int>(samples.size()));
    if (state.stop) {
        result.error = "canceled";
        return result;
    }
    if (status != 0) {
        result.error = "the speech model could not hear the recording (error " + std::to_string(status) + ")";
        return result;
    }
    // Words from tokens: a token starting with a space starts a word. A word
    // starts when its first token is said and ends where the next begins
    // (or its segment ends), less a little so words never touch.
    std::vector<CaptionWord> words;
    const whisper_token firstSpecial = whisper_token_eot(context.ctx);
    const auto at = [](std::int64_t hundredths) { return Time::fromSecondsRounded(static_cast<double>(std::max<std::int64_t>(0, hundredths)) / 100.0); };
    const int segments = whisper_full_n_segments(context.ctx);
    for (int s = 0; s < segments; ++s) {
        const Time segmentEnd = at(whisper_full_get_segment_t1(context.ctx, s));
        const std::size_t segmentFirst = words.size();
        const int tokens = whisper_full_n_tokens(context.ctx, s);
        for (int k = 0; k < tokens; ++k) {
            const whisper_token_data data = whisper_full_get_token_data(context.ctx, s, k);
            if (data.id >= firstSpecial) continue;
            const char* piece = whisper_full_get_token_text(context.ctx, s, k);
            if (!piece || !*piece) continue;
            const std::string text = piece;
            const Time when = at(data.t_dtw >= 0 ? data.t_dtw : data.t0);
            if (text.front() == ' ' || words.size() == segmentFirst) {
                words.push_back({text, when, when});
            } else {
                words.back().text += text;
            }
        }
        for (std::size_t i = segmentFirst; i < words.size(); ++i) {
            const Time next = i + 1 < words.size() ? words[i + 1].in : std::max(segmentEnd, words[i].in);
            words[i].out = std::max(words[i].in, std::min(next, words[i].in + Time::fromSeconds(2)));
        }
    }
    fitWordsToSpeech(words, samples);
    result.words = tidyCaptionWords(std::move(words));
    if (result.words.size() > kMaxCaptionWords) result.words.resize(kMaxCaptionWords);
    if (progress) progress(1.0);
    return result;
}

}  // namespace tbr::editor
