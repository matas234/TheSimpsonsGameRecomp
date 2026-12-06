/**
 * @file        native/scene_capture.cpp
 * @brief       RenderWare 4.5 scene capture above PM4 for The Simpsons Game
 */

#include "scene_capture.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>

#include <rex/graphics/native_guest_renderer.h>
#include <rex/logging.h>
#include <rex/ppc.h>
#include <rex/runtime.h>
#include <rex/system/xmemory.h>

#include "../console_mode.h"
#include "../guest_memory.h"

// RenderWare 4.5 Xbox 360 mesh draw entry points (all call sub_826FF250):
//  - sub_82701220: primary static/material/alpha mesh draw
//  - sub_82700318: skinned character mesh draw
//  - sub_82701448: secondary/variant mesh draw
//  - sub_82701638: special/effect mesh draw
REX_EXTERN(__imp__sub_82701220);
REX_EXTERN(sub_82701220);
REX_EXTERN(__imp__sub_82700318);
REX_EXTERN(sub_82700318);
REX_EXTERN(__imp__sub_82701448);
REX_EXTERN(sub_82701448);
REX_EXTERN(__imp__sub_82701638);
REX_EXTERN(sub_82701638);

namespace simpsons::native {

namespace {

constexpr uint32_t kCameraManagerAddr = 0x82D08B10;
constexpr uint32_t kMgrCamera0Offset = 20;
constexpr uint32_t kMgrViewportCountOffset = 300;
constexpr uint32_t kCameraFrameOffset = 4;
constexpr uint32_t kCameraRasterOffset = 96;
constexpr uint32_t kCameraViewWinXOffset = 104;
constexpr uint32_t kCameraViewWinYOffset = 108;
constexpr uint32_t kCameraNearPlaneOffset = 128;
constexpr uint32_t kCameraFarPlaneOffset = 132;
constexpr uint32_t kRasterWidthOffset = 12;
constexpr uint32_t kRasterHeightOffset = 16;

constexpr uint32_t kFrameModellingOffset = 16;
constexpr uint32_t kFrameLtmOffset = 80;
constexpr uint32_t kAtomicFrameOffset = 4;
constexpr uint32_t kAtomicGeometryOffset = 24;
constexpr uint32_t kGeometryMaterialsOffset = 36;
constexpr uint32_t kMaterialColorOffset = 4;

constexpr size_t kMaxCapturedDrawsPerFrame = 4096;

rex::Runtime* g_runtime = nullptr;
std::atomic<bool> g_capture_ready{false};
std::mutex g_scene_mutex;
NativeFrameScene g_accumulating;
NativeFrameScene g_published;
uint64_t g_sequence = 0;

bool IsFinite(float v) {
  return std::isfinite(v) && std::fabs(v) < 1e7f;
}

bool LoadRwMatrix(const uint8_t* base, uint32_t addr, std::array<float, 16>& out) {
  if (!IsGuestRangeReadable(addr, 64)) {
    return false;
  }
  // RwMatrix layout: right(3f) + pad(u32), up(3f) + pad, at(3f) + pad, pos(3f) + pad
  const float rx = LoadGuestFloat(base, addr + 0);
  const float ry = LoadGuestFloat(base, addr + 4);
  const float rz = LoadGuestFloat(base, addr + 8);
  const float ux = LoadGuestFloat(base, addr + 16);
  const float uy = LoadGuestFloat(base, addr + 20);
  const float uz = LoadGuestFloat(base, addr + 24);
  const float ax = LoadGuestFloat(base, addr + 32);
  const float ay = LoadGuestFloat(base, addr + 36);
  const float az = LoadGuestFloat(base, addr + 40);
  const float px = LoadGuestFloat(base, addr + 48);
  const float py = LoadGuestFloat(base, addr + 52);
  const float pz = LoadGuestFloat(base, addr + 56);
  if (!IsFinite(rx) || !IsFinite(ry) || !IsFinite(rz) || !IsFinite(ux) || !IsFinite(uy) ||
      !IsFinite(uz) || !IsFinite(ax) || !IsFinite(ay) || !IsFinite(az) || !IsFinite(px) ||
      !IsFinite(py) || !IsFinite(pz)) {
    return false;
  }
  // Reject degenerate zero-basis matrices.
  const float basis_len_sq = rx * rx + ry * ry + rz * rz + uy * uy + az * az;
  if (basis_len_sq < 1e-6f) {
    return false;
  }
  out = {rx, ry, rz, 0.0f, ux, uy, uz, 0.0f, ax, ay, az, 0.0f, px, py, pz, 1.0f};
  return true;
}

void CaptureCameraLocked(const uint8_t* base, CapturedCamera& cam) {
  if (!IsGuestRangeReadable(kCameraManagerAddr, 4)) {
    return;
  }
  const uint32_t mgr = LoadGuestU32(base, kCameraManagerAddr);
  if (!mgr || !IsGuestRangeReadable(mgr, 312)) {
    return;
  }
  const uint32_t vp_count = LoadGuestU32(base, mgr + kMgrViewportCountOffset);
  if (vp_count == 0 || vp_count > 4) {
    return;
  }
  const uint32_t rw_cam = LoadGuestU32(base, mgr + kMgrCamera0Offset);
  if (!rw_cam || !IsGuestRangeReadable(rw_cam, 144)) {
    return;
  }
  const uint32_t frame = LoadGuestU32(base, rw_cam + kCameraFrameOffset);
  if (!frame) {
    return;
  }
  std::array<float, 16> ltm{};
  if (!LoadRwMatrix(base, frame + kFrameLtmOffset, ltm) &&
      !LoadRwMatrix(base, frame + kFrameModellingOffset, ltm)) {
    return;
  }
  const float vx = LoadGuestFloat(base, rw_cam + kCameraViewWinXOffset);
  const float vy = LoadGuestFloat(base, rw_cam + kCameraViewWinYOffset);
  if (!IsFinite(vx) || !IsFinite(vy) || vx <= 1e-4f || vy <= 1e-4f) {
    return;
  }
  float near_p = LoadGuestFloat(base, rw_cam + kCameraNearPlaneOffset);
  float far_p = LoadGuestFloat(base, rw_cam + kCameraFarPlaneOffset);
  if (!IsFinite(near_p) || near_p <= 1e-4f || near_p > 100.0f) {
    near_p = 0.1f;
  }
  if (!IsFinite(far_p) || far_p <= near_p + 1.0f) {
    far_p = 2500.0f;
  }

  cam.valid = true;
  cam.world_ltm = ltm;
  cam.view_window_x = vx;
  cam.view_window_y = vy;
  cam.near_plane = near_p;
  cam.far_plane = far_p;

  const uint32_t raster = LoadGuestU32(base, rw_cam + kCameraRasterOffset);
  if (raster && IsGuestRangeReadable(raster, 24)) {
    const uint32_t rw = LoadGuestU32(base, raster + kRasterWidthOffset);
    const uint32_t rh = LoadGuestU32(base, raster + kRasterHeightOffset);
    if (rw >= 64 && rw <= 4096 && rh >= 64 && rh <= 4096) {
      cam.raster_width = rw;
      cam.raster_height = rh;
    }
  }
}

void CaptureMeshSubmission(const uint8_t* base, uint32_t mesh_section, uint32_t atomic,
                           int32_t start_submesh, int32_t submesh_count, bool skinned) {
  if (!g_capture_ready.load(std::memory_order_acquire) || ConsoleAccurateMode() ||
      !rex::graphics::IsNativeRenderActive()) {
    return;
  }
  if (!mesh_section || !atomic || !IsGuestRangeReadable(mesh_section, 28) ||
      !IsGuestRangeReadable(atomic, 32)) {
    return;
  }

  const uint32_t alloc_addr = LoadGuestU32(base, mesh_section + 12);
  const uint32_t total_submeshes = LoadGuestU32(base, mesh_section + 16);
  const uint32_t submesh_array = LoadGuestU32(base, mesh_section + 20);
  if (!alloc_addr || !total_submeshes || total_submeshes > 512 || !submesh_array ||
      !IsGuestRangeReadable(alloc_addr, 48)) {
    return;
  }

  CapturedMeshAlloc alloc{};
  alloc.alloc_addr = alloc_addr;
  alloc.vertex_byte_size = LoadGuestU32(base, alloc_addr + 0);
  alloc.vertex_stride = LoadGuestU32(base, alloc_addr + 4);
  alloc.decl_count = LoadGuestU32(base, alloc_addr + 8);
  alloc.decl_addr = LoadGuestU32(base, alloc_addr + 12);
  alloc.vertex_bytes_addr = LoadGuestU32(base, alloc_addr + 16);
  alloc.index_byte_size = LoadGuestU32(base, alloc_addr + 20);
  alloc.index_format = LoadGuestU32(base, alloc_addr + 24);
  alloc.index_bytes_addr = LoadGuestU32(base, alloc_addr + 28);

  if (alloc.vertex_stride < 12 || alloc.vertex_stride > 256 || alloc.vertex_byte_size < 12 ||
      alloc.vertex_byte_size > (16u << 20) || alloc.decl_count == 0 || alloc.decl_count > 32 ||
      !alloc.decl_addr || !alloc.vertex_bytes_addr || alloc.index_byte_size < 6 ||
      alloc.index_byte_size > (16u << 20) || !alloc.index_bytes_addr) {
    return;
  }

  // Resolve RpAtomic's RwFrame world matrix (LTM at +80, fallback to modelling at +16).
  std::array<float, 16> world = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
  const uint32_t frame = LoadGuestU32(base, atomic + kAtomicFrameOffset);
  if (frame) {
    if (!LoadRwMatrix(base, frame + kFrameLtmOffset, world)) {
      LoadRwMatrix(base, frame + kFrameModellingOffset, world);
    }
  }

  const uint32_t geom = LoadGuestU32(base, atomic + kAtomicGeometryOffset);
  uint32_t mat_list = 0;
  if (geom && IsGuestRangeReadable(geom, 44)) {
    mat_list = LoadGuestU32(base, geom + kGeometryMaterialsOffset);
  }

  const uint32_t begin_idx = start_submesh < 0 ? 0u : uint32_t(start_submesh);
  const uint32_t end_idx =
      submesh_count < 0 ? total_submeshes
                        : std::min(total_submeshes, begin_idx + uint32_t(submesh_count));
  if (begin_idx >= end_idx) {
    return;
  }

  std::lock_guard<std::mutex> lock(g_scene_mutex);
  if (!g_accumulating.camera.valid) {
    CaptureCameraLocked(base, g_accumulating.camera);
  }

  for (uint32_t i = begin_idx; i < end_idx; ++i) {
    if (g_accumulating.draws.size() >= kMaxCapturedDrawsPerFrame) {
      break;
    }
    const uint32_t sub_addr = submesh_array + i * 36;
    if (!IsGuestRangeReadable(sub_addr, 28)) {
      continue;
    }
    const uint32_t mat_index = LoadGuestU32(base, sub_addr + 0);
    const uint32_t prim_type = LoadGuestU32(base, sub_addr + 12);
    const int32_t base_vertex = int32_t(LoadGuestU32(base, sub_addr + 16));
    const uint32_t start_index = LoadGuestU32(base, sub_addr + 20);
    const uint32_t prim_count = LoadGuestU32(base, sub_addr + 24);
    if (prim_count == 0 || prim_count > 500000) {
      continue;
    }

    CapturedDrawItem item{};
    item.mesh = alloc;
    item.world = world;
    item.object_id = (atomic ^ (mat_index * 2654435761u)) & 0xFFFFu;
    item.prim_type = prim_type;
    item.base_vertex = base_vertex;
    item.start_index = start_index;
    item.prim_count = prim_count;
    item.skinned = skinned;

    // Extract RpMaterial base RGBA color when available; otherwise derive a
    // clean deterministic Springfield pastel hue per material for clear visual parity.
    bool got_color = false;
    if (mat_list && mat_index < 256 && IsGuestRangeReadable(mat_list + mat_index * 4, 4)) {
      const uint32_t mat_ptr = LoadGuestU32(base, mat_list + mat_index * 4);
      if (mat_ptr && IsGuestRangeReadable(mat_ptr, 12)) {
        const uint8_t* rgba = GuestToHost(base, mat_ptr + kMaterialColorOffset);
        if (rgba[0] || rgba[1] || rgba[2]) {
          item.base_color[0] = float(rgba[0]) / 255.0f;
          item.base_color[1] = float(rgba[1]) / 255.0f;
          item.base_color[2] = float(rgba[2]) / 255.0f;
          item.base_color[3] = rgba[3] ? (float(rgba[3]) / 255.0f) : 1.0f;
          got_color = true;
        }
      }
    }
    if (!got_color) {
      const uint32_t h = (alloc_addr >> 4) ^ (mat_index * 0x9E3779B9u);
      item.base_color[0] = 0.45f + 0.45f * float((h >> 0) & 0xFF) / 255.0f;
      item.base_color[1] = 0.45f + 0.45f * float((h >> 8) & 0xFF) / 255.0f;
      item.base_color[2] = 0.40f + 0.45f * float((h >> 16) & 0xFF) / 255.0f;
      item.base_color[3] = 1.0f;
    }

    g_accumulating.draws.push_back(item);
  }
}

}  // namespace

void InitSceneCapture(rex::Runtime* runtime) {
  std::lock_guard<std::mutex> lock(g_scene_mutex);
  g_runtime = runtime;
  g_accumulating = {};
  g_published = {};
  g_sequence = 0;
  g_capture_ready.store(runtime != nullptr, std::memory_order_release);
}

void ShutdownSceneCapture() {
  g_capture_ready.store(false, std::memory_order_release);
  std::lock_guard<std::mutex> lock(g_scene_mutex);
  g_runtime = nullptr;
  g_accumulating.draws.clear();
  g_published.draws.clear();
}

const uint8_t* GetGuestMemBase() {
  if (!g_runtime || !g_runtime->memory()) {
    return nullptr;
  }
  return g_runtime->memory()->virtual_membase();
}

bool IsGuestRangeReadable(uint32_t addr, uint32_t size) {
  if (!g_runtime || !g_runtime->memory() || !addr || !size) {
    return false;
  }
  if (uint64_t(addr) + size > 0x100000000ull) {
    return false;
  }
  auto* heap = g_runtime->memory()->LookupHeap(addr);
  if (!heap) {
    return false;
  }
  rex::memory::HeapAllocationInfo info{};
  if (!heap->QueryRegionInfo(addr, &info)) {
    return false;
  }
  if (!(info.state & rex::memory::kMemoryAllocationCommit) ||
      !(info.protect & rex::memory::kMemoryProtectRead)) {
    return false;
  }
  const uint32_t offset = addr & (heap->page_size() - 1);
  return info.region_size >= uint64_t(offset) + size;
}

bool ConsumeCapturedScene(NativeFrameScene& out) {
  std::lock_guard<std::mutex> lock(g_scene_mutex);
  if (!g_accumulating.draws.empty()) {
    g_published.sequence = ++g_sequence;
    g_published.camera = g_accumulating.camera;
    g_published.draws.swap(g_accumulating.draws);
    g_accumulating.draws.clear();
    g_accumulating.camera = {};
  }
  out = g_published;
  return out.camera.valid && !out.draws.empty();
}

}  // namespace simpsons::native

