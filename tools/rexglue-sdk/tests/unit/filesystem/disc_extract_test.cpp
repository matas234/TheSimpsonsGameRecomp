/**
 * @file        tests/unit/filesystem/disc_extract_test.cpp
 * @brief       Unit tests for native XDVDFS ISO extraction (ExtractDiscImage)
 *              and Window::AutoFrameCapHz VRR pacing calculation.
 */

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <rex/filesystem/disc_extract.h>
#include <rex/ui/window.h>

namespace {

constexpr size_t kSectorSize = 2048;

void WriteLE16(std::vector<uint8_t>& buf, size_t off, uint16_t v) {
  buf[off + 0] = static_cast<uint8_t>(v & 0xFF);
  buf[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFF);
}

void WriteLE32(std::vector<uint8_t>& buf, size_t off, uint32_t v) {
  buf[off + 0] = static_cast<uint8_t>(v & 0xFF);
  buf[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFF);
  buf[off + 2] = static_cast<uint8_t>((v >> 16) & 0xFF);
  buf[off + 3] = static_cast<uint8_t>((v >> 24) & 0xFF);
}

// Appends a GDFX/XDVDFS directory entry (4-byte aligned) at `offset` within a
// directory sector buffer and returns the new aligned byte offset.
size_t AppendGdfxEntry(std::vector<uint8_t>& dir, size_t offset, uint16_t left_dword,
                       uint16_t right_dword, uint32_t sector, uint32_t size, uint8_t attrs,
                       std::string_view name) {
  WriteLE16(dir, offset + 0, left_dword);
  WriteLE16(dir, offset + 2, right_dword);
  WriteLE32(dir, offset + 4, sector);
  WriteLE32(dir, offset + 8, size);
  dir[offset + 12] = attrs;
  dir[offset + 13] = static_cast<uint8_t>(name.size());
  std::memcpy(dir.data() + offset + 14, name.data(), name.size());
  size_t next = offset + 14 + name.size();
  next = (next + 3) & ~size_t(3);
  return next;
}

// Builds a minimal valid Xbox 360 XDVDFS ISO at `iso_path` containing:
//   - /default.xex ("XEX2_TEST_PAYLOAD_12345")
//   - /data/level.bin (4096-byte deterministic pattern)
void CreateSyntheticXdvdfsIso(const std::filesystem::path& iso_path,
                              const std::string& xex_payload,
                              const std::vector<uint8_t>& level_payload) {
  // Sectors:
  //   0..31: padding
  //   32:    volume descriptor ("MICROSOFT*XBOX*MEDIA")
  //   33:    root directory table (contains "data" dir and "default.xex")
  //   34:    "data" subdirectory table (contains "level.bin")
  //   35:    default.xex data (1 sector)
  //   36..37: level.bin data (2 sectors = 4096 bytes)
  std::vector<uint8_t> image(38 * kSectorSize, 0);

  // Sector 32: GDFX volume descriptor.
  const size_t vd = 32 * kSectorSize;
  std::memcpy(image.data() + vd, "MICROSOFT*XBOX*MEDIA", 20);
  WriteLE32(image, vd + 20, 33);           // root_sector = 33
  WriteLE32(image, vd + 24, kSectorSize);  // root_size = 2048
  std::memcpy(image.data() + vd + 0x7EC, "MICROSOFT*XBOX*MEDIA", 20);

  // Sector 33: Root directory BST:
  //   entry 0 at byte 0: "data" (dir, sector 34, size 2048), right child = entry 1
  //   entry 1 at byte 20 (dword 5): "default.xex" (file, sector 35)
  std::vector<uint8_t> root_dir(kSectorSize, 0xFF);
  size_t off = AppendGdfxEntry(root_dir, 0, 0, 5, 34, kSectorSize, 0x10 /* kDirectory */, "data");
  REQUIRE(off == 20);
  AppendGdfxEntry(root_dir, off, 0, 0, 35, static_cast<uint32_t>(xex_payload.size()), 0x00,
                  "default.xex");
  std::memcpy(image.data() + 33 * kSectorSize, root_dir.data(), kSectorSize);

  // Sector 34: "data" subdirectory containing "level.bin" at sector 36.
  std::vector<uint8_t> sub_dir(kSectorSize, 0xFF);
  AppendGdfxEntry(sub_dir, 0, 0, 0, 36, static_cast<uint32_t>(level_payload.size()), 0x00,
                  "level.bin");
  std::memcpy(image.data() + 34 * kSectorSize, sub_dir.data(), kSectorSize);

  // Sector 35: default.xex bytes.
  std::memcpy(image.data() + 35 * kSectorSize, xex_payload.data(), xex_payload.size());
  // Sectors 36..37: level.bin bytes.
  std::memcpy(image.data() + 36 * kSectorSize, level_payload.data(), level_payload.size());

  std::ofstream out(iso_path, std::ios::binary);
  REQUIRE(out.good());
  out.write(reinterpret_cast<const char*>(image.data()), static_cast<std::streamsize>(image.size()));
  REQUIRE(out.good());
}

struct TempDirGuard {
  std::filesystem::path path;
  explicit TempDirGuard(const std::string& tag) {
    path = std::filesystem::temp_directory_path() / ("rex_disc_extract_test_" + tag);
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
    std::filesystem::create_directories(path, ec);
  }
  ~TempDirGuard() {
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
  }
};

}  // namespace

