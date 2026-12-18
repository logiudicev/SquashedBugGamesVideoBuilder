#include "app/StudioApp.hpp"

#include "app/Editor.hpp"
#include "core/AutoreleasePool.hpp"
#include "core/BrandConfig.hpp"
#include "core/CrashLog.hpp"
#include "core/Log.hpp"
#include "core/OutputPreset.hpp"
#include "core/PathText.hpp"
#include "platform/Resources.hpp"
#include "render/GpuDevice.hpp"
#include "ui/ImGuiBgfx.hpp"
#include "version.hpp"

#include <SDL3/SDL.h>
#include <bgfx/bgfx.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cfloat>
#include <cstdarg>
#include <cstdlib>
#include <cstdint>
#include <string>
#include <vector>

namespace tbr {
namespace {

namespace fs = std::filesystem;

constexpr bgfx::ViewId kClearView = 0;
constexpr bgfx::ViewId kImGuiView = 255;

/// bgfx calls this when a requested screenshot is ready.
struct Callbacks : bgfx::CallbackI {
    fs::path screenshotPath;
    bool screenshotSaved = false;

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
    void screenShot(const char*, std::uint32_t width, std::uint32_t height, std::uint32_t pitch, const void* data,
                    std::uint32_t, bool yflip) override {
        // bgfx hands back BGRA; SDL calls that byte order ARGB8888 on little-endian machines.
        SDL_Surface* surface = SDL_CreateSurfaceFrom(static_cast<int>(width), static_cast<int>(height),
                                                     SDL_PIXELFORMAT_ARGB8888, const_cast<void*>(data),
                                                     static_cast<int>(pitch));
        if (!surface) return;
        if (yflip) SDL_FlipSurface(surface, SDL_FLIP_VERTICAL);
        SDL_Surface* opaque = SDL_ConvertSurface(surface, SDL_PIXELFORMAT_XRGB8888);
        if (opaque) {
            screenshotSaved = SDL_SavePNG(opaque, pathToUtf8(screenshotPath).c_str());
            SDL_DestroySurface(opaque);
        }
        SDL_DestroySurface(surface);
    }
    void captureBegin(std::uint32_t, std::uint32_t, std::uint32_t, bgfx::TextureFormat::Enum, bool) override {}
    void captureEnd() override {}
    void captureFrame(const void*, std::uint32_t) override {}
};

ImFont* loadFont(const fs::path& file, float size) {
    std::error_code ec;
    if (file.empty() || !fs::is_regular_file(file, ec)) return nullptr;
    return ImGui::GetIO().Fonts->AddFontFromFileTTF(pathToUtf8(file).c_str(), size);
}

void applyTheme(const BrandConfig* brand, float scale) {
    ImGuiStyle& style = ImGui::GetStyle();
    style = ImGuiStyle();
    ImGui::StyleColorsDark(&style);
    style.WindowRounding = 6.0f;
    style.ChildRounding = 4.0f;
    style.FrameRounding = 4.0f;
    style.GrabRounding = 4.0f;
    style.TabRounding = 4.0f;
    style.WindowBorderSize = 1.0f;
    style.FramePadding = ImVec2(8, 5);
    style.ItemSpacing = ImVec2(8, 6);
    style.CellPadding = ImVec2(8, 4);
    style.WindowPadding = ImVec2(12, 10);

    const Color accentColor = brand ? brand->primary : Color{0xC8, 0x10, 0x2E, 0xFF};
    const ImVec4 accent(accentColor.r / 255.0f, accentColor.g / 255.0f, accentColor.b / 255.0f, 1.0f);
    const auto tint = [&](float alpha) { return ImVec4(accent.x, accent.y, accent.z, alpha); };
    ImVec4* colors = style.Colors;
    colors[ImGuiCol_WindowBg] = ImVec4(0.086f, 0.090f, 0.102f, 1.0f);
    colors[ImGuiCol_ChildBg] = ImVec4(0.070f, 0.074f, 0.084f, 1.0f);
    colors[ImGuiCol_PopupBg] = ImVec4(0.105f, 0.110f, 0.125f, 0.98f);
    colors[ImGuiCol_MenuBarBg] = ImVec4(0.066f, 0.070f, 0.080f, 1.0f);
    colors[ImGuiCol_TitleBg] = ImVec4(0.066f, 0.070f, 0.080f, 1.0f);
    colors[ImGuiCol_TitleBgActive] = ImVec4(0.105f, 0.110f, 0.125f, 1.0f);
    colors[ImGuiCol_FrameBg] = ImVec4(0.145f, 0.150f, 0.170f, 1.0f);
    colors[ImGuiCol_FrameBgHovered] = ImVec4(0.190f, 0.196f, 0.220f, 1.0f);
    colors[ImGuiCol_FrameBgActive] = ImVec4(0.230f, 0.236f, 0.262f, 1.0f);
    colors[ImGuiCol_Border] = ImVec4(0.20f, 0.21f, 0.24f, 1.0f);
    colors[ImGuiCol_TableRowBgAlt] = ImVec4(1.0f, 1.0f, 1.0f, 0.025f);
    colors[ImGuiCol_Header] = tint(0.35f);
    colors[ImGuiCol_HeaderHovered] = tint(0.50f);
    colors[ImGuiCol_HeaderActive] = tint(0.65f);
    colors[ImGuiCol_Button] = tint(0.55f);
    colors[ImGuiCol_ButtonHovered] = tint(0.75f);
    colors[ImGuiCol_ButtonActive] = tint(0.95f);
    colors[ImGuiCol_CheckMark] = tint(1.0f);
    colors[ImGuiCol_SliderGrab] = tint(0.80f);
    colors[ImGuiCol_SliderGrabActive] = tint(1.0f);
    colors[ImGuiCol_Tab] = ImVec4(0.105f, 0.110f, 0.125f, 1.0f);
    colors[ImGuiCol_TabHovered] = tint(0.55f);
    colors[ImGuiCol_TabSelected] = tint(0.40f);
    colors[ImGuiCol_TabSelectedOverline] = tint(1.0f);
    colors[ImGuiCol_TabDimmed] = ImVec4(0.086f, 0.090f, 0.102f, 1.0f);
    colors[ImGuiCol_TabDimmedSelected] = ImVec4(0.145f, 0.150f, 0.170f, 1.0f);
    colors[ImGuiCol_DockingPreview] = tint(0.45f);
    colors[ImGuiCol_SeparatorHovered] = tint(0.60f);
    colors[ImGuiCol_SeparatorActive] = tint(0.90f);
    colors[ImGuiCol_ResizeGrip] = tint(0.25f);
    colors[ImGuiCol_ResizeGripHovered] = tint(0.60f);
    colors[ImGuiCol_ResizeGripActive] = tint(0.90f);
    colors[ImGuiCol_TextSelectedBg] = tint(0.45f);
    colors[ImGuiCol_NavCursor] = tint(1.0f);

    style.ScaleAllSizes(scale);
    style.FontScaleDpi = scale;
}

}  // namespace

int runStudio(const StudioOptions& options) {
    chooseDisplayBackend();
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        log::error("SDL could not open a display: {}", SDL_GetError());
        return 1;
    }
    log::info("Display: {}", SDL_GetCurrentVideoDriver() ? SDL_GetCurrentVideoDriver() : "unknown");
    SDL_Window* window = SDL_CreateWindow("TBR Trailer Studio", 1600, 900,
                                          SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!window) {
        log::error("SDL could not create a window: {}", SDL_GetError());
        SDL_Quit();
        return 1;
    }

