#include "app/PrefilledText.hpp"

#include <imgui.h>
#include <imgui_stdlib.h>

namespace tbr {

bool prefilledText(const char* label, const std::string& automatic, std::string& own) {
    std::string text = own.empty() ? automatic : own;
    if (!ImGui::InputText(label, &text) || text == own) return false;
    own = text;
    return true;
}

}  // namespace tbr
