// Owns the bgfx device for a window. The window may stay hidden: all real
// rendering goes to offscreen targets, so output size never depends on the
// monitor.
#pragma once

#include <string>

struct SDL_Window;
namespace bgfx {
struct CallbackI;
}

namespace tbr {

class GpuDevice {
public:
    GpuDevice() = default;
    ~GpuDevice();
    GpuDevice(const GpuDevice&) = delete;
    GpuDevice& operator=(const GpuDevice&) = delete;

    /// Starts bgfx on `window`. `backend` is "auto" or one of the names from
    /// backendNames(). `callbacks` is optional and must outlive the device.
    /// Returns an empty string on success, else the reason.
    [[nodiscard]] std::string init(SDL_Window* window, const std::string& backend, bool vsync,
                                   bgfx::CallbackI* callbacks = nullptr);

    /// Call when the window's pixel size changes.
    void resize(int pixelWidth, int pixelHeight);

    void shutdown();

    [[nodiscard]] bool ready() const { return ready_; }
    [[nodiscard]] const char* rendererName() const;

    /// The values accepted for `backend`, for help text.
    [[nodiscard]] static const char* backendNames();

private:
    bool ready_ = false;
    bool vsync_ = true;
    void* metalView_ = nullptr;
};

/// A GPU device on a hidden window: what command-line rendering and tests use.
/// Needs a graphics session (a desktop, or a virtual display such as Xvfb).
class HeadlessGpu {
public:
    HeadlessGpu() = default;
    ~HeadlessGpu();
    HeadlessGpu(const HeadlessGpu&) = delete;
    HeadlessGpu& operator=(const HeadlessGpu&) = delete;

    /// Returns an empty string on success, else the reason.
    [[nodiscard]] std::string start(const std::string& backend);
    [[nodiscard]] GpuDevice& device() { return device_; }

private:
    SDL_Window* window_ = nullptr;
    GpuDevice device_;
    bool sdlStarted_ = false;
};

/// Result of rendering one 3840x2160 half-float frame offscreen and reading
/// it back. This is the path every export uses.
struct OffscreenProbe {
    bool ok = false;
    std::string detail;
};

/// Requires an initialised GpuDevice. Renders a known colour into a 4K
/// RGBA16F target, reads the pixels back and compares.
[[nodiscard]] OffscreenProbe probeOffscreen4k();

}  // namespace tbr
