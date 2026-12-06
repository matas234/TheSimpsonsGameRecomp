#pragma once
/**
 * @file        filesystem/disc_extract.h
 * @brief       Native Xbox 360 XDVDFS/GDFX disc image (.iso) extractor
 *
 * Extracts all files from an Xbox 360 disc image directly using
 * rex::filesystem::DiscImageDevice without requiring an external extract-xiso
 * binary.
 */

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

namespace rex::filesystem {

struct DiscExtractResult {
  bool ok = false;
  bool cancelled = false;
  uint64_t files_extracted = 0;
  uint64_t bytes_extracted = 0;
  std::string error;
};

using DiscExtractProgressCallback =
    std::function<void(double fraction, std::string_view current_relative_path)>;

// Validates and extracts an Xbox 360 ISO image into `output_dir`.
// Rejects path-traversal components (`..`, absolute/root paths) and supports
// cooperative cancellation via `cancel_flag`.
DiscExtractResult ExtractDiscImage(const std::filesystem::path& iso_path,
                                   const std::filesystem::path& output_dir,
                                   const DiscExtractProgressCallback& progress_cb = {},
                                   const std::atomic<bool>* cancel_flag = nullptr);

}  // namespace rex::filesystem
