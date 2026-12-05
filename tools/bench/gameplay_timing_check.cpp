// Standalone regression check for Step 10 gameplay timing, console-accurate
// mode swap-interval resolution, frontend-state checks, and steady polling.
//
// Build (Windows clang++ / MSVC or Linux clang++ / g++):
//   clang++ -std=c++20 -O2 -Wall -Wextra -Isimpsons/src \
//     tools/bench/gameplay_timing_check.cpp -o gameplay_timing_check

#include "timing_helpers.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

namespace {

int g_checks = 0;
int g_failures = 0;

void Check(bool cond, const char* expr, int line) {
  ++g_checks;
  if (!cond) {
    ++g_failures;
    std::fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, line, expr);
  }
}

#define CHECK(expr) Check((expr), #expr, __LINE__)

void TestFrontendStates() {
  // State 7 (New Game) and State 9 (Loaded Save) are active levels.
  CHECK(simpsons::IsLevelRunningFrontendState(7u));
  CHECK(simpsons::IsLevelRunningFrontendState(9u));
  for (uint32_t s = 0; s <= 12; ++s) {
    if (s == 7u || s == 9u)
      continue;
    CHECK(!simpsons::IsLevelRunningFrontendState(s));
  }
}

void TestSwapIntervalResolution() {
  // Pure console-accurate mode must preserve the shipped r4 = 2 (30 FPS).
  CHECK(simpsons::ResolveSwapIntervalArg(true, simpsons::kSwapIntervalCallReturn, 2u) == 2u);
  // Standard mode lowers r4 = 2 -> 1 at the sub_82867A48 call site.
  CHECK(simpsons::ResolveSwapIntervalArg(false, simpsons::kSwapIntervalCallReturn, 2u) == 1u);
  // Unrelated callers or non-2 divisors are untouched in both modes.
  CHECK(simpsons::ResolveSwapIntervalArg(false, 0x82000000u, 2u) == 2u);
  CHECK(simpsons::ResolveSwapIntervalArg(false, simpsons::kSwapIntervalCallReturn, 1u) == 1u);
  CHECK(simpsons::ResolveSwapIntervalArg(false, simpsons::kSwapIntervalCallReturn, 3u) == 3u);
}

void TestFramePacingMenuClassification() {
  constexpr int64_t kMenuAfterNs = 750'000'000;
  constexpr int64_t kT0 = 10'000'000'000LL;
  constexpr int64_t kAfterHitch = kT0 + 2'000'000'000LL;  // 2.0 s loading/shader hitch

  // Front-end menu (state 6) with no recent physics step -> in menu.
  CHECK(simpsons::IsFramePacingInMenu(kAfterHitch, 0, kMenuAfterNs, false, 6u, false, false,
                                      false));
  // Loading screen (state 9, camera manager not created yet) -> in menu.
  CHECK(simpsons::IsFramePacingInMenu(kAfterHitch, kT0, kMenuAfterNs, false, 9u, false, false,
                                      true));
  // Pause menu inside a level (state 7 or 9, clock paused) -> in menu.
  CHECK(simpsons::IsFramePacingInMenu(kAfterHitch, kT0, kMenuAfterNs, false, 7u, true, true,
                                      true));
  CHECK(simpsons::IsFramePacingInMenu(kAfterHitch, kT0, kMenuAfterNs, false, 9u, true, true,
                                      true));
  // Active unpaused level with a 2.0 s hitch (state 7 or 9) -> NOT in menu!
  CHECK(!simpsons::IsFramePacingInMenu(kAfterHitch, kT0, kMenuAfterNs, false, 7u, false, true,
                                       true));
  CHECK(!simpsons::IsFramePacingInMenu(kAfterHitch, kT0, kMenuAfterNs, false, 9u, false, true,
                                       true));
  // Photo mode paused -> NOT in menu.
  CHECK(!simpsons::IsFramePacingInMenu(kAfterHitch, kT0, kMenuAfterNs, true, 9u, true, true,
                                       true));
}

