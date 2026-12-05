/**
 * @file        tests/unit/filesystem/atomic_save_test.cpp
 * @brief       Unit tests for crash-safe atomic save overwrites in VFS / HostPathDevice
 */

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include <rex/filesystem.h>
#include <rex/filesystem/devices/host_path_device.h>
#include <rex/filesystem/file.h>
#include <rex/filesystem/vfs.h>

using rex::X_STATUS;

namespace {

struct TempDirGuard {
  std::filesystem::path path;
  explicit TempDirGuard(const std::string& tag) {
    path = std::filesystem::temp_directory_path() / ("rex_atomic_save_test_" + tag);
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
    std::filesystem::create_directories(path, ec);
  }
  ~TempDirGuard() {
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
  }
};

std::string ReadHostFile(const std::filesystem::path& p) {
  std::ifstream in(p, std::ios::binary);
  if (!in) {
    return {};
  }
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

size_t CountTempFiles(const std::filesystem::path& dir) {
  size_t count = 0;
  for (const auto& entry : std::filesystem::directory_iterator(dir)) {
    if (entry.path().filename().string().find(".rextmp.") != std::string::npos) {
      ++count;
    }
  }
  return count;
}

}  // namespace

TEST_CASE("WriteFileAtomic creates, overwrites, and leaves no staging temp files",
          "[filesystem][save]") {
  TempDirGuard tmp("write_atomic");
  const auto target = tmp.path / "profile_0001";

  const std::string v1 = "INITIAL_PROFILE_DATA_V1";
  REQUIRE(rex::filesystem::WriteFileAtomic(target, v1.data(), v1.size()));
  CHECK(ReadHostFile(target) == v1);
  CHECK(CountTempFiles(tmp.path) == 0);

  const std::string v2 = "UPDATED_PROFILE_DATA_V2_LONGER";
  REQUIRE(rex::filesystem::WriteFileAtomic(target, v2.data(), v2.size()));
  CHECK(ReadHostFile(target) == v2);
  CHECK(CountTempFiles(tmp.path) == 0);
}

TEST_CASE("VFS HostPathDevice atomic overwrite preserves prior save until close",
          "[filesystem][save]") {
  TempDirGuard tmp("vfs_overwrite");
  const auto save_host = tmp.path / "save0.bin";

  const std::string v1 = "GOOD_SAVE_SLOT_VERSION_1_COMPLETE";
  REQUIRE(rex::filesystem::WriteFileAtomic(save_host, v1.data(), v1.size()));

  rex::filesystem::VirtualFileSystem vfs;
  auto device = std::make_unique<rex::filesystem::HostPathDevice>("\\Save", tmp.path, false);
  REQUIRE(device->Initialize());
  REQUIRE(vfs.RegisterDevice(std::move(device)));
  REQUIRE(vfs.RegisterSymbolicLink("save:", "\\Save"));

  // Open existing save with kOverwriteIf (what the game does when saving over a slot).
  rex::filesystem::File* file = nullptr;
  rex::filesystem::FileAction action = rex::filesystem::FileAction::kDoesNotExist;
  X_STATUS status = vfs.OpenFile(
      nullptr, "save:\\save0.bin", rex::filesystem::FileDisposition::kOverwriteIf,
      rex::filesystem::FileAccess::kGenericRead | rex::filesystem::FileAccess::kGenericWrite, false,
      false, &file, &action);
  REQUIRE(status == X_STATUS_SUCCESS);
  REQUIRE(file != nullptr);
  CHECK(action == rex::filesystem::FileAction::kOverwritten);

  // Write partial new save bytes.
  const std::string partial = "PARTIAL_SAVE_V2";
  size_t written = 0;
  REQUIRE(file->WriteSync(
              std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(partial.data()),
                                       partial.size()),
              0, &written) == X_STATUS_SUCCESS);
  CHECK(written == partial.size());

  // CRITICAL CRASH-SAFETY INVARIANT: while handle is still open (simulating a crash mid-save),
  // the committed save on disk MUST still contain the full intact V1 save!
  CHECK(ReadHostFile(save_host) == v1);

  // Reading through the open handle must see the staged bytes.
  std::vector<uint8_t> readback(partial.size());
  size_t read_bytes = 0;
  REQUIRE(file->ReadSync(readback, 0, &read_bytes) == X_STATUS_SUCCESS);
  CHECK(read_bytes == partial.size());
  CHECK(std::string(reinterpret_cast<const char*>(readback.data()), read_bytes) == partial);

  // Append rest of V2 save and close cleanly -> atomically replaces save0.bin.
  const std::string tail = "_FINISHED";
  REQUIRE(file->WriteSync(
              std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(tail.data()), tail.size()),
              partial.size(), &written) == X_STATUS_SUCCESS);
  file->Destroy();
  file = nullptr;

  const std::string v2 = partial + tail;
  CHECK(ReadHostFile(save_host) == v2);
  CHECK(CountTempFiles(tmp.path) == 0);
  auto* entry = vfs.ResolvePath("save:\\save0.bin");
  REQUIRE(entry != nullptr);
  CHECK(entry->size() == v2.size());

  // Rapid sequential overwrites (kOverwrite & kSuperscede) must all commit cleanly.
  for (int i = 0; i < 50; ++i) {
    const auto disp = (i % 2 == 0) ? rex::filesystem::FileDisposition::kOverwrite
                                   : rex::filesystem::FileDisposition::kSuperscede;
    const std::string payload = "SAVE_ITERATION_" + std::to_string(i);
    status = vfs.OpenFile(
        nullptr, "save:\\save0.bin", disp,
        rex::filesystem::FileAccess::kGenericRead | rex::filesystem::FileAccess::kGenericWrite,
        false, false, &file, &action);
    REQUIRE(status == X_STATUS_SUCCESS);
    REQUIRE(file != nullptr);
    REQUIRE(file->WriteSync(
                std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(payload.data()),
                                         payload.size()),
                0, &written) == X_STATUS_SUCCESS);
    file->Destroy();
    file = nullptr;
    CHECK(ReadHostFile(save_host) == payload);
  }
  CHECK(CountTempFiles(tmp.path) == 0);
}

TEST_CASE("HostPathDevice hides orphaned .rextmp staging files left by crashes",
          "[filesystem][save]") {
  TempDirGuard tmp("vfs_orphan_tmp");
  const auto good_save = tmp.path / "save0.bin";
  const auto orphan_tmp = tmp.path / "save0.bin.rextmp.42";
  REQUIRE(rex::filesystem::WriteFileAtomic(good_save, "GOOD", 4));
  {
    std::ofstream out(orphan_tmp, std::ios::binary);
    out << "CRASHED_PARTIAL";
  }

  rex::filesystem::HostPathDevice device("\\Save", tmp.path, false);
  REQUIRE(device.Initialize());
  auto* root = device.ResolvePath("");
  REQUIRE(root != nullptr);
  CHECK(root->child_count() == 1);
  CHECK(device.ResolvePath("save0.bin") != nullptr);
  CHECK(device.ResolvePath("save0.bin.rextmp.42") == nullptr);
}
