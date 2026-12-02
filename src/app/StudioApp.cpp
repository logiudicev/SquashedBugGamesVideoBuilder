#include "app/StudioApp.hpp"

#include "app/Doctor.hpp"
#include "core/BrandConfig.hpp"
#include "core/Log.hpp"
#include "core/OutputPreset.hpp"
#include "core/PathText.hpp"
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

ImU32 toImColor(Color c, float alpha = 1.0f) {
    return IM_COL32(c.r, c.g, c.b, static_cast<int>(static_cast<float>(c.a) * alpha));
}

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

struct Fonts {
    ImFont* ui = nullptr;
    ImFont* display = nullptr;
    ImFont* body = nullptr;
};

struct Ui {
    StudioOptions options;
    BrandLoadResult brand;
    std::vector<Check> checks;
    Fonts fonts;
    int presetIndex = 0;
    int ctaIndex = 0;
    bool showSafeFrame = true;
    bool layoutBuilt = false;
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

void reloadBrand(Ui& ui) {
    ui.brand = loadBrandConfig(ui.options.brandFile);
    if (ui.brand.ok()) {
        ui.ctaIndex = static_cast<int>(ui.brand.config->defaultCallToAction);
        for (const std::string& warning : ui.brand.warnings) log::warn("brand profile: {}", warning);
    } else {
        log::error("brand profile: {}", ui.brand.error);
    }
}

/// Draws `text` centred on `centre.x`, with the brand's shadow colour behind it.
void drawTitle(ImDrawList* draw, ImFont* font, float size, ImVec2 centre, ImU32 colour, ImU32 shadow,
               const std::string& text) {
    if (text.empty() || size < 4.0f) return;
    if (!font) font = ImGui::GetFont();
    const ImVec2 extent = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text.c_str());
    const ImVec2 at(centre.x - extent.x * 0.5f, centre.y - extent.y * 0.5f);
    const float offset = std::max(1.0f, size * 0.06f);
    draw->AddText(font, size, ImVec2(at.x + offset, at.y + offset), shadow, text.c_str());
    draw->AddText(font, size, at, colour, text.c_str());
}