void TestFractionalVblankAccumulator() {
  constexpr float kMsPerVblank = 1000.0f / 59.94f;
  simpsons::FractionalVblankAccumulator acc;

  // High FPS (2400 FPS = 0.0004167 s/frame): previous kMinVblanks = 0.05f
  // accelerated time by ~2x. With kMinFractionalVblanks = 1e-4f, 2400 frames
  // over 1.0 s must accumulate ~59.94 vblanks (within 1% of real time).
  double total_raw_s = 0.0;
  uint32_t total_whole = 0;
  for (int i = 0; i < 2400; ++i) {
    const auto r = acc.Step(0x82D572A0u, 1.0 / 2400.0, kMsPerVblank, 4u);
    total_raw_s += double(r.vblanks) * double(kMsPerVblank) * 0.001;
    total_whole += r.whole;
  }
  CHECK(std::fabs(total_raw_s - 1.0) < 0.005);
  CHECK(total_whole == 59u || total_whole == 60u);

  // Mode switch reset clears carried remainder cleanly.
  acc.Step(0x82D572A0u, 0.015, kMsPerVblank, 4u);  // ~0.9 vblanks carried
  CHECK(acc.fraction > 0.5);
  acc.Reset();
  CHECK(acc.fraction == 0.0);
  CHECK(acc.active_clock == 0u);

  // Switching to a different clock object also resets stale carry.
  acc.Step(0x82D572A0u, 0.015, kMsPerVblank, 4u);
  CHECK(acc.fraction > 0.5);
  const auto switched = acc.Step(0x82D57300u, 0.005, kMsPerVblank, 4u);
  CHECK(switched.whole == 0u);  // would have been 1 if stale 0.9 carry leaked!
  CHECK(acc.fraction < 0.4);
}

void TestHalfStepParity() {
  // Both steady and legacy (is_original_mode = false) apply SetHalfStepLimit
  // when not in console-accurate mode; original mode and console-accurate mode
  // leave the shipped half-step limit untouched.
  CHECK(simpsons::ShouldApplyHalfStepLimit(/*is_original_mode=*/false, /*console_accurate=*/false));
  CHECK(!simpsons::ShouldApplyHalfStepLimit(/*is_original_mode=*/true, /*console_accurate=*/false));
  CHECK(!simpsons::ShouldApplyHalfStepLimit(/*is_original_mode=*/false, /*console_accurate=*/true));
  CHECK(!simpsons::ShouldApplyHalfStepLimit(/*is_original_mode=*/true, /*console_accurate=*/true));
}

void TestAchievementPollRateIndependence() {
  // Over 5.0 seconds, polling must trigger at the exact same rate (~2 Hz ->
  // 10 polls) regardless of whether the game renders at 30, 60, or 240 FPS.
  auto count_polls = [](int fps) {
    simpsons::SteadyPollGate gate;
    int polls = 0;
    const int total_frames = fps * 5;
    const int64_t frame_ns = 1'000'000'000LL / fps;
    for (int i = 0; i < total_frames; ++i) {
      if (gate.ShouldPoll(1'000'000'000LL + int64_t(i) * frame_ns)) {
        ++polls;
      }
    }
    return polls;
  };
  const int polls_30 = count_polls(30);
  const int polls_60 = count_polls(60);
  const int polls_240 = count_polls(240);
  CHECK(polls_30 == 10);
  CHECK(polls_60 == 10);
  CHECK(polls_240 == 10);
}

}  // namespace

int main() {
  TestFrontendStates();
  TestSwapIntervalResolution();
  TestFramePacingMenuClassification();
  TestFractionalVblankAccumulator();
  TestHalfStepParity();
  TestAchievementPollRateIndependence();

  if (g_failures != 0) {
    std::fprintf(stderr, "gameplay_timing_check: %d/%d checks FAILED\n", g_failures, g_checks);
    return 1;
  }
  std::printf("gameplay_timing_check: %d/%d checks PASSED\n", g_checks, g_checks);
  return 0;
}
