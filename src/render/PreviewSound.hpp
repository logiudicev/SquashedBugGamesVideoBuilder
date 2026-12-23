// The preview's sound, mixed on a thread of its own.
//
// The picture is drawn once per interface frame, and a frame can take a long
// time: opening the next capture at a cut, an export running beside the
// editor, a slow graphics driver. If the sound were mixed in that same loop,
// every slow frame would leave the sound card with nothing to play, and the
// music would skip. Here a separate thread keeps a generous amount of sound
// queued ahead, from a renderer of its own that only mixes (see
// RenderOptions::soundOnly), so how fast the picture is drawn does not matter.
#pragma once

#include "audio/AudioOutput.hpp"
#include "core/BrandConfig.hpp"
#include "core/Project.hpp"
#include "render/ProjectRenderer.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace tbr {

class PreviewSound {
public:
    /// The preview is played at about the level an export has after mastering.
    static constexpr float kGain = 1.0f;
    /// How far ahead the sound is mixed: long enough to ride out a stalled
    /// interface frame, short enough that an edit made while playing is heard soon.
    static constexpr std::size_t kAheadFrames = 48000 * 3 / 10;  // 0.3 s

    /// `output` must outlive this object. With `mixWithoutDevice`, sound is
    /// mixed even when the output has no device to play it (for tests, which
    /// drain the output themselves).
    explicit PreviewSound(audio::AudioOutput& output, bool mixWithoutDevice = false);
    ~PreviewSound();
    PreviewSound(const PreviewSound&) = delete;
    PreviewSound& operator=(const PreviewSound&) = delete;

    /// Makes a sound-only renderer for this project and cut. Stops playing.
    /// Returns an empty string, or why there is no sound.
    std::string load(const Project& project, const BrandConfig& brand, const RenderOptions& options);
    /// Shows edits that open no new file, without stopping. Returns false
    /// when the edit needs load() instead.
    bool update(const Project& project, const BrandConfig& brand);
    /// Drops the renderer (the project closed or has nothing to play). Stops playing.
    void unload();

    /// Starts the sound at timeline frame `frame`.
    void play(std::int64_t frame);
    /// Stops and drops whatever was queued.
    void stop();
    [[nodiscard]] bool playing() const { return playing_.load(std::memory_order_acquire); }
    /// True once every frame of the cut has been mixed and handed to the output.
    [[nodiscard]] bool finished() const { return finished_.load(std::memory_order_acquire); }
    /// The first problem met while mixing, once; empty if none.
    [[nodiscard]] std::string takeError();

    /// The preview's sound is not mastered: keep it out of the speakers'
    /// clipping without the crackle of cutting peaks off. A peak limiter
    /// that reacts at once and recovers over about a tenth of a second.
    /// Public for tests.
    static void limit(float* stereo, std::size_t frames, float& envelope);

private:
    void run();

    audio::AudioOutput& output_;
    const bool mixWithoutDevice_;
    std::mutex mutex_;  // guards everything below that is not atomic
    std::condition_variable wake_;
    std::unique_ptr<CutRenderer> renderer_;
    std::int64_t nextFrame_ = 0;
    std::int64_t totalFrames_ = 0;
    std::atomic<bool> playing_{false}, finished_{false}, quit_{false};
    std::string error_;
    float envelope_ = 0.0f;
    std::thread thread_;
};

}  // namespace tbr