void viewportPanel(Ui& ui) {
    ImGui::Begin("End Card Preview");
    const auto presets = outputPresets();
    const OutputPreset& preset = presets[static_cast<std::size_t>(ui.presetIndex)];

    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 16);
    if (ImGui::BeginCombo("Format", std::string(preset.label).c_str())) {
        for (int i = 0; i < static_cast<int>(presets.size()); ++i) {
            const std::string label(presets[static_cast<std::size_t>(i)].label);
            if (ImGui::Selectable(label.c_str(), i == ui.presetIndex)) ui.presetIndex = i;
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    ImGui::Checkbox("Title-safe guide", &ui.showSafeFrame);
    ImGui::SameLine();
    ImGui::TextDisabled("%d x %d  -  %s", preset.width, preset.height, std::string(preset.platforms).c_str());

    const ImVec2 available = ImGui::GetContentRegionAvail();
    if (available.x > 32 && available.y > 32) {
        const float fit = std::min(available.x / static_cast<float>(preset.width),
                                   available.y / static_cast<float>(preset.height));
        const ImVec2 size(static_cast<float>(preset.width) * fit, static_cast<float>(preset.height) * fit);
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const ImVec2 min(origin.x + (available.x - size.x) * 0.5f, origin.y + (available.y - size.y) * 0.5f);
        const ImVec2 max(min.x + size.x, min.y + size.y);
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(min, max, IM_COL32(8, 8, 10, 255));

        if (ui.brand.ok()) {
            const BrandConfig& brand = *ui.brand.config;
            draw->AddRectFilledMultiColor(ImVec2(min.x, min.y + size.y * 0.55f), max, toImColor(brand.primary, 0.0f),
                                          toImColor(brand.primary, 0.0f), toImColor(brand.primary, 0.30f),
                                          toImColor(brand.primary, 0.30f));
            // Sizes are fractions of the shorter side so every format reads the same.
            const float unit = std::min(size.x, size.y);
            const float centreX = min.x + size.x * 0.5f;
            draw->PushClipRect(min, max, true);
            float titleSize = unit * 0.16f;
            ImFont* display = ui.fonts.display ? ui.fonts.display : ImGui::GetFont();
            const float titleWidth = display->CalcTextSizeA(titleSize, FLT_MAX, 0.0f, brand.gameTitle.c_str()).x;
            if (titleWidth > size.x * 0.84f) titleSize *= size.x * 0.84f / titleWidth;
            drawTitle(draw, display, titleSize, ImVec2(centreX, min.y + size.y * 0.40f), toImColor(brand.text),
                      toImColor(brand.shadow), brand.gameTitle);
            const std::string& cta = brand.callsToAction[static_cast<std::size_t>(ui.ctaIndex)];
            drawTitle(draw, ui.fonts.body, unit * 0.055f, ImVec2(centreX, min.y + size.y * 0.40f + titleSize * 0.95f),
                      toImColor(brand.secondary), toImColor(brand.shadow), cta);
            drawTitle(draw, ui.fonts.body, unit * 0.030f, ImVec2(centreX, max.y - size.y * 0.085f),
                      toImColor(brand.text, 0.75f), toImColor(brand.shadow), brand.studioName);
            draw->PopClipRect();
        }
        if (ui.showSafeFrame) {
            // The conventional 90 % action-safe and 80 % title-safe rectangles.
            for (const float inset : {0.05f, 0.10f}) {
                draw->AddRect(ImVec2(min.x + size.x * inset, min.y + size.y * inset),
                              ImVec2(max.x - size.x * inset, max.y - size.y * inset), IM_COL32(255, 255, 255, 60));
            }
        }
        draw->AddRect(min, max, IM_COL32(255, 255, 255, 40));
        ImGui::Dummy(available);
    }
    ImGui::End();
}

void colorRow(const char* label, Color color) {
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::TextUnformatted(label);
    ImGui::TableNextColumn();
    ImGui::ColorButton(label, ImVec4(color.r / 255.0f, color.g / 255.0f, color.b / 255.0f, color.a / 255.0f),
                       ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_AlphaPreview,
                       ImVec2(ImGui::GetFontSize() * 1.4f, ImGui::GetFontSize()));
    ImGui::SameLine();
    ImGui::TextUnformatted(toHexColor(color).c_str());
}

void textRow(const char* label, const std::string& value) {
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::TextUnformatted(label);
    ImGui::TableNextColumn();
    if (value.empty()) {
        ImGui::TextDisabled("not set");
    } else {
        ImGui::TextWrapped("%s", value.c_str());
    }
}

void brandPanel(Ui& ui) {
    ImGui::Begin("Brand Profile");
    ImGui::TextDisabled("%s", pathToUtf8(ui.options.brandFile).c_str());
    if (ImGui::Button("Reload from disk")) reloadBrand(ui);
    ImGui::Separator();

    if (!ui.brand.ok()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.45f, 0.40f, 1.0f));
        ImGui::TextWrapped("%s", ui.brand.error.c_str());
        ImGui::PopStyleColor();
        ImGui::End();
        return;
    }
    const BrandConfig& brand = *ui.brand.config;
    for (const std::string& warning : ui.brand.warnings) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.78f, 0.35f, 1.0f));
        ImGui::TextWrapped("%s", warning.c_str());
        ImGui::PopStyleColor();
    }
    if (ImGui::BeginTable("brand", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("key", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 8);
        ImGui::TableSetupColumn("value");
        textRow("Studio", brand.studioName);
        textRow("Game", brand.gameTitle);
        textRow("Tagline", brand.tagline);
        textRow("Studio logo", pathToUtf8(brand.studioLogo));
        textRow("Game logo", pathToUtf8(brand.gameLogo));
        textRow("Display font", pathToUtf8(brand.displayFont.filename()));
        textRow("Body font", pathToUtf8(brand.bodyFont.filename()));
        textRow("Default LUT", pathToUtf8(brand.defaultLut));
        colorRow("Primary", brand.primary);
        colorRow("Secondary", brand.secondary);
        colorRow("Text", brand.text);
        colorRow("Shadow", brand.shadow);
        ImGui::EndTable();
    }
    ImGui::SeparatorText("Call to action");
    for (int i = 0; i < static_cast<int>(brand.callsToAction.size()); ++i) {
        ImGui::RadioButton(brand.callsToAction[static_cast<std::size_t>(i)].c_str(), &ui.ctaIndex, i);
    }
    if (!brand.featureCallouts.empty()) {
        ImGui::SeparatorText("Feature callouts");
        for (const std::string& callout : brand.featureCallouts) ImGui::BulletText("%s", callout.c_str());
    }
    ImGui::End();
}

