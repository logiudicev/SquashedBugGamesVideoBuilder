#include "audio/AudioOutput.hpp"

#include <miniaudio.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <thread>

namespace tbr::audio {

struct AudioOutput::Device {
    ma_device device{};
    bool initialized = false;
};

namespace {

void callback(ma_device* device, void* output, const void*, ma_uint32 frameCount) {
    static_cast<AudioOutput*>(device->pUserData)->render(static_cast<float*>(output), frameCount);
}

}  // namespace

AudioOutput::AudioOutput() : device_(std::make_unique<Device>()), ring_(48000 * 2), capacity_(48000) {}

AudioOutput::~AudioOutput() { stop(); }

std::string AudioOutput::start() {
    if (running_) return {};
    ma_device_config config = ma_device_config_init(ma_device_type_playback);
    config.playback.format = ma_format_f32;
    config.playback.channels = 2;
    config.sampleRate = 48000;
    config.dataCallback = callback;
    config.pUserData = this;
    if (ma_device_init(nullptr, &config, &device_->device) != MA_SUCCESS) {
        return "no sound output device could be opened; the preview will be silent";
    }
    device_->initialized = true;
    if (ma_device_start(&device_->device) != MA_SUCCESS) {
        ma_device_uninit(&device_->device);
        device_->initialized = false;
        return "the sound output device could not be started; the preview will be silent";
    }
    running_ = true;
    return {};
}

void AudioOutput::stop() {
    if (device_->initialized) {
        ma_device_uninit(&device_->device);
        device_->initialized = false;
    }
    running_ = false;
}

std::size_t AudioOutput::queued() const {
    const std::size_t write = write_.load(std::memory_order_acquire), read = read_.load(std::memory_order_acquire);
    return (write + capacity_ - read) % capacity_;
}

std::size_t AudioOutput::push(std::span<const float> interleaved) {
    const std::size_t frames = interleaved.size() / 2;
    const std::size_t write = write_.load(std::memory_order_relaxed);
    const std::size_t read = read_.load(std::memory_order_acquire);
    // One slot stays empty so that "full" and "empty" differ.
    const std::size_t space = (read + capacity_ - write - 1) % capacity_;
    const std::size_t take = std::min(frames, space);
    for (std::size_t i = 0; i < take; ++i) {
        const std::size_t at = (write + i) % capacity_;
        ring_[at * 2] = interleaved[i * 2];
        ring_[at * 2 + 1] = interleaved[i * 2 + 1];
    }
    write_.store((write + take) % capacity_, std::memory_order_release);
    return take;
}

void AudioOutput::clear() {
    // The device thread owns the read position; ask it to skip to the write
    // position and restart the clock on its next call.
    const std::uint32_t wanted = generation_.fetch_add(1, std::memory_order_acq_rel) + 1;
    if (!running_) {
        read_.store(write_.load(std::memory_order_acquire), std::memory_order_release);
        played_.store(0, std::memory_order_release);
        renderGeneration_.store(wanted, std::memory_order_release);
        lastFull_ = false;  // no device thread to race with
        return;
    }
    // Wait (briefly) until the device thread has done so, so that played()
    // read after clear() never returns a stale count.
    for (int spin = 0; spin < 250 && renderGeneration_.load(std::memory_order_acquire) != wanted; ++spin) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

void AudioOutput::render(float* out, std::size_t frames) {
    const std::uint32_t generation = generation_.load(std::memory_order_acquire);
    if (generation != renderGeneration_.load(std::memory_order_relaxed)) {
        read_.store(write_.load(std::memory_order_acquire), std::memory_order_release);
        played_.store(0, std::memory_order_release);
        renderGeneration_.store(generation, std::memory_order_release);
        lastFull_ = false;  // emptied on purpose (pause, seek): not a gap
    }
    const std::size_t read = read_.load(std::memory_order_relaxed);
    const std::size_t available = (write_.load(std::memory_order_acquire) + capacity_ - read) % capacity_;
    const std::size_t take = std::min(frames, available);
    const float volume = volume_.load(std::memory_order_relaxed);
    for (std::size_t i = 0; i < take; ++i) {
        const std::size_t at = (read + i) % capacity_;
        out[i * 2] = ring_[at * 2] * volume;
        out[i * 2 + 1] = ring_[at * 2 + 1] * volume;
    }
    // Nothing queued: silence, and the clock stands still, so the picture
    // waits for the sound instead of running ahead of it.
    std::memset(out + take * 2, 0, (frames - take) * 2 * sizeof(float));
    // Running out after a full call is a gap the listener hears. (The end of
    // a playback counts once too; that is fine for a diagnostic.)
    if (take < frames && lastFull_) underruns_.fetch_add(1, std::memory_order_relaxed);
    lastFull_ = take == frames;
    read_.store((read + take) % capacity_, std::memory_order_release);
    played_.fetch_add(static_cast<std::int64_t>(take), std::memory_order_release);
}

}  // namespace tbr::audio
