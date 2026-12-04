#include "render/GpuDevice.hpp"

#include "core/AutoreleasePool.hpp"
#include "core/Log.hpp"

#include <SDL3/SDL.h>
#include <SDL3/SDL_metal.h>
#include <bgfx/bgfx.h>
#include <bgfx/platform.h>

#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <vector>

namespace tbr {
namespace {

/// Used when the caller supplies no callbacks: reports fatal errors through
/// the log and otherwise stays silent (bgfx's own default prints every
/// internal trace line in debug builds).
struct QuietCallbacks : bgfx::CallbackI {
    void fatal(const char* file, std::uint16_t line, bgfx::Fatal::Enum, const char* message) override {
        log::error("bgfx: {} ({}:{})", message, file, line);
        std::abort();
    }
    void traceVargs(const char*, std::uint16_t, const char*, va_list) override {}
    void profilerBegin(const char*, std::uint32_t, const char*, std::uint16_t) override {}
    void profilerBeginLiteral(const char*, std::uint32_t, const char*, std::uint16_t) override {}
    void profilerEnd() override {}
    std::uint32_t cacheReadSize(std::uint64_t) override { return 0; }
    bool cacheRead(std::uint64_t, void*, std::uint32_t) override { return false; }
    void cacheWrite(std::uint64_t, const void*, std::uint32_t) override {}
    void screenShot(const char*, std::uint32_t, std::uint32_t, std::uint32_t, const void*, std::uint32_t, bool) override {}
    void captureBegin(std::uint32_t, std::uint32_t, std::uint32_t, bgfx::TextureFormat::Enum, bool) override {}
    void captureEnd() override {}
    void captureFrame(const void*, std::uint32_t) override {}
};
QuietCallbacks g_quietCallbacks;

struct Backend {
    const char* name;
    bgfx::RendererType::Enum type;
};

constexpr Backend kBackends[] = {
    {"auto", bgfx::RendererType::Count},     {"vulkan", bgfx::RendererType::Vulkan},
    {"metal", bgfx::RendererType::Metal},    {"d3d11", bgfx::RendererType::Direct3D11},
    {"d3d12", bgfx::RendererType::Direct3D12}, {"opengl", bgfx::RendererType::OpenGL},
};

/// Fills in the native handles bgfx needs. Returns an error text, or empty.
std::string platformData(SDL_Window* window, bgfx::PlatformData& out, void*& metalView) {
    const SDL_PropertiesID props = SDL_GetWindowProperties(window);
    (void)props;  // not needed on macOS, where the Metal layer is the handle
#if defined(SDL_PLATFORM_WIN32)
    out.nwh = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
    (void)metalView;
#elif defined(SDL_PLATFORM_MACOS)
    // A Metal view gives bgfx a CAMetalLayer that tracks the window's backing scale.
    metalView = SDL_Metal_CreateView(window);
    if (!metalView) return std::string("SDL_Metal_CreateView failed: ") + SDL_GetError();
    out.nwh = SDL_Metal_GetLayer(static_cast<SDL_MetalView>(metalView));
#else
    (void)metalView;
    const char* driver = SDL_GetCurrentVideoDriver();
    if (driver && std::strcmp(driver, "wayland") == 0) {
        out.ndt = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, nullptr);
        out.nwh = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, nullptr);
        out.type = bgfx::NativeWindowHandleType::Wayland;
    } else {
        out.ndt = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr);
        out.nwh = reinterpret_cast<void*>(
            static_cast<std::uintptr_t>(SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0)));
        out.type = bgfx::NativeWindowHandleType::Default;
    }
#endif
    if (!out.nwh) {
        return std::string("could not get a native window handle from SDL (video driver: ") +
               (SDL_GetCurrentVideoDriver() ? SDL_GetCurrentVideoDriver() : "none") + ")";
    }
    return {};
}