    static Callbacks callbacks;
    callbacks.screenshotPath = options.screenshot;
    int exitCode = 0;
    {
        GpuDevice device;
        if (const std::string error = device.init(window, options.backend, true, &callbacks); !error.empty()) {
            log::error("{}", error);
            SDL_DestroyWindow(window);
            SDL_Quit();
            return 1;
        }
        log::info("GPU backend: {}", device.rendererName());
        bgfx::setViewClear(kClearView, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, 0x101114FF, 1.0f, 0);

        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_DockingEnable;
        io.ConfigWindowsMoveFromTitleBarOnly = true;
        // Layout is rebuilt by the program; a stale imgui.ini must not fight it.
        io.IniFilename = nullptr;

        Editor editor(options, window);
        // A run that ends without getting back here crashed (or was killed): the next start says so.
        const bool markRun = options.screenshot.empty();
        if (markRun) {
            if (const auto previous = markRunStarted(logFolder(), log::currentFile())) editor.lastRunCrashed(*previous);
        }

        // Window coordinates are points on macOS and pixels elsewhere; this is
        // the factor between ImGui's coordinate space and a comfortable size.
        const auto uiScale = [&] {
            const float density = SDL_GetWindowPixelDensity(window);
            const float display = SDL_GetWindowDisplayScale(window);
            return (density > 0.0f && display > 0.0f) ? display / density : 1.0f;
        };
        float scale = uiScale();
        applyTheme(editor.brand(), scale);

        editor.fonts.ui = loadFont(options.root / "assets" / "fonts" / "Inter" / "Inter-Variable.ttf", 16.0f);
        if (!editor.fonts.ui) editor.fonts.ui = io.Fonts->AddFontDefault();
        io.FontDefault = editor.fonts.ui;

        ImGui_ImplSDL3_InitForOther(window);
        if (!imgui_bgfx::init(kImGuiView)) {
            log::error("could not create the interface shaders for the {} backend", device.rendererName());
            exitCode = 1;
        }

        std::string lastTitle;
        bool quit = exitCode != 0;
        int frames = 0;
        bool screenshotRequested = false;
        float appliedZoom = 1.0f;
        int lively = 12;  // frames still to draw at full rate after the last input
        // TBR_FRAME_TIMES=1 logs where each frame's time goes, for performance work.
        const bool frameTimes = std::getenv("TBR_FRAME_TIMES") != nullptr;
        double timeUi = 0, timeDraw = 0, timeGpu = 0, worstUi = 0, worstGpu = 0;
        int timedFrames = 0;
        const auto seconds = [](std::uint64_t from) { return static_cast<double>(SDL_GetPerformanceCounter() - from) / static_cast<double>(SDL_GetPerformanceFrequency()); };
        while (!quit) {
            const AutoreleasePool framePool;  // macOS: free this frame's system objects
            SDL_Event event;
            while (SDL_PollEvent(&event)) {
                lively = 12;
                ImGui_ImplSDL3_ProcessEvent(&event);
                // Closing goes through the editor so unsaved work can be kept.
                if (event.type == SDL_EVENT_QUIT) editor.requestQuit();
                if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && event.window.windowID == SDL_GetWindowID(window)) {
                    editor.requestQuit();
                }
                if (event.type == SDL_EVENT_DROP_FILE && event.drop.data) editor.fileDropped(event.drop.data);
                if (event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
                    device.resize(event.window.data1, event.window.data2);
                }
                if (event.type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED) {
                    scale = uiScale();
                    applyTheme(editor.brand(), scale * appliedZoom);
                }
            }
            if (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED) {
                SDL_Delay(50);
                continue;
            }

            int pixelWidth = 0, pixelHeight = 0;
            SDL_GetWindowSizeInPixels(window, &pixelWidth, &pixelHeight);
            bgfx::setViewRect(kClearView, 0, 0, static_cast<std::uint16_t>(pixelWidth),
                              static_cast<std::uint16_t>(pixelHeight));
            bgfx::touch(kClearView);

            // The user's choice of text size (View menu) multiplies the display's own.
            if (editor.interfaceZoom() != appliedZoom) {
                appliedZoom = editor.interfaceZoom();
                applyTheme(editor.brand(), scale * appliedZoom);
            }
            ImGui_ImplSDL3_NewFrame();
            ImGui::NewFrame();
            const std::uint64_t uiStart = SDL_GetPerformanceCounter();
            // An error thrown anywhere in the interface must not close the
            // program and lose work: the frame is abandoned, the interface's
            // own state is put back in order, and the work is backed up.
            ImGuiErrorRecoveryState recovery;
            ImGui::ErrorRecoveryStoreState(&recovery);
            try {
                editor.frame(device.rendererName(), quit);
            } catch (const std::exception& e) {
                ImGui::ErrorRecoveryTryToRecoverState(&recovery);
                editor.recoverFromError(e.what());
            } catch (...) {
                ImGui::ErrorRecoveryTryToRecoverState(&recovery);
                editor.recoverFromError("an unknown error");
            }
            const double uiTime = seconds(uiStart);
            if (frames == 3 && !options.screenshotPanel.empty()) ImGui::SetWindowFocus(options.screenshotPanel.c_str());
            if (const std::string title = editor.windowTitle(); title != lastTitle) {
                SDL_SetWindowTitle(window, title.c_str());
                lastTitle = title;
            }
            const std::uint64_t drawStart = SDL_GetPerformanceCounter();
            ImGui::Render();
            imgui_bgfx::render(ImGui::GetDrawData());
            const double drawTime = seconds(drawStart);

            ++frames;
            if (!options.screenshot.empty()) {
                // Give the layout a few frames to settle, then capture and leave.
                if (frames == 2 && options.autoPlay) editor.startPlayback();
                if (frames == options.screenshotFrame && !screenshotRequested) {
                    bgfx::requestScreenShot(BGFX_INVALID_HANDLE, "window");
                    screenshotRequested = true;
                }
                if (callbacks.screenshotSaved || frames > options.screenshotFrame + 120) quit = true;
            }
            const std::uint64_t gpuStart = SDL_GetPerformanceCounter();
            bgfx::frame();
            // Nothing moving and nothing touched: sleep until something happens
            // (or a tenth of a second passes) instead of redrawing an unchanged
            // window sixty times a second. Keeps an idle editor off the CPU and GPU.
            if (options.screenshot.empty() && !editor.animating() && --lively <= 0) {
                lively = 0;
                SDL_WaitEventTimeout(nullptr, 100);
            }
            if (frameTimes) {
                const double gpuTime = seconds(gpuStart);
                timeUi += uiTime, timeDraw += drawTime, timeGpu += gpuTime;
                worstUi = std::max(worstUi, uiTime), worstGpu = std::max(worstGpu, gpuTime);
                if (++timedFrames == 120) {
                    log::info("frame times over 120 frames: interface {:.1f} ms (worst {:.1f}), drawing {:.1f} ms, GPU and wait {:.1f} ms (worst {:.1f}); "
                              "gaps in the sound so far: {}",
                              timeUi / 120 * 1000, worstUi * 1000, timeDraw / 120 * 1000, timeGpu / 120 * 1000, worstGpu * 1000, editor.soundGaps());
                    timeUi = timeDraw = timeGpu = worstUi = worstGpu = 0;
                    timedFrames = 0;
                }
            }
        }
        if (!options.screenshot.empty() && !callbacks.screenshotSaved) {
            log::error("could not save a screenshot to {}", pathToUtf8(options.screenshot));
            exitCode = 1;
        }

        if (markRun) markRunEnded();
        editor.releaseGpu();
        imgui_bgfx::shutdown();
        ImGui_ImplSDL3_Shutdown();
        ImGui::DestroyContext();
        device.shutdown();
    }
    SDL_DestroyWindow(window);
    SDL_Quit();
    return exitCode;
}

}  // namespace tbr