TEST_CASE("ExtractDiscImage extracts nested files, reports monotonic progress, and supports cancel",
          "[filesystem][iso]") {
  TempDirGuard tmp("synthetic");
  const auto iso_path = tmp.path / "game.iso";
  const auto out_dir = tmp.path / "extracted";

  const std::string xex_payload = "XEX2_TEST_PAYLOAD_SIMPSONS_USA";
  std::vector<uint8_t> level_payload(4096);
  for (size_t i = 0; i < level_payload.size(); ++i) {
    level_payload[i] = static_cast<uint8_t>((i * 73 + 19) & 0xFF);
  }
  CreateSyntheticXdvdfsIso(iso_path, xex_payload, level_payload);

  double prev_frac = -1.0;
  int callbacks = 0;
  auto res = rex::filesystem::ExtractDiscImage(
      iso_path, out_dir,
      [&](double frac, std::string_view) {
        CHECK(frac >= prev_frac);
        CHECK(frac >= 0.0);
        CHECK(frac <= 1.0);
        prev_frac = frac;
        ++callbacks;
      });
  REQUIRE(res.ok);
  CHECK_FALSE(res.cancelled);
  CHECK(res.files_extracted == 2);
  CHECK(res.bytes_extracted == xex_payload.size() + level_payload.size());
  CHECK(callbacks >= 3);
  CHECK(prev_frac == 1.0);

  // Verify extracted file contents byte-for-byte.
  std::ifstream f_xex(out_dir / "default.xex", std::ios::binary);
  REQUIRE(f_xex.good());
  std::string got_xex((std::istreambuf_iterator<char>(f_xex)), std::istreambuf_iterator<char>());
  CHECK(got_xex == xex_payload);

  std::ifstream f_lvl(out_dir / "data" / "level.bin", std::ios::binary);
  REQUIRE(f_lvl.good());
  std::vector<uint8_t> got_lvl((std::istreambuf_iterator<char>(f_lvl)),
                               std::istreambuf_iterator<char>());
  CHECK(got_lvl == level_payload);

  // Pre-cancelled extraction must stop immediately and report cancelled=true.
  std::atomic<bool> cancel{true};
  auto cancelled_res =
      rex::filesystem::ExtractDiscImage(iso_path, tmp.path / "cancelled", {}, &cancel);
  CHECK_FALSE(cancelled_res.ok);
  CHECK(cancelled_res.cancelled);

  // Corrupt/missing ISO must fail with clear diagnostics.
  const auto bad_iso = tmp.path / "corrupt.iso";
  {
    std::ofstream bad(bad_iso, std::ios::binary);
    bad << "NOT_AN_XBOX_360_ISO";
  }
  auto bad_res = rex::filesystem::ExtractDiscImage(bad_iso, tmp.path / "bad_out");
  CHECK_FALSE(bad_res.ok);
  CHECK_FALSE(bad_res.error.empty());

  auto missing_res =
      rex::filesystem::ExtractDiscImage(tmp.path / "does_not_exist.iso", tmp.path / "miss_out");
  CHECK_FALSE(missing_res.ok);
}

TEST_CASE("Window::AutoFrameCapHz computes VRR-safe frame caps across refresh rates",
          "[filesystem][ui][vrr]") {
  using rex::ui::Window;
  CHECK(Window::AutoFrameCapHz(0.0) == 0.0);
  CHECK(Window::AutoFrameCapHz(30.0) == 0.0);
  CHECK(Window::AutoFrameCapHz(60.0) == 56.0);
  CHECK(Window::AutoFrameCapHz(120.0) == 114.0);
  CHECK(Window::AutoFrameCapHz(144.0) == 136.8);
  CHECK(Window::AutoFrameCapHz(165.0) == 156.75);
  CHECK(Window::AutoFrameCapHz(240.0) == 228.0);
}