/// IEEE 754 half to float, for checking read-back pixels.
float halfToFloat(std::uint16_t h) {
    const int sign = (h >> 15) & 1;
    const int exponent = (h >> 10) & 0x1F;
    const int mantissa = h & 0x3FF;
    float value;
    if (exponent == 0) {
        value = std::ldexp(static_cast<float>(mantissa), -24);
    } else if (exponent == 31) {
        value = mantissa ? NAN : INFINITY;
    } else {
        value = std::ldexp(static_cast<float>(mantissa + 1024), exponent - 25);
    }
    return sign ? -value : value;
}

}  // namespace

GpuDevice::~GpuDevice() { shutdown(); }

void chooseDisplayBackend() {
#if defined(__linux__)
    const char* chosen = std::getenv("SDL_VIDEODRIVER");
    if (!chosen || !*chosen) chosen = std::getenv("SDL_VIDEO_DRIVER");
    if (chosen && *chosen) return;
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "x11,wayland");
#endif
}

const char* GpuDevice::backendNames() { return "auto, vulkan, metal, d3d11, d3d12, opengl"; }

std::string GpuDevice::init(SDL_Window* window, const std::string& backend, bool vsync,
                            bgfx::CallbackI* callbacks) {
    if (ready_) return "the GPU device is already initialized";

    bgfx::Init init;
    init.callback = callbacks ? callbacks : &g_quietCallbacks;
    bool known = false;
    for (const Backend& candidate : kBackends) {
        if (backend == candidate.name) {
            init.type = candidate.type;
            known = true;
        }
    }
    if (!known) return "unknown backend \"" + backend + "\"; choose one of: " + backendNames();

    if (std::string error = platformData(window, init.platformData, metalView_); !error.empty()) return error;

    int width = 0, height = 0;
    SDL_GetWindowSizeInPixels(window, &width, &height);
    vsync_ = vsync;
    init.resolution.width = static_cast<std::uint32_t>(width > 0 ? width : 1);
    init.resolution.height = static_cast<std::uint32_t>(height > 0 ? height : 1);
    init.resolution.reset = vsync ? BGFX_RESET_VSYNC : BGFX_RESET_NONE;

    // Calling renderFrame before init keeps bgfx on this thread. SDL requires
    // window and event work on the main thread, and one thread is easier to reason about.
    bgfx::renderFrame();
    if (!bgfx::init(init)) {
        if (metalView_) SDL_Metal_DestroyView(static_cast<SDL_MetalView>(metalView_));
        metalView_ = nullptr;
        return "bgfx could not start the \"" + backend + "\" backend; update the GPU driver or try --backend";
    }
    ready_ = true;
    return {};
}

void GpuDevice::resize(int pixelWidth, int pixelHeight) {
    if (!ready_ || pixelWidth <= 0 || pixelHeight <= 0) return;
    bgfx::reset(static_cast<std::uint32_t>(pixelWidth), static_cast<std::uint32_t>(pixelHeight),
                vsync_ ? BGFX_RESET_VSYNC : BGFX_RESET_NONE);
}

void GpuDevice::shutdown() {
    if (ready_) {
        bgfx::shutdown();
        ready_ = false;
    }
    if (metalView_) {
        SDL_Metal_DestroyView(static_cast<SDL_MetalView>(metalView_));
        metalView_ = nullptr;
    }
}

const char* GpuDevice::rendererName() const {
    return ready_ ? bgfx::getRendererName(bgfx::getRendererType()) : "none";
}

HeadlessGpu::~HeadlessGpu() {
    device_.shutdown();
    if (window_) SDL_DestroyWindow(window_);
    if (sdlStarted_) SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

std::string HeadlessGpu::start(const std::string& backend) {
    chooseDisplayBackend();
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
        return std::string("no graphics session is available (") + SDL_GetError() +
               "); rendering needs a desktop session or a virtual display";
    }
    sdlStarted_ = true;
    window_ = SDL_CreateWindow("TBR Trailer Studio", 320, 180, SDL_WINDOW_HIDDEN);
    if (!window_) return std::string("cannot create a window: ") + SDL_GetError();
    return device_.init(window_, backend, false);
}