void checksPanel(Ui& ui) {
    ImGui::Begin("System Check");
    int failed = 0, warned = 0;
    for (const Check& check : ui.checks) {
        failed += check.status == CheckStatus::Failed;
        warned += check.status == CheckStatus::Warning;
    }
    ImGui::Text("%d checks, %d failed, %d warnings", static_cast<int>(ui.checks.size()), failed, warned);
    ImGui::SameLine();
    if (ImGui::SmallButton("Run again")) ui.checks = runSystemChecks({ui.options.root, ui.options.brandFile});
    if (ImGui::BeginTable("checks", 4,
                          ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable |
                              ImGuiTableFlags_BordersInnerV)) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 3);
        ImGui::TableSetupColumn("Area", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 6);
        ImGui::TableSetupColumn("Item", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 16);
        ImGui::TableSetupColumn("Detail");
        ImGui::TableHeadersRow();
        for (const Check& check : ui.checks) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            switch (check.status) {
                case CheckStatus::Ok: ImGui::TextColored(ImVec4(0.45f, 0.85f, 0.50f, 1.0f), "ok"); break;
                case CheckStatus::Warning: ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.35f, 1.0f), "warn"); break;
                case CheckStatus::Failed: ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.40f, 1.0f), "FAIL"); break;
            }
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(check.group.c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(check.name.c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(check.detail.c_str());
        }
        ImGui::EndTable();
    }
    ImGui::End();
}

void presetsPanel(Ui& ui) {
    ImGui::Begin("Output Formats");
    if (ImGui::BeginTable("presets", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("Format");
        ImGui::TableSetupColumn("Pixels");
        ImGui::TableSetupColumn("Id");
        ImGui::TableSetupColumn("Published to");
        ImGui::TableHeadersRow();
        const auto presets = outputPresets();
        for (int i = 0; i < static_cast<int>(presets.size()); ++i) {
            const OutputPreset& preset = presets[static_cast<std::size_t>(i)];
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (ImGui::Selectable(std::string(preset.label).c_str(), i == ui.presetIndex,
                                  ImGuiSelectableFlags_SpanAllColumns)) {
                ui.presetIndex = i;
            }
            ImGui::TableNextColumn();
            ImGui::Text("%d x %d", preset.width, preset.height);
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", std::string(preset.id).c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(std::string(preset.platforms).c_str());
        }
        ImGui::EndTable();
    }
    ImGui::End();
}

void buildDefaultLayout(ImGuiID dockspace, ImVec2 size) {
    ImGui::DockBuilderRemoveNode(dockspace);
    ImGui::DockBuilderAddNode(dockspace, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockspace, size);
    ImGuiID centre = dockspace;
    const ImGuiID right = ImGui::DockBuilderSplitNode(centre, ImGuiDir_Right, 0.27f, nullptr, &centre);
    const ImGuiID bottom = ImGui::DockBuilderSplitNode(centre, ImGuiDir_Down, 0.36f, nullptr, &centre);
    ImGui::DockBuilderDockWindow("End Card Preview", centre);
    ImGui::DockBuilderDockWindow("Brand Profile", right);
    ImGui::DockBuilderDockWindow("System Check", bottom);
    ImGui::DockBuilderDockWindow("Output Formats", bottom);
    ImGui::DockBuilderFinish(dockspace);
}

void drawUi(Ui& ui, const GpuDevice& device, bool& quit) {
    if (ImGui::BeginMainMenuBar()) {
        if (ImGui::BeginMenu("File")) {
            if (ImGui::MenuItem("Reload brand profile")) reloadBrand(ui);
            ImGui::Separator();
            if (ImGui::MenuItem("Quit", "Ctrl+Q")) quit = true;
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("View")) {
            if (ImGui::MenuItem("Reset layout")) ui.layoutBuilt = false;
            ImGui::EndMenu();
        }
        const std::string status = std::string("TBR Trailer Studio ") + kVersionString + "  |  " + device.rendererName();
        ImGui::SameLine(ImGui::GetWindowWidth() - ImGui::CalcTextSize(status.c_str()).x -
                        ImGui::GetStyle().WindowPadding.x * 2.0f);
        ImGui::TextDisabled("%s", status.c_str());
        ImGui::EndMainMenuBar();
    }
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Q)) quit = true;

    const ImGuiID dockspace = ImGui::DockSpaceOverViewport(0, ImGui::GetMainViewport());
    if (!ui.layoutBuilt) {
        buildDefaultLayout(dockspace, ImGui::GetMainViewport()->WorkSize);
        ui.layoutBuilt = true;
    }
    viewportPanel(ui);
    brandPanel(ui);
    presetsPanel(ui);
    checksPanel(ui);
}

}  // namespace

