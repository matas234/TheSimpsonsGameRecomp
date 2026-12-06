#pragma once
/**
 * @file        graphics/native_guest_renderer.h
 * @brief       Data-driven native guest renderer hook and live F5 toggle
 *
 * Allows a game-specific native scene renderer (running directly on D3D12 /
 * Vulkan) to own frame rendering while keeping the emulated Xenos renderer as
 * a live F5 parity reference and automatic error-fallback target.
 */

#include <cstdint>
#include <string>
#include <string_view>

namespace rex::graphics {

struct NativeGuestFrameInfo {
  uint64_t frame_index = 0;
  uint32_t output_width = 0;
  uint32_t output_height = 0;
  float aspect_ratio = 16.0f / 9.0f;
};

class NativeGuestRenderer {
 public:
  virtual ~NativeGuestRenderer() = default;
  virtual const char* name() const = 0;
  virtual bool Initialize() { return true; }
  virtual void Shutdown() {}
  virtual void OnResize(uint32_t width, uint32_t height) {
    (void)width;
    (void)height;
  }
  virtual bool RenderFrame(const NativeGuestFrameInfo& frame) = 0;
};

// Registers or unregisters (nullptr) the active game's native guest renderer.
void RegisterNativeGuestRenderer(NativeGuestRenderer* renderer);
NativeGuestRenderer* GetNativeGuestRenderer();

// Controls whether the native renderer is requested (independent of fallback).
void SetNativeRenderEnabled(bool enabled);
bool IsNativeRenderEnabled();

// True iff a native renderer is registered, enabled, and not in error fallback.
bool IsNativeRenderActive();

// Live F5 toggle: if in error fallback, clears fallback and retries native;
// otherwise flips between Native and Emulated. Returns the new IsNativeRenderActive()
// state.
bool ToggleNativeRender();

// Records an unrecoverable native-renderer error and falls back cleanly to the
// emulated renderer until the user retries via ToggleNativeRender() (F5).
void ReportNativeRenderError(std::string_view reason);
bool IsNativeRenderInFallback();
std::string GetNativeRenderFallbackReason();

// True when CommandProcessor should skip emulated IssueDraw() work because the
// active native guest renderer is drawing the scene directly.
bool ShouldSuppressEmulatedDraws();

// Resets global state (for unit tests).
void ResetNativeGuestRendererForTesting();

}  // namespace rex::graphics
