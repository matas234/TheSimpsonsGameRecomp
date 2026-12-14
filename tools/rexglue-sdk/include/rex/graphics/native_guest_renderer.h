#pragma once
/**
 * @file        graphics/native_guest_renderer.h
 * @brief       Data-driven native guest renderer hook and live F5 toggle
 *
 * Allows a game-specific native scene renderer (running directly on D3D12 /
 * Vulkan via rex::graphics::nrhi) to own frame rendering while keeping the
 * emulated Xenos renderer as a live F5 parity reference and automatic
 * error-fallback target.
 */

#include <cstdint>
#include <string>
#include <string_view>

#include <rex/graphics/native_rhi.h>

namespace rex::graphics {

struct NativeGuestFrameInfo {
  uint64_t frame_index = 0;
  uint32_t output_width = 0;
  uint32_t output_height = 0;
  uint32_t display_width = 0;
  uint32_t display_height = 0;
  float aspect_ratio = 16.0f / 9.0f;

  // Backend-agnostic RHI handles owned by the active command processor.
  // `cmd` and `guest_output` are valid only for the duration of RenderFrame.
  // `guest_output` arrives in nrhi::ResourceState::kGuestOutput (or kCommon
  // when `guest_output_is_new` is true) and MUST be transitioned back to
  // kGuestOutput before RenderFrame returns true.
  nrhi::Device* device = nullptr;
  nrhi::Cmd* cmd = nullptr;
  nrhi::Texture* guest_output = nullptr;
  bool guest_output_is_new = false;
  // The display gamma ramp the emulated output goes through, for each 10-bit
  // input: 10-bit red | green << 10 | blue << 20. Null for none.
  const uint32_t* gamma_ramp = nullptr;
};

class NativeGuestRenderer {
 public:
  virtual ~NativeGuestRenderer() = default;
  virtual const char* name() const = 0;
  virtual bool Initialize(nrhi::Device* device) {
    (void)device;
    return true;
  }
  virtual void Shutdown() {}
  virtual void OnResize(uint32_t width, uint32_t height) {
    (void)width;
    (void)height;
  }
  // Returns true if the native renderer drew the frame into `frame.guest_output`
  // (leaving it in nrhi::ResourceState::kGuestOutput). Returning false yields
  // this frame cleanly to the emulated Xenos swap path without entering error
  // fallback (useful during FMVs, loading screens, or unsupported passes).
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

// Invoked by D3D12CommandProcessor / VulkanCommandProcessor inside IssueSwap.
// Lazily calls Initialize(device) and OnResize(w, h) on the render thread,
// invokes RenderFrame(frame), and updates IsNativeGuestOutputServedLastFrame().
bool TryRenderNativeGuestOutput(const NativeGuestFrameInfo& frame);

// Invoked by command processors during ShutdownContext so the native renderer
// releases its nrhi resources before the underlying device is destroyed.
void NotifyNativeGuestRendererDeviceShutdown(nrhi::Device* device);

// True while the native renderer handled the most recently presented frame.
bool IsNativeGuestOutputServedLastFrame();

// Wide guest output aspect (e.g. 21:9 / 32:9 ultrawide); 0 disables widening.
void SetNativeGuestOutputWideAspect(double aspect);
double GetNativeGuestOutputWideAspect();
bool ApplyNativeGuestOutputWideAspect(uint32_t& guest_output_width, uint32_t guest_output_height,
                                      uint32_t& display_width, uint32_t& display_height);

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
