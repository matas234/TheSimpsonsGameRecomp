/**
 * @file        kernel/stub_telemetry.h
 * @brief       Runtime telemetry for active kernel stub exports (T7 audit)
 */

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace rex::kernel {

struct StubHitEntry {
  std::string name;
  uint64_t hits = 0;
};

// Records a call to a stubbed kernel export and returns the updated hit count.
uint64_t RecordStubHit(const char* name);

// Returns true for the first 3 calls and then powers-of-two / every 1024th call
// so frequently polled stubs don't flood log files while still tracking exact counts.
inline constexpr bool ShouldLogStubHit(uint64_t count) noexcept {
  if (count <= 3) {
    return true;
  }
  if (count <= 1024) {
    return (count & (count - 1)) == 0;
  }
  return (count % 1024) == 0;
}

// Returns all hit stubs sorted by descending hit count, then lexicographically by name.
std::vector<StubHitEntry> GetStubHitSnapshot();

// Formats the current stub hit snapshot as deterministic JSON.
std::string FormatStubHitReportJson();

// Logs a concise summary of active stubs hit during the run and, if the
// `kernel_stub_report` CVar is set, writes the JSON report atomically to disk.
void WriteStubHitReportIfConfigured();

// Clears recorded stub hits (for unit tests).
void ResetStubHits();

}  // namespace rex::kernel
