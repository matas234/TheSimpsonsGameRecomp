/**
 * @file        graphics/native_guest_renderer.cpp
 * @brief       Data-driven native guest renderer hook and live F5 toggle
 */

#include <rex/graphics/native_guest_renderer.h>

#include <atomic>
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
std::atomic<NativeGuestRenderer*> g_renderer{nullptr};
std::atomic<bool> g_enabled{false};
std::atomic<bool> g_in_fallback{false};
std::string g_fallback_reason;

}  // namespace

void RegisterNativeGuestRenderer(NativeGuestRenderer* renderer) {
  std::lock_guard<std::mutex> lock(g_native_renderer_mutex);
  g_renderer.store(renderer, std::memory_order_release);
  g_in_fallback.store(false, std::memory_order_release);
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
  REXCVAR_SET(native_guest_renderer, next);
  REXGPU_INFO("Switched renderer live (F5) -> {}", next ? renderer->name() : "Emulated (Xenos)");
  return next;
}

void ReportNativeRenderError(std::string_view reason) {
  std::lock_guard<std::mutex> lock(g_native_renderer_mutex);
  g_in_fallback.store(true, std::memory_order_release);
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
  g_renderer.store(nullptr, std::memory_order_release);
  g_enabled.store(false, std::memory_order_release);
  g_in_fallback.store(false, std::memory_order_release);
  g_fallback_reason.clear();
  REXCVAR_SET(native_guest_renderer, false);
  REXCVAR_SET(native_render_suppress_emulated_draws, false);
}

}  // namespace rex::graphics
