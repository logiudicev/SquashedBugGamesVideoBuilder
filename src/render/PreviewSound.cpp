#include "render/PreviewSound.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <span>
#include <utility>
#include <vector>

namespace tbr {

PreviewSound::PreviewSound(audio::AudioOutput& output, bool mixWithoutDevice)
    : output_(output), mixWithoutDevice_(mixWithoutDevice), thread_([this] { run(); }) {}

PreviewSound::~PreviewSound() {
    {
        const std::lock_guard lock(mutex_);
        quit_ = true;
        playing_ = false;
    }
    wake_.notify_all();
    thread_.join();
}

std::string PreviewSound::load(const Project& project, const BrandConfig& brand, const RenderOptions& options) {
    stop();
    RenderOptions soundOptions = options;
    soundOptions.soundOnly = true;
    // Opening the files happens outside the lock: the mixing thread is idle (stopped).
    auto renderer = std::make_unique<CutRenderer>(project, brand, soundOptions);
    std::string error = renderer->prepare();
    const std::lock_guard lock(mutex_);
    if (!error.empty()) {
        renderer_.reset();
        totalFrames_ = 0;
        return error;
    }
    totalFrames_ = renderer->totalFrames();
    renderer_ = std::move(renderer);
    return {};
}

bool PreviewSound::update(const Project& project, const BrandConfig& brand) {
    const std::lock_guard lock(mutex_);
    if (!renderer_ || !renderer_->update(project, brand)) return false;
    totalFrames_ = renderer_->totalFrames();
    // The renderer starts its readers afresh; carry on from where the mixing is.
    return true;
}

void PreviewSound::unload() {
    stop();
    const std::lock_guard lock(mutex_);
    renderer_.reset();
    totalFrames_ = 0;
}

void PreviewSound::play(std::int64_t frame) {
    {
        const std::lock_guard lock(mutex_);
        output_.clear();
        nextFrame_ = std::max<std::int64_t>(frame, 0);
        envelope_ = 0.0f;
        finished_ = false;
        playing_ = true;
    }
    wake_.notify_all();
}

void PreviewSound::stop() {
    const std::lock_guard lock(mutex_);
    playing_ = false;
    finished_ = false;
    output_.clear();
}

std::string PreviewSound::takeError() {
    const std::lock_guard lock(mutex_);
    return std::exchange(error_, {});
}

void PreviewSound::limit(float* stereo, std::size_t frames, float& envelope) {
    constexpr float kCeiling = 0.95f;
    // About 100 ms to recover by 1/e at 48 kHz.
    const float release = std::exp(-1.0f / 4800.0f);
    for (std::size_t i = 0; i < frames; ++i) {
        const float peak = std::max(std::abs(stereo[i * 2]), std::abs(stereo[i * 2 + 1]));
        envelope = std::max(peak, envelope * release);
        if (envelope > kCeiling) {
            const float gain = kCeiling / envelope;
            stereo[i * 2] *= gain;
            stereo[i * 2 + 1] *= gain;
        }
    }
}

void PreviewSound::run() {
    std::vector<float> mix;
    for (;;) {
        std::unique_lock lock(mutex_);
        // Sleep until there is something to mix: playing, with a renderer, and room in the queue.
        const bool deviceOk = mixWithoutDevice_ || output_.running();
        if (quit_) return;
        if (!playing_ || !renderer_ || !deviceOk || nextFrame_ >= totalFrames_ || output_.queued() >= kAheadFrames) {
            if (playing_ && renderer_ && nextFrame_ >= totalFrames_) finished_ = true;
            // The output drains in real time: look again in a few milliseconds.
            wake_.wait_for(lock, std::chrono::milliseconds(5));
            continue;
        }
        // Mixing happens under the lock, so play(), stop() and update() wait
        // for the frame in hand (a millisecond or so) and never see half of one.
        if (std::string error = renderer_->mixAudio(nextFrame_, mix); !error.empty()) {
            if (error_.empty()) error_ = error;
            playing_ = false;
            continue;
        }
        // The preview is not mastered: bring it near the export's level and keep it out of clipping.
        for (float& sample : mix) sample *= kGain;
        limit(mix.data(), mix.size() / 2, envelope_);
        // The queue has room for far more than kAheadFrames, so this takes all of it.
        std::size_t done = 0;
        while (done < mix.size()) {
            const std::size_t took = output_.push(std::span<const float>(mix).subspan(done)) * 2;
            if (took == 0) break;
            done += took;
        }
        ++nextFrame_;
    }
}

}  // namespace tbr
