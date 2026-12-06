/**
 * @file        tests/unit/kernel/stub_telemetry_test.cpp
 * @brief       Unit tests for kernel stub hit telemetry and rate-limiting (T7)
 */

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/kernel/stub_telemetry.h>

REXCVAR_DECLARE(std::string, kernel_stub_report);

REX_STUB_RETURN(TestStubReturnExport, 0xC0000002u);

TEST_CASE("Kernel stub telemetry tracks multi-threaded hits and formats JSON", "[kernel]") {
  rex::kernel::ResetStubHits();
  REQUIRE(rex::kernel::GetStubHitSnapshot().empty());

  constexpr int kThreads = 4;
  constexpr int kHitsPerThread = 250;
  std::vector<std::thread> workers;
  for (int t = 0; t < kThreads; ++t) {
    workers.emplace_back([]() {
      for (int i = 0; i < kHitsPerThread; ++i) {
        rex::kernel::RecordStubHit("XamFakeStubA");
      }
      rex::kernel::RecordStubHit("KeFakeStubB");
    });
  }
  for (auto& w : workers) {
    w.join();
  }

  // Exercise REX_STUB_RETURN macro end-to-end.
  PPCContext ctx{};
  ctx.r3.u64 = 0;
  TestStubReturnExport(ctx, nullptr);
  CHECK(ctx.r3.u32 == 0xC0000002u);

  const auto snap = rex::kernel::GetStubHitSnapshot();
  REQUIRE(snap.size() == 3u);
  CHECK(snap[0].name == "XamFakeStubA");
  CHECK(snap[0].hits == uint64_t(kThreads * kHitsPerThread));
  CHECK(snap[1].name == "KeFakeStubB");
  CHECK(snap[1].hits == uint64_t(kThreads));
  CHECK(snap[2].name == "TestStubReturnExport");
  CHECK(snap[2].hits == 1u);

  // Rate-limiting policy: hits 1..3, powers of two up to 1024, and multiples of 1024.
  CHECK(rex::kernel::ShouldLogStubHit(1));
  CHECK(rex::kernel::ShouldLogStubHit(2));
  CHECK(rex::kernel::ShouldLogStubHit(3));
  CHECK(rex::kernel::ShouldLogStubHit(4));
  CHECK_FALSE(rex::kernel::ShouldLogStubHit(5));
  CHECK(rex::kernel::ShouldLogStubHit(1024));
  CHECK_FALSE(rex::kernel::ShouldLogStubHit(1025));
  CHECK(rex::kernel::ShouldLogStubHit(2048));

  const std::string json = rex::kernel::FormatStubHitReportJson();
  CHECK(json.find("\"unique_stubs\": 3") != std::string::npos);
  CHECK(json.find("\"total_hits\": 1005") != std::string::npos);
  CHECK(json.find("\"name\": \"XamFakeStubA\", \"hits\": 1000") != std::string::npos);

  // Verify atomic file output via kernel_stub_report CVar.
  const auto out_path =
      std::filesystem::temp_directory_path() / "rex_stub_telemetry_unit_test.json";
  std::error_code ec;
  std::filesystem::remove(out_path, ec);
  REXCVAR_SET(kernel_stub_report, out_path.string());
  rex::kernel::WriteStubHitReportIfConfigured();
  REXCVAR_SET(kernel_stub_report, std::string(""));

  REQUIRE(std::filesystem::exists(out_path));
  std::ifstream ifs(out_path);
  std::ostringstream content;
  content << ifs.rdbuf();
  CHECK(content.str() == json);
  std::filesystem::remove(out_path, ec);

  rex::kernel::ResetStubHits();
}