int runStudio(const StudioOptions& options) {
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        log::error("SDL could not open a display: {}", SDL_GetError());
        return 1;
    }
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

        Ui ui;
        ui.options = options;
        reloadBrand(ui);
        ui.checks = runSystemChecks({options.root, options.brandFile});

        // Window coordinates are points on macOS and pixels elsewhere; this is
        // the factor between ImGui's coordinate space and a comfortable size.
        const auto uiScale = [&] {
            const float density = SDL_GetWindowPixelDensity(window);
            const float display = SDL_GetWindowDisplayScale(window);
            return (density > 0.0f && display > 0.0f) ? display / density : 1.0f;
        };
        float scale = uiScale();
        const BrandConfig* brand = ui.brand.ok() ? &*ui.brand.config : nullptr;
        applyTheme(brand, scale);

        ui.fonts.ui = loadFont(options.root / "assets" / "fonts" / "Inter" / "Inter-Variable.ttf", 16.0f);
        if (!ui.fonts.ui) ui.fonts.ui = io.Fonts->AddFontDefault();
        if (brand) {
            ui.fonts.display = loadFont(brand->displayFont, 64.0f);
            ui.fonts.body = loadFont(brand->bodyFont, 32.0f);
        }
        io.FontDefault = ui.fonts.ui;

        ImGui_ImplSDL3_InitForOther(window);
        if (!imgui_bgfx::init(kImGuiView)) {
            log::error("could not create the interface shaders for the {} backend", device.rendererName());
            exitCode = 1;
        }

        bool quit = exitCode != 0;
        int frames = 0;
        bool screenshotRequested = false;
        while (!quit) {
            SDL_Event event;
            while (SDL_PollEvent(&event)) {
                ImGui_ImplSDL3_ProcessEvent(&event);
                if (event.type == SDL_EVENT_QUIT) quit = true;
                if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && event.window.windowID == SDL_GetWindowID(window)) {
                    quit = true;
                }
                if (event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
                    device.resize(event.window.data1, event.window.data2);
                }
                if (event.type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED) {
                    scale = uiScale();
                    applyTheme(ui.brand.ok() ? &*ui.brand.config : nullptr, scale);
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

            ImGui_ImplSDL3_NewFrame();
            ImGui::NewFrame();
            drawUi(ui, device, quit);
            ImGui::Render();
            imgui_bgfx::render(ImGui::GetDrawData());

            ++frames;
            if (!options.screenshot.empty()) {
                // Give the layout a few frames to settle, then capture and leave.
                if (frames == 8 && !screenshotRequested) {
                    bgfx::requestScreenShot(BGFX_INVALID_HANDLE, "window");
                    screenshotRequested = true;
                }
                if (callbacks.screenshotSaved || frames > 120) quit = true;
            }
            bgfx::frame();
        }
        if (!options.screenshot.empty() && !callbacks.screenshotSaved) {
            log::error("could not save a screenshot to {}", pathToUtf8(options.screenshot));
            exitCode = 1;
        }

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
