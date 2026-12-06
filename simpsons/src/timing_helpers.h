// Pure, standalone timing & frontend-state helpers shared by simpsons runtime
// hooks and host-side regression tests (tools/bench/gameplay_timing_check.cpp).

#pragma once

#include <algorithm>
#include <cstdint>

namespace simpsons {

// Return address of the swap-interval call inside sub_82867A48 (0x82867A70:
// li r4, 2; bl sub_82718D48 -> lr = 0x82867A78).
constexpr uint32_t kSwapIntervalCallReturn = 0x82867A78u;

// Lower bound for fractional vblank count so dt is never zero without
// accelerating game time at very high frame rates (previous 0.05f floor
// accelerated time above ~1200 FPS).
constexpr float kMinFractionalVblanks = 1e-4f;

// Steady-clock interval for achievement score polling (500 ms = 2 Hz,
// matching the original "twice a second" intent at 30, 60, and 120+ FPS).
constexpr int64_t kAchievementPollIntervalNs = 500'000'000;

// The front end's state (0x82D08C98) while a level is actively running:
// 9 after loading a save, 7 after starting a New Game until a later load.
constexpr bool IsLevelRunningFrontendState(uint32_t front_end_state) {
  return front_end_state == 7u || front_end_state == 9u;
}

// Resolves the swap-interval divisor passed in r4 to sub_82718D48.
// In original_console_mode, the shipped r4 = 2 (30 FPS) passes untouched.
// Otherwise, the call from sub_82867A48 is lowered from 2 to 1 so
// frame_pacing.cpp can pace 60+ FPS cleanly without patching generated code.
constexpr uint32_t ResolveSwapIntervalArg(bool console_accurate, uint32_t lr, uint32_t r4) {
  if (!console_accurate && lr == kSwapIntervalCallReturn && r4 == 2u) {
    return 1u;
  }
  return r4;
}

// Determines whether frame pacing should treat the game as being in a menu /
// loading screen rather than active gameplay.
//
// A long loading or shader-compile hitch (> menu_after_ns) during an active,
// unpaused level must NOT flip the scheduler into menu rate while the game's
// own front-end state, camera manager, and simulation flag still report a
// running level.
constexpr bool IsFramePacingInMenu(int64_t now_ns, int64_t last_step_ns, int64_t menu_after_ns,
                                   bool freecam_frozen, uint32_t front_end_state,
                                   bool clock_paused, bool has_camera_manager,
                                   bool sim_enabled) {
  if (freecam_frozen) {
    return false;
  }
  if (IsLevelRunningFrontendState(front_end_state) && !clock_paused && has_camera_manager &&
      sim_enabled) {
    return false;
  }
  return !last_step_ns || (now_ns - last_step_ns) > menu_after_ns;
}

// Stateful fractional-vblank accumulator used by game_clock.cpp.
// Resets accumulated remainder cleanly whenever fractional mode is exited or
// the active clock object changes so no stale sub-vblank phase leaks across
// mode transitions.
struct FractionalVblankAccumulator {
  uint32_t active_clock = 0;
  double fraction = 0.0;

  void Reset() {
    active_clock = 0;
    fraction = 0.0;
  }

  // Advances the accumulator for one frame, returning whole vblanks elapsed
  // and clamped fractional vblanks used for raw_dt.
  struct StepResult {
    float vblanks;
    uint32_t whole;
  };

  StepResult Step(uint32_t clock, double seconds, float ms_per_vblank, uint32_t max_vblanks_u32) {
    if (active_clock != clock) {
      active_clock = clock;
      fraction = 0.0;
    }
    const float max_vblanks = float(std::max<uint32_t>(max_vblanks_u32, 1u));
    float vblanks = float(seconds * 1000.0 / double(ms_per_vblank));
    vblanks = std::clamp(vblanks, kMinFractionalVblanks, max_vblanks);
    fraction += double(vblanks);
    const uint32_t whole = uint32_t(fraction);
    fraction -= double(whole);
    return {vblanks, whole};
  }
};

// Decides whether SetHalfStepLimit should apply to physics_step Mode.
// Both kSteady and kLegacy patch T to 1/59.94 s and therefore need H = 0
// while frames are counted in fractional vblanks; only kOriginal leaves H
// untouched.
constexpr bool ShouldApplyHalfStepLimit(bool is_original_mode, bool console_accurate) {
  return !console_accurate && !is_original_mode;
}

// Frame-rate-independent steady-clock poll gate for achievements.
struct SteadyPollGate {
  int64_t last_poll_ns = 0;

  bool ShouldPoll(int64_t now_ns, int64_t interval_ns = kAchievementPollIntervalNs) {
    if (last_poll_ns == 0 || (now_ns - last_poll_ns) >= interval_ns) {
      last_poll_ns = now_ns;
      return true;
    }
    return false;
  }
};

}  // namespace simpsons
