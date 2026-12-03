// Dear ImGui renderer for bgfx. Supports the dynamic font atlas introduced in
// ImGui 1.92 (textures created and updated on request) and large meshes.
#pragma once

#include <bgfx/bgfx.h>
#include <imgui.h>

namespace tbr::imgui_bgfx {

/// Call after ImGui::CreateContext() and bgfx::init(). Draws into `view`.
bool init(bgfx::ViewId view);
void shutdown();

/// Submits the frame's draw data. Call after ImGui::Render().
void render(ImDrawData* drawData);

/// Wraps a bgfx texture so it can be passed to ImGui::Image().
[[nodiscard]] ImTextureID textureId(bgfx::TextureHandle handle);

}  // namespace tbr::imgui_bgfx
