/**
 * @file        graphics/native_guest_renderer.cpp
 * @brief       Data-driven native guest renderer hook and live F5 toggle
 */

#include <rex/graphics/native_guest_renderer.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>

#include <rex/cvar.h>
#include <rex/logging.h>

REXCVAR_DEFINE_BOOL(native_guest_renderer, false, "GPU",
                    "Enable the registered game-specific data-driven native scene renderer "
                    "(F5 hot-toggles between Native and Emulated live)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_BOOL(native_render_suppress_emulated_draws, false, "GPU",
                    "Suppress emulated Xenos IssueDraw calls while the native guest renderer "
                    "is actively drawing the scene")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace rex::graphics {

namespace {

std::mutex g_native_renderer_mutex;
std::mutex g_render_call_mutex;
std::atomic<NativeGuestRenderer*> g_renderer{nullptr};
std::atomic<bool> g_enabled{false};
std::atomic<bool> g_in_fallback{false};
std::atomic<bool> g_served_last_frame{false};
std::atomic<double> g_wide_aspect{0.0};
std::string g_fallback_reason;

// Render-thread initialization tracking (protected by g_native_renderer_mutex).
NativeGuestRenderer* g_initialized_renderer = nullptr;
nrhi::Device* g_initialized_device = nullptr;
uint32_t g_last_width = 0;
uint32_t g_last_height = 0;

}  // namespace

void RegisterNativeGuestRenderer(NativeGuestRenderer* renderer) {
  std::scoped_lock lock(g_render_call_mutex, g_native_renderer_mutex);
  if (g_initialized_renderer && g_initialized_renderer != renderer) {
    g_initialized_renderer->Shutdown();
    g_initialized_renderer = nullptr;
    g_initialized_device = nullptr;
    g_last_width = 0;
    g_last_height = 0;
  }
  g_renderer.store(renderer, std::memory_order_release);
  g_in_fallback.store(false, std::memory_order_release);
  g_served_last_frame.store(false, std::memory_order_release);
  g_fallback_reason.clear();
  if (renderer) {
    g_enabled.store(REXCVAR_GET(native_guest_renderer), std::memory_order_release);
    REXGPU_INFO("Registered native guest renderer '{}' (enabled={})", renderer->name(),
                g_enabled.load(std::memory_order_acquire));
  } else {
    g_enabled.store(false, std::memory_order_release);
  }
}

NativeGuestRenderer* GetNativeGuestRenderer() {
  return g_renderer.load(std::memory_order_acquire);
}

void SetNativeRenderEnabled(bool enabled) {
  std::lock_guard<std::mutex> lock(g_native_renderer_mutex);
  g_enabled.store(enabled, std::memory_order_release);
  REXCVAR_SET(native_guest_renderer, enabled);
  if (enabled) {
    g_in_fallback.store(false, std::memory_order_release);
    g_fallback_reason.clear();
  } else {
    g_served_last_frame.store(false, std::memory_order_release);
  }
}

bool IsNativeRenderEnabled() {
  return g_enabled.load(std::memory_order_acquire);
}

bool IsNativeRenderActive() {
  return g_renderer.load(std::memory_order_acquire) != nullptr &&
         g_enabled.load(std::memory_order_acquire) &&
         !g_in_fallback.load(std::memory_order_acquire);
}

bool TryRenderNativeGuestOutput(const NativeGuestFrameInfo& frame) {
  if (!IsNativeRenderActive()) {
    g_served_last_frame.store(false, std::memory_order_release);
    return false;
  }
  std::lock_guard<std::mutex> render_lock(g_render_call_mutex);
  NativeGuestRenderer* renderer = nullptr;
  {
    std::lock_guard<std::mutex> lock(g_native_renderer_mutex);
    renderer = g_renderer.load(std::memory_order_acquire);
    if (!renderer || !g_enabled.load(std::memory_order_acquire) ||
        g_in_fallback.load(std::memory_order_acquire)) {
      g_served_last_frame.store(false, std::memory_order_release);
      return false;
    }
    if (g_initialized_renderer != renderer || g_initialized_device != frame.device) {
      if (g_initialized_renderer) {
        g_initialized_renderer->Shutdown();
      }
      g_initialized_renderer = nullptr;
      g_initialized_device = nullptr;
      g_last_width = 0;
      g_last_height = 0;
      if (!renderer->Initialize(frame.device)) {
        g_in_fallback.store(true, std::memory_order_release);
        g_served_last_frame.store(false, std::memory_order_release);
        g_fallback_reason = "Initialize() returned false";
        REXGPU_ERROR("Native guest renderer '{}' failed Initialize(); falling back to Emulated",
                     renderer->name());
        return false;
      }
      g_initialized_renderer = renderer;
      g_initialized_device = frame.device;
    }
    if (frame.output_width != g_last_width || frame.output_height != g_last_height) {
      g_last_width = frame.output_width;
      g_last_height = frame.output_height;
      renderer->OnResize(frame.output_width, frame.output_height);
    }
  }

  const bool rendered = renderer->RenderFrame(frame);
  if (g_in_fallback.load(std::memory_order_acquire)) {
    g_served_last_frame.store(false, std::memory_order_release);
    return false;
  }
  g_served_last_frame.store(rendered, std::memory_order_release);
  return rendered;
}

void NotifyNativeGuestRendererDeviceShutdown(nrhi::Device* device) {
  std::scoped_lock lock(g_render_call_mutex, g_native_renderer_mutex);
  if (g_initialized_renderer && (device == nullptr || g_initialized_device == device)) {
    g_initialized_renderer->Shutdown();
    g_initialized_renderer = nullptr;
    g_initialized_device = nullptr;
    g_last_width = 0;
    g_last_height = 0;
  }
  g_served_last_frame.store(false, std::memory_order_release);
}

bool IsNativeGuestOutputServedLastFrame() {
  return g_served_last_frame.load(std::memory_order_acquire);
}

void SetNativeGuestOutputWideAspect(double aspect) {
  if (!std::isfinite(aspect) || aspect <= 0.0) {
    aspect = 0.0;
  }
  g_wide_aspect.store(aspect, std::memory_order_release);
}

double GetNativeGuestOutputWideAspect() {
  return g_wide_aspect.load(std::memory_order_acquire);
}

bool ApplyNativeGuestOutputWideAspect(uint32_t& guest_output_width, uint32_t guest_output_height,
                                      uint32_t& display_width, uint32_t& display_height) {
  const double wide_aspect = g_wide_aspect.load(std::memory_order_acquire);
  if (wide_aspect <= 0.0 || guest_output_height == 0 || !IsNativeRenderActive()) {
    return false;
  }
  const double current_aspect = double(guest_output_width) / double(guest_output_height);
  if (wide_aspect <= current_aspect + 0.01) {
    return false;
  }
  const uint32_t widened = std::max<uint32_t>(
      guest_output_width, static_cast<uint32_t>(std::lround(double(guest_output_height) * wide_aspect)));
  guest_output_width = (widened + 1u) & ~1u;
  display_width = guest_output_width;
  display_height = guest_output_height;
  return true;
}

bool ToggleNativeRender() {
  std::lock_guard<std::mutex> lock(g_native_renderer_mutex);
  auto* renderer = g_renderer.load(std::memory_order_acquire);
  if (!renderer) {
    REXGPU_INFO("Native guest renderer toggle (F5): no native scene renderer registered");
    return false;
  }
  if (g_in_fallback.load(std::memory_order_acquire)) {
    g_in_fallback.store(false, std::memory_order_release);
    g_fallback_reason.clear();
    g_enabled.store(true, std::memory_order_release);
    REXCVAR_SET(native_guest_renderer, true);
    REXGPU_INFO("Retrying native guest renderer '{}' after fallback", renderer->name());
    return true;
  }
  const bool next = !g_enabled.load(std::memory_order_acquire);
  g_enabled.store(next, std::memory_order_release);
  if (!next) {
    g_served_last_frame.store(false, std::memory_order_release);
  }
  REXCVAR_SET(native_guest_renderer, next);
  REXGPU_INFO("Switched renderer live (F5) -> {}", next ? renderer->name() : "Emulated (Xenos)");
  return next;
}

void ReportNativeRenderError(std::string_view reason) {
  std::lock_guard<std::mutex> lock(g_native_renderer_mutex);
  g_in_fallback.store(true, std::memory_order_release);
  g_served_last_frame.store(false, std::memory_order_release);
  g_fallback_reason = std::string(reason);
  auto* renderer = g_renderer.load(std::memory_order_acquire);
  REXGPU_ERROR("Native guest renderer '{}' fell back to Emulated: {}",
               renderer ? renderer->name() : "<none>", g_fallback_reason);
}

bool IsNativeRenderInFallback() {
  return g_in_fallback.load(std::memory_order_acquire);
}

std::string GetNativeRenderFallbackReason() {
  std::lock_guard<std::mutex> lock(g_native_renderer_mutex);
  return g_fallback_reason;
}

bool ShouldSuppressEmulatedDraws() {
  return IsNativeRenderActive() && REXCVAR_GET(native_render_suppress_emulated_draws);
}

void ResetNativeGuestRendererForTesting() {
  std::lock_guard<std::mutex> lock(g_native_renderer_mutex);
  g_initialized_renderer = nullptr;
  g_initialized_device = nullptr;
  g_last_width = 0;
  g_last_height = 0;
  g_renderer.store(nullptr, std::memory_order_release);
  g_enabled.store(false, std::memory_order_release);
  g_in_fallback.store(false, std::memory_order_release);
  g_served_last_frame.store(false, std::memory_order_release);
  g_wide_aspect.store(0.0, std::memory_order_release);
  g_fallback_reason.clear();
  REXCVAR_SET(native_guest_renderer, false);
  REXCVAR_SET(native_render_suppress_emulated_draws, false);
}

}  // namespace rex::graphics