// Strong RenderWare 4.5 mesh draw hooks (always invoke the original routine so
// live F5 Native<->Emulated switching stays 100% consistent).

REX_FUNC(sub_82701220) {
  simpsons::native::CaptureMeshSubmission(base, ctx.r3.u32, ctx.r4.u32, int32_t(ctx.r6.u32),
                                          int32_t(ctx.r7.u32), false);
  __imp__sub_82701220(ctx, base);
}

REX_FUNC(sub_82700318) {
  simpsons::native::CaptureMeshSubmission(base, ctx.r3.u32, ctx.r4.u32, int32_t(ctx.r6.u32),
                                          int32_t(ctx.r7.u32), true);
  __imp__sub_82700318(ctx, base);
}

REX_FUNC(sub_82701448) {
  simpsons::native::CaptureMeshSubmission(base, ctx.r3.u32, ctx.r4.u32, int32_t(ctx.r6.u32),
                                          int32_t(ctx.r7.u32), false);
  __imp__sub_82701448(ctx, base);
}

REX_FUNC(sub_82701638) {
  simpsons::native::CaptureMeshSubmission(base, ctx.r3.u32, ctx.r4.u32, int32_t(ctx.r6.u32),
                                          int32_t(ctx.r7.u32), false);
  __imp__sub_82701638(ctx, base);
}
