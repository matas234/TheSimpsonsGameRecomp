/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#include <algorithm>
#include <atomic>
#include <cstdio>

#if defined(_WIN32)
#include <io.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

#include <rex/filesystem.h>
#include <rex/string.h>

namespace rex {
namespace filesystem {

bool CreateParentFolder(const std::filesystem::path& path) {
  if (path.has_parent_path()) {
    auto parent_path = path.parent_path();
    if (!std::filesystem::exists(parent_path)) {
      return std::filesystem::create_directories(parent_path);
    }
  }
  return true;
}

bool WriteFileAtomic(const std::filesystem::path& target_path, const void* data, size_t size) {
  static std::atomic<uint64_t> seq{0};
  const uint64_t id = seq.fetch_add(1, std::memory_order_relaxed);
  CreateParentFolder(target_path);

  std::filesystem::path temp_path = target_path;
  temp_path += rex::to_path(".rextmp." + std::to_string(id));

  FILE* file = OpenFile(temp_path, "wb");
  if (!file) {
    return false;
  }
  bool ok = true;
  if (size > 0 && data != nullptr) {
    ok = std::fwrite(data, 1, size, file) == size;
  }
  if (ok) {
    ok = (std::fflush(file) == 0);
  }
  if (ok) {
#if defined(_WIN32)
    HANDLE handle = reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(file)));
    if (handle != INVALID_HANDLE_VALUE) {
      ok = (FlushFileBuffers(handle) != 0);
    }
#else
    ok = (::fsync(fileno(file)) == 0);
#endif
  }
  if (std::fclose(file) != 0) {
    ok = false;
  }
  if (!ok) {
    std::error_code ec;
    std::filesystem::remove(temp_path, ec);
    return false;
  }
  if (!AtomicReplaceFile(temp_path, target_path)) {
    std::error_code ec;
    std::filesystem::remove(temp_path, ec);
    return false;
  }
  return true;
}

}  // namespace filesystem
}  // namespace rex
