#pragma once
/**
 * @file        native/scene_capture.h
 * @brief       RenderWare 4.5 scene capture above PM4 for The Simpsons Game
 *
 * Captures RenderWare camera state and EA 0x3C43A23D mesh submissions on the
 * game thread into a double-buffered NativeFrameScene consumed by the render
 * thread's nrhi pipeline. Strictly no-op when original_console_mode is enabled
 * or the native guest renderer is inactive.
 */

#include <array>
#include <cstdint>
#include <vector>

namespace rex {
class Runtime;
}

namespace simpsons::native {

struct CapturedCamera {
  bool valid = false;
  std::array<float, 16> world_ltm{};  // Row-major RwMatrix LTM of the RwCamera's RwFrame
  float view_window_x = 0.5f;
  float view_window_y = 0.28125f;
  float near_plane = 0.1f;
  float far_plane = 2000.0f;
  uint32_t raster_width = 1280;
  uint32_t raster_height = 720;
};

struct CapturedMeshAlloc {
  uint32_t alloc_addr = 0;
  uint32_t vertex_bytes_addr = 0;
  uint32_t vertex_byte_size = 0;
  uint32_t vertex_stride = 0;
  uint32_t decl_addr = 0;
  uint32_t decl_count = 0;
  uint32_t index_bytes_addr = 0;
  uint32_t index_byte_size = 0;
  uint32_t index_format = 0;
};

struct CapturedDrawItem {
  CapturedMeshAlloc mesh;
  std::array<float, 16> world{};  // Row-major 4x4 affine world matrix
  float base_color[4] = {0.9f, 0.85f, 0.3f, 1.0f};
  uint32_t object_id = 0;
  uint32_t prim_type = 4;    // 4 = triangle list, 5/6 = triangle strip
  int32_t base_vertex = 0;
  uint32_t start_index = 0;
  uint32_t prim_count = 0;
  bool skinned = false;
};

struct NativeFrameScene {
  uint64_t sequence = 0;
  CapturedCamera camera;
  std::vector<CapturedDrawItem> draws;
};

void InitSceneCapture(rex::Runtime* runtime);
void ShutdownSceneCapture();

// Copies the most recently captured scene into `out` and advances the capture
// bucket for the next game frame. Returns true if a non-empty valid scene was
// obtained.
bool ConsumeCapturedScene(NativeFrameScene& out);

// Returns the guest memory base pointer registered by InitSceneCapture.
const uint8_t* GetGuestMemBase();
bool IsGuestRangeReadable(uint32_t addr, uint32_t size);

}  // namespace simpsons::native
