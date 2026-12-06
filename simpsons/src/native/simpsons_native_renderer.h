#pragma once
/**
 * @file        native/simpsons_native_renderer.h
 * @brief       Data-driven RenderWare 4.5 native scene renderer for The Simpsons Game
 */

#include <cstdint>

namespace rex {
class Runtime;
}
namespace rex::ui {
class ImGuiDrawer;
class Window;
}

namespace simpsons::native {

struct NativeRendererStats {
  bool active = false;
  bool served_last_frame = false;
  uint64_t native_frames_rendered = 0;
  uint32_t last_captured_draws = 0;
  uint32_t last_skinned_draws = 0;
  uint32_t last_drawn_triangles = 0;
  uint32_t last_overlay_batches = 0;
  uint32_t last_overlay_vertices = 0;
  uint32_t cached_meshes = 0;
  uint32_t cached_textures = 0;
  uint32_t msaa_samples = 1;
  uint32_t render_width = 0;
  uint32_t render_height = 0;
  uint32_t output_width = 0;
  uint32_t output_height = 0;
  const char* backend_name = "None";
};

// Registers the Simpsons Native Scene Renderer with rex::graphics and starts
// RenderWare 4.5 scene capture. Must NOT be called in original_console_mode.
void Init(rex::Runtime* runtime, rex::ui::Window* window, rex::ui::ImGuiDrawer* imgui_drawer);
void Shutdown();

NativeRendererStats GetStats();

}  // namespace simpsons::native
