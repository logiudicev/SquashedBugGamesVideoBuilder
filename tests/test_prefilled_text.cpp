#include "app/PrefilledText.hpp"

#include <catch2/catch_test_macros.hpp>
#include <imgui.h>

#include <string>

using namespace tbr;

namespace {

/// A window with one box, used the way a person does: with the mouse and keys.
struct Box {
    std::string own;
    std::string automatic = "Crazy Boss Battle";
    int changes = 0;
    ImVec2 at{};

    Box() {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = {800, 600};
        io.ConfigInputTrickleEventQueue = false;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        frame();
        frame();
    }
    ~Box() { ImGui::DestroyContext(); }

    void frame() {
        ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize({600, 400});
        ImGui::Begin("window");
        if (prefilledText("Song", automatic, own)) ++changes;
        at = {ImGui::GetItemRectMin().x + 20, ImGui::GetItemRectMin().y + 8};
        ImGui::End();
        ImGui::Render();
    }
    void click(ImVec2 where) {
        ImGuiIO& io = ImGui::GetIO();
        io.AddMousePosEvent(where.x, where.y);
        frame();
        io.AddMouseButtonEvent(0, true);
        frame();
        io.AddMouseButtonEvent(0, false);
        frame();
    }
    void press(ImGuiKey key, int times = 1) {
        for (int i = 0; i < times; ++i) {
            ImGui::GetIO().AddKeyEvent(key, true);
            frame();
            ImGui::GetIO().AddKeyEvent(key, false);
            frame();
        }
    }
    void type(const char* text) {
        ImGui::GetIO().AddInputCharactersUTF8(text);
        frame();
    }
    void leave() {
        click({500, 350});
        frame();
    }
};

}  // namespace

TEST_CASE("the name already in a box can be edited, not only replaced", "[app]") {
    Box box;
    box.click(box.at);
    CHECK(box.own.empty());  // looking is not changing
    box.press(ImGuiKey_End);
    box.press(ImGuiKey_Backspace, 6);
    box.type("Fight");
    CHECK(box.own == "Crazy Boss Fight");
    box.leave();
    CHECK(box.own == "Crazy Boss Fight");
}

TEST_CASE("clearing a box brings its default back", "[app]") {
    Box box;
    box.own = "Mine";
    box.frame();
    box.click(box.at);
    box.press(ImGuiKey_End);
    box.press(ImGuiKey_Backspace, 4);
    CHECK(box.own.empty());
    box.type("New");  // the box stayed empty while it was being typed in
    CHECK(box.own == "New");
    box.press(ImGuiKey_Backspace, 3);
    box.leave();
    CHECK(box.own.empty());
    const int before = box.changes;
    box.click(box.at);
    box.leave();
    CHECK(box.changes == before);
}
