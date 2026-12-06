/**
 * @file        kernel/stub_telemetry.cpp
 * @brief       Runtime telemetry for active kernel stub exports (T7 audit)
 */

#include <rex/kernel/stub_telemetry.h>

#include <algorithm>
#include <filesystem>
#include <mutex>
#include <sstream>
#include <string>
#include <unordered_map>

#include <rex/cvar.h>
#include <rex/filesystem.h>
#include <rex/logging.h>

REXCVAR_DEFINE_STRING(
    kernel_stub_report, "", "Kernel",
    "Optional output path for a JSON summary of stubbed kernel exports hit during this run");

namespace rex::kernel {
namespace {

struct StubTelemetryState {
  std::mutex mutex;
  std::unordered_map<std::string, uint64_t> counts;
};

StubTelemetryState& State() {
  static StubTelemetryState state;
  return state;
}

std::string JsonEscape(const std::string& input) {
  std::string out;
  out.reserve(input.size() + 4);
  for (unsigned char c : input) {
    switch (c) {
      case '"':
        out += "\\\"";
        break;
      case '\\':
        out += "\\\\";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\r':
        out += "\\r";
        break;
      case '\t':
        out += "\\t";
        break;
      default:
        if (c < 0x20) {
          char buf[8];
          std::snprintf(buf, sizeof(buf), "\\u%04x", c);
          out += buf;
        } else {
          out += static_cast<char>(c);
        }
        break;
    }
  }
  return out;
}

}  // namespace

uint64_t RecordStubHit(const char* name) {
  if (!name || !*name) {
    return 0;
  }
  auto& st = State();
  std::lock_guard<std::mutex> lock(st.mutex);
  return ++st.counts[name];
}

std::vector<StubHitEntry> GetStubHitSnapshot() {
  auto& st = State();
  std::vector<StubHitEntry> entries;
  {
    std::lock_guard<std::mutex> lock(st.mutex);
    entries.reserve(st.counts.size());
    for (const auto& [name, hits] : st.counts) {
      entries.push_back(StubHitEntry{name, hits});
    }
  }
  std::sort(entries.begin(), entries.end(), [](const StubHitEntry& a, const StubHitEntry& b) {
    if (a.hits != b.hits) {
      return a.hits > b.hits;
    }
    return a.name < b.name;
  });
  return entries;
}

std::string FormatStubHitReportJson() {
  const auto entries = GetStubHitSnapshot();
  uint64_t total_hits = 0;
  for (const auto& e : entries) {
    total_hits += e.hits;
  }

  std::ostringstream oss;
  oss << "{\n"
      << "  \"unique_stubs\": " << entries.size() << ",\n"
      << "  \"total_hits\": " << total_hits << ",\n"
      << "  \"stubs\": [";
  for (size_t i = 0; i < entries.size(); ++i) {
    oss << (i == 0 ? "\n" : ",\n") << "    {\"name\": \"" << JsonEscape(entries[i].name)
        << "\", \"hits\": " << entries[i].hits << "}";
  }
  if (!entries.empty()) {
    oss << "\n  ";
  }
  oss << "]\n}\n";
  return oss.str();
}

void WriteStubHitReportIfConfigured() {
  const auto entries = GetStubHitSnapshot();
  if (!entries.empty()) {
    uint64_t total_hits = 0;
    for (const auto& e : entries) {
      total_hits += e.hits;
    }
    std::string top;
    const size_t limit = std::min<size_t>(entries.size(), 5);
    for (size_t i = 0; i < limit; ++i) {
      if (i > 0) {
        top += ", ";
      }
      top += entries[i].name + "=" + std::to_string(entries[i].hits);
    }
    REXKRNL_INFO("Active kernel stubs hit this session: {} unique, {} total (top: {})",
                 entries.size(), total_hits, top);
  }

  const std::string report_path = REXCVAR_GET(kernel_stub_report);
  if (report_path.empty()) {
    return;
  }
  const std::string json = FormatStubHitReportJson();
  const std::filesystem::path target = std::filesystem::path(report_path);
  if (target.has_parent_path()) {
    std::error_code ec;
    std::filesystem::create_directories(target.parent_path(), ec);
  }
  if (!rex::filesystem::WriteFileAtomic(target, json.data(), json.size())) {
    REXKRNL_WARN("Failed to write kernel stub telemetry report to {}", report_path);
  }
}

void ResetStubHits() {
  auto& st = State();
  std::lock_guard<std::mutex> lock(st.mutex);
  st.counts.clear();
}

}  // namespace rex::kernel
