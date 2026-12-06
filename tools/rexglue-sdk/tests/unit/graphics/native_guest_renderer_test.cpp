/**
 * @file        tests/unit/graphics/native_guest_renderer_test.cpp
 * @brief       Unit tests for NativeGuestRenderer registration, live F5 toggle,
 *              automatic fallback-on-error, and emulated-draw suppression.
 */

#include <catch2/catch_test_macros.hpp>

#include <rex/cvar.h>
#include <rex/graphics/native_guest_renderer.h>

REXCVAR_DECLARE(bool, native_render_suppress_emulated_draws);

namespace {

class StubNativeGuestRenderer final : public rex::graphics::NativeGuestRenderer {
 public:
  const char* name() const override { return "StubNativeScene"; }
  bool RenderFrame(const rex::graphics::NativeGuestFrameInfo& frame) override {
    last_frame = frame;
    ++frames_rendered;
    return true;
  }

  rex::graphics::NativeGuestFrameInfo last_frame{};
  uint64_t frames_rendered = 0;
};

}  // namespace

TEST_CASE("NativeGuestRenderer lifecycle, F5 live toggle, fallback, and draw suppression",
          "[graphics][native_rhi]") {
  rex::graphics::ResetNativeGuestRendererForTesting();

  // No renderer registered -> inactive, toggle returns false, never suppresses draws.
  CHECK(rex::graphics::GetNativeGuestRenderer() == nullptr);
  CHECK_FALSE(rex::graphics::IsNativeRenderActive());
  CHECK_FALSE(rex::graphics::ToggleNativeRender());
  REXCVAR_SET(native_render_suppress_emulated_draws, true);
  CHECK_FALSE(rex::graphics::ShouldSuppressEmulatedDraws());

  // Register renderer (default disabled until toggled or enabled).
  StubNativeGuestRenderer stub;
  rex::graphics::RegisterNativeGuestRenderer(&stub);
  CHECK(rex::graphics::GetNativeGuestRenderer() == &stub);
  CHECK_FALSE(rex::graphics::IsNativeRenderActive());
  CHECK_FALSE(rex::graphics::ShouldSuppressEmulatedDraws());

  // F5 live toggle enables native renderer and activates draw suppression when configured.
  CHECK(rex::graphics::ToggleNativeRender());
  CHECK(rex::graphics::IsNativeRenderActive());
  CHECK(rex::graphics::ShouldSuppressEmulatedDraws());

  // Unrecoverable error automatically falls back to Emulated and lifts draw suppression.
  rex::graphics::ReportNativeRenderError("test device lost");
  CHECK(rex::graphics::IsNativeRenderInFallback());
  CHECK(rex::graphics::GetNativeRenderFallbackReason() == "test device lost");
  CHECK_FALSE(rex::graphics::IsNativeRenderActive());
  CHECK_FALSE(rex::graphics::ShouldSuppressEmulatedDraws());

  // Pressing F5 while in fallback clears fallback and retries native cleanly.
  CHECK(rex::graphics::ToggleNativeRender());
  CHECK_FALSE(rex::graphics::IsNativeRenderInFallback());
  CHECK(rex::graphics::GetNativeRenderFallbackReason().empty());
  CHECK(rex::graphics::IsNativeRenderActive());

  // Pressing F5 again switches back to Emulated.
  CHECK_FALSE(rex::graphics::ToggleNativeRender());
  CHECK_FALSE(rex::graphics::IsNativeRenderActive());
  CHECK_FALSE(rex::graphics::ShouldSuppressEmulatedDraws());

  // Clean unregister resets state.
  rex::graphics::RegisterNativeGuestRenderer(nullptr);
  CHECK(rex::graphics::GetNativeGuestRenderer() == nullptr);
  rex::graphics::ResetNativeGuestRendererForTesting();
}
