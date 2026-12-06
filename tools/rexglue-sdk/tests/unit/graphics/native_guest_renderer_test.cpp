#include <catch2/catch_test_macros.hpp>

#include <rex/cvar.h>
#include <rex/graphics/native_guest_renderer.h>

REXCVAR_DECLARE(bool, native_render_suppress_emulated_draws);

namespace {

class DummyNativeRenderer final : public rex::graphics::NativeGuestRenderer {
 public:
  const char* name() const override { return "DummyNative"; }
  bool Initialize(rex::graphics::nrhi::Device* device) override {
    ++init_count;
    last_device = device;
    return allow_init;
  }
  void Shutdown() override { ++shutdown_count; }
  void OnResize(uint32_t width, uint32_t height) override {
    ++resize_count;
    last_w = width;
    last_h = height;
  }
  bool RenderFrame(const rex::graphics::NativeGuestFrameInfo& frame) override {
    ++render_count;
    last_frame = frame.frame_index;
    return serve_frame;
  }

  bool allow_init = true;
  bool serve_frame = true;
  int init_count = 0;
  int shutdown_count = 0;
  int resize_count = 0;
  int render_count = 0;
  uint32_t last_w = 0;
  uint32_t last_h = 0;
  uint64_t last_frame = 0;
  rex::graphics::nrhi::Device* last_device = nullptr;
};

}  // namespace

TEST_CASE("NativeGuestRenderer registration, live F5 toggle, and error fallback", "[graphics]") {
  rex::graphics::ResetNativeGuestRendererForTesting();

  REQUIRE(rex::graphics::GetNativeGuestRenderer() == nullptr);
  REQUIRE_FALSE(rex::graphics::IsNativeRenderActive());
  REQUIRE_FALSE(rex::graphics::ShouldSuppressEmulatedDraws());
  REQUIRE_FALSE(rex::graphics::ToggleNativeRender());

  DummyNativeRenderer dummy;
  rex::graphics::RegisterNativeGuestRenderer(&dummy);
  REQUIRE(rex::graphics::GetNativeGuestRenderer() == &dummy);
  REQUIRE_FALSE(rex::graphics::IsNativeRenderActive());

  // F5 toggles ON
  REQUIRE(rex::graphics::ToggleNativeRender());
  REQUIRE(rex::graphics::IsNativeRenderActive());
  REQUIRE_FALSE(rex::graphics::IsNativeRenderInFallback());

  // Emulated draw suppression requires both active native renderer and cvar
  REQUIRE_FALSE(rex::graphics::ShouldSuppressEmulatedDraws());
  REXCVAR_SET(native_render_suppress_emulated_draws, true);
  REQUIRE(rex::graphics::ShouldSuppressEmulatedDraws());

  // Frame render lifecycle: lazy Initialize + OnResize + RenderFrame
  rex::graphics::NativeGuestFrameInfo frame{};
  frame.frame_index = 42;
  frame.output_width = 1920;
  frame.output_height = 1080;
  REQUIRE(rex::graphics::TryRenderNativeGuestOutput(frame));
  REQUIRE(dummy.init_count == 1);
  REQUIRE(dummy.resize_count == 1);
  REQUIRE(dummy.last_w == 1920);
  REQUIRE(dummy.last_h == 1080);
  REQUIRE(dummy.render_count == 1);
  REQUIRE(dummy.last_frame == 42);
  REQUIRE(rex::graphics::IsNativeGuestOutputServedLastFrame());

  // Second frame at same size does not re-init or re-resize
  frame.frame_index = 43;
  REQUIRE(rex::graphics::TryRenderNativeGuestOutput(frame));
  REQUIRE(dummy.init_count == 1);
  REQUIRE(dummy.resize_count == 1);
  REQUIRE(dummy.render_count == 2);

  // Yielding a frame returns false cleanly without entering error fallback
  dummy.serve_frame = false;
  REQUIRE_FALSE(rex::graphics::TryRenderNativeGuestOutput(frame));
  REQUIRE_FALSE(rex::graphics::IsNativeGuestOutputServedLastFrame());
  REQUIRE_FALSE(rex::graphics::IsNativeRenderInFallback());
  REQUIRE(rex::graphics::IsNativeRenderActive());
  dummy.serve_frame = true;

  // Wide guest output aspect widening
  rex::graphics::SetNativeGuestOutputWideAspect(21.0 / 9.0);
  uint32_t out_w = 1280;
  uint32_t out_h = 720;
  uint32_t disp_w = 1280;
  uint32_t disp_h = 720;
  REQUIRE(rex::graphics::ApplyNativeGuestOutputWideAspect(out_w, out_h, disp_w, disp_h));
  REQUIRE(out_w == 1680);
  REQUIRE(disp_w == 1680);
  REQUIRE(disp_h == 720);

  // Error forces automatic fallback to emulated renderer
  rex::graphics::ReportNativeRenderError("pipeline compilation failure");
  REQUIRE(rex::graphics::IsNativeRenderInFallback());
  REQUIRE(rex::graphics::GetNativeRenderFallbackReason() == "pipeline compilation failure");
  REQUIRE_FALSE(rex::graphics::IsNativeRenderActive());
  REQUIRE_FALSE(rex::graphics::ShouldSuppressEmulatedDraws());

  // Wide aspect is inactive during fallback
  out_w = 1280;
  disp_w = 1280;
  REQUIRE_FALSE(rex::graphics::ApplyNativeGuestOutputWideAspect(out_w, out_h, disp_w, disp_h));
  REQUIRE(out_w == 1280);

  // F5 clears fallback and retries native
  REQUIRE(rex::graphics::ToggleNativeRender());
  REQUIRE(rex::graphics::IsNativeRenderActive());
  REQUIRE_FALSE(rex::graphics::IsNativeRenderInFallback());
  REQUIRE(rex::graphics::GetNativeRenderFallbackReason().empty());

  // Device shutdown notifies the initialized renderer
  rex::graphics::NotifyNativeGuestRendererDeviceShutdown(nullptr);
  REQUIRE(dummy.shutdown_count == 1);

  // F5 toggles OFF cleanly
  REQUIRE_FALSE(rex::graphics::ToggleNativeRender());
  REQUIRE_FALSE(rex::graphics::IsNativeRenderActive());
  REQUIRE_FALSE(rex::graphics::ShouldSuppressEmulatedDraws());

  rex::graphics::RegisterNativeGuestRenderer(nullptr);
  rex::graphics::ResetNativeGuestRendererForTesting();
}
