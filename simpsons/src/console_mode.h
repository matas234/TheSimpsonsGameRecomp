// Pure console-accurate Xbox 360 mode toggle.
//
// When original_console_mode is true, every non-console behavioral, visual,
// frame-pacing, physics, UI, and modkit hook becomes a clean passthrough so
// the recompiled title executes its shipped 30 FPS (two-vblank) logic as an
// unmodified A/B reference.
//
// Backed by an inline atomic variable (populated from the original_console_mode
// CVar in SimpsonsApp::OnPreSetup before any guest code executes) so hot hooks
// pay only a single relaxed load and standalone bench harnesses link cleanly
// without pulling in rexcore or frame_pacing.cpp.

#pragma once

#include "timing_helpers.h"

#include <atomic>

namespace simpsons {

inline std::atomic<bool> g_console_accurate_mode{false};

inline bool ConsoleAccurateMode() {
  return g_console_accurate_mode.load(std::memory_order_relaxed);
}

inline void SetConsoleAccurateMode(bool enabled) {
  g_console_accurate_mode.store(enabled, std::memory_order_relaxed);
}

}  // namespace simpsons
