// Plays 48 kHz stereo float audio through the system's default output, for
// the preview. The interface thread pushes sound a little ahead of time; the
// device's own thread pulls it. The count of frames actually played is the
// clock that the picture follows, so sound and picture cannot drift apart.
#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace tbr::audio {

class AudioOutput {
public:
    AudioOutput();
    ~AudioOutput();
    AudioOutput(const AudioOutput&) = delete;
    AudioOutput& operator=(const AudioOutput&) = delete;

    /// Opens the default device. Returns an empty string, or why there will be
    /// no sound (the preview then runs silently on the wall clock).
    [[nodiscard]] std::string start();
    void stop();
    [[nodiscard]] bool running() const { return running_; }

    /// Queues interleaved stereo frames. Returns how many frames were
    /// accepted; fewer than given means the queue is full.
    std::size_t push(std::span<const float> interleaved);
    /// Frames queued but not yet played.
    [[nodiscard]] std::size_t queued() const;
    /// Total frames handed to the device since start() or the last clear().
    [[nodiscard]] std::int64_t played() const { return played_.load(std::memory_order_acquire); }
    /// Drops everything queued and resets played() to zero.
    void clear();
    void setVolume(float volume) { volume_.store(volume, std::memory_order_relaxed); }
    /// How many times the device asked for sound while playing and got less
    /// than it wanted (a gap the listener hears). For performance diagnostics.
    [[nodiscard]] std::int64_t underruns() const { return underruns_.load(std::memory_order_relaxed); }

    /// Called by the device thread. Public only for tests.
    void render(float* out, std::size_t frames);

private:
    struct Device;
    std::unique_ptr<Device> device_;
    std::atomic<bool> running_{false};

    // Single-producer, single-consumer ring of stereo frames.
    std::vector<float> ring_;
    std::size_t capacity_;  // in frames
    std::atomic<std::size_t> read_{0}, write_{0};
    std::atomic<std::int64_t> played_{0};
    std::atomic<std::uint32_t> generation_{0};
    std::atomic<std::uint32_t> renderGeneration_{0};
    std::atomic<float> volume_{1.0f};
    std::atomic<std::int64_t> underruns_{0};
    bool lastFull_ = false;  // device thread only
};

}  // namespace tbr::audio