OffscreenProbe probeOffscreen4k() {
    constexpr std::uint16_t kWidth = 3840, kHeight = 2160;
    constexpr bgfx::ViewId kView = 0;
    OffscreenProbe probe;

    const bgfx::Caps* caps = bgfx::getCaps();
    if (caps->limits.maxTextureSize < kWidth) {
        probe.detail = "the GPU's largest texture is " + std::to_string(caps->limits.maxTextureSize) +
                       " px; 4K export needs 3840";
        return probe;
    }
    if (!bgfx::isTextureValid(0, false, 1, bgfx::TextureFormat::RGBA16F, BGFX_TEXTURE_RT)) {
        probe.detail = "the GPU cannot render to RGBA16F textures";
        return probe;
    }
    if ((caps->supported & BGFX_CAPS_TEXTURE_READ_BACK) == 0 || (caps->supported & BGFX_CAPS_TEXTURE_BLIT) == 0) {
        probe.detail = "the active backend cannot read textures back from the GPU";
        return probe;
    }

    const bgfx::TextureHandle target = bgfx::createTexture2D(
        kWidth, kHeight, false, 1, bgfx::TextureFormat::RGBA16F,
        BGFX_TEXTURE_RT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP);
    const bgfx::FrameBufferHandle frameBuffer = bgfx::createFrameBuffer(1, &target, false);
    const bgfx::TextureHandle readBack = bgfx::createTexture2D(
        kWidth, kHeight, false, 1, bgfx::TextureFormat::RGBA16F,
        BGFX_TEXTURE_BLIT_DST | BGFX_TEXTURE_READ_BACK | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP);

    if (!bgfx::isValid(frameBuffer) || !bgfx::isValid(readBack)) {
        probe.detail = "could not create a 3840x2160 RGBA16F render target";
    } else {
        // 0x336699FF is 0.2, 0.4, 0.6, 1.0 in every channel order we might get back.
        bgfx::setViewFrameBuffer(kView, frameBuffer);
        bgfx::setViewRect(kView, 0, 0, kWidth, kHeight);
        bgfx::setViewClear(kView, BGFX_CLEAR_COLOR, 0x336699FF, 1.0f, 0);
        bgfx::touch(kView);
        bgfx::blit(kView + 1, readBack, 0, 0, target);

        const AutoreleasePool framePool;
        std::vector<std::uint16_t> pixels(static_cast<std::size_t>(kWidth) * kHeight * 4);
        const std::uint32_t readyFrame = bgfx::readTexture(readBack, pixels.data());
        std::uint32_t frame = bgfx::frame();
        for (int guard = 0; frame < readyFrame && guard < 16; ++guard) frame = bgfx::frame();

        if (frame < readyFrame) {
            probe.detail = "the read-back never completed";
        } else {
            const std::size_t center = (static_cast<std::size_t>(kHeight / 2) * kWidth + kWidth / 2) * 4;
            const std::size_t last = pixels.size() - 4;
            const float expected[4] = {0.2f, 0.4f, 0.6f, 1.0f};
            bool match = true;
            for (const std::size_t at : {std::size_t{0}, center, last}) {
                for (int c = 0; c < 4; ++c) {
                    if (std::fabs(halfToFloat(pixels[at + c]) - expected[c]) > 0.004f) match = false;
                }
            }
            probe.ok = match;
            probe.detail = match ? "rendered and read back 3840x2160 RGBA16F"
                                 : "3840x2160 RGBA16F read-back returned the wrong pixels";
        }
    }

    bgfx::setViewFrameBuffer(kView, BGFX_INVALID_HANDLE);
    if (bgfx::isValid(frameBuffer)) bgfx::destroy(frameBuffer);
    if (bgfx::isValid(target)) bgfx::destroy(target);
    if (bgfx::isValid(readBack)) bgfx::destroy(readBack);
    bgfx::frame();
    return probe;
}

}  // namespace tbr
