#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace simpsons::widescreen {

struct ViewWindow {
  float x = 0.0f;
  float y = 0.0f;
};

// Replicates the shipped projection helper (sub_82714588) for a given raster
// size, interlaced flag, director widescreen flag, vertical-FOV flag, and
// tan(fov / 2). Uses the exact image constants 0.5625f (9/16) and 0.75f (3/4).
inline ViewWindow ComputeOriginalViewWindow(int32_t width, int32_t height, bool interlaced,
                                            bool wide, bool vertical_fov, float tan_half_fov) {
  const float eff_w = float(width);
  const float eff_h = float(interlaced ? height * 2 : height);
  if (!vertical_fov) {
    return {tan_half_fov, tan_half_fov * eff_h / eff_w};
  }
  const float factor = wide ? 0.5625f : 0.75f;
  const float aspect = eff_w / eff_h;
  return {aspect * factor * tan_half_fov, factor * tan_half_fov};
}

// Applies the widescreen camera framing adjustment to the output of
// sub_82714588. Returns the adjusted ViewWindow, or the unmodified original
// when the aspect is stock (16:9 or 4:3), out of bounds, or already expands
// the changed axis.
inline ViewWindow AdjustViewWindowForAspect(ViewWindow original, int32_t width, int32_t height,
                                            bool wide, bool vertical_fov, float factor,
                                            bool enabled, bool is_single_gameplay_camera) {
  if (!enabled || !wide || !is_single_gameplay_camera) {
    return original;
  }
  if (width <= 0 || height <= 0 || !std::isfinite(factor) || factor <= 0.0f ||
      !std::isfinite(original.x) || !std::isfinite(original.y) || original.x <= 0.0f ||
      original.y <= 0.0f) {
    return original;
  }

  const float aspect = original.x / original.y;
  const float reference_aspect = 1.0f / factor;
  if (aspect < 0.75f || aspect > 4.0f || std::abs(aspect - 16.0f / 9.0f) < 0.00001f ||
      std::abs(aspect - 4.0f / 3.0f) < 0.00001f ||
      std::abs(aspect - reference_aspect) < 0.00001f) {
    return original;
  }
  if ((vertical_fov && aspect >= reference_aspect) ||
      (!vertical_fov && aspect <= reference_aspect)) {
    return original;
  }

  const float reference_x = vertical_fov ? original.y / factor : original.x;
  const float reference_y = reference_x * factor;
  const float x = std::max(reference_x, reference_y * aspect);
  const float y = std::max(reference_y, reference_x / aspect);
  if (!std::isfinite(x) || !std::isfinite(y)) {
    return original;
  }
  return {x, y};
}

}  // namespace simpsons::widescreen
