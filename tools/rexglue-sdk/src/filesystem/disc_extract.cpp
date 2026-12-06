/**
 * @file        filesystem/disc_extract.cpp
 * @brief       Native Xbox 360 XDVDFS/GDFX disc image (.iso) extractor
 */

#include <rex/filesystem/disc_extract.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <vector>

#include <rex/filesystem.h>
#include <rex/filesystem/devices/disc_image_device.h>
#include <rex/filesystem/devices/disc_image_entry.h>

namespace rex::filesystem {

namespace {

bool IsSafeRelativeComponent(std::string_view name) {
  if (name.empty() || name == "." || name == "..") {
    return false;
  }
  for (char c : name) {
    if (c == '/' || c == '\\' || c == '\0') {
      return false;
    }
  }
  return true;
}

bool ExtractEntryRecursive(const Entry* entry, const std::filesystem::path& out_dir,
                           const std::string& rel_prefix, uint64_t total_bytes,
                           uint64_t& extracted_files, uint64_t& extracted_bytes,
                           const DiscExtractProgressCallback& progress_cb,
                           const std::atomic<bool>* cancel_flag, DiscExtractResult& result) {
  if (cancel_flag && cancel_flag->load(std::memory_order_acquire)) {
    result.cancelled = true;
    result.error = "Extraction cancelled";
    return false;
  }

  for (const auto& child_ptr : entry->children()) {
    const Entry* child = child_ptr.get();
    if (!child) {
      continue;
    }
    const std::string& name = child->name();
    if (!IsSafeRelativeComponent(name)) {
      result.error = "Unsafe path component in disc image: '" + name + "'";
      return false;
    }

    const std::string rel_path = rel_prefix.empty() ? name : (rel_prefix + "/" + name);
    const std::filesystem::path target_path = out_dir / rex::to_path(name);

    if (child->attributes() & kFileAttributeDirectory) {
      std::error_code ec;
      std::filesystem::create_directories(target_path, ec);
      if (ec) {
        result.error = "Failed to create directory '" + target_path.string() + "': " + ec.message();
        return false;
      }
      if (!ExtractEntryRecursive(child, target_path, rel_path, total_bytes, extracted_files,
                                 extracted_bytes, progress_cb, cancel_flag, result)) {
        return false;
      }
      continue;
    }

    const auto* disc_entry = dynamic_cast<const DiscImageEntry*>(child);
    if (!disc_entry || !disc_entry->mmap()) {
      result.error = "Invalid disc entry for '" + rel_path + "'";
      return false;
    }

    const size_t data_offset = disc_entry->data_offset();
    const size_t data_size = disc_entry->data_size();
    const auto* mmap = disc_entry->mmap();
    if (data_offset > mmap->size() || data_size > mmap->size() - data_offset) {
      result.error = "Out-of-bounds file data in disc image for '" + rel_path + "'";
      return false;
    }

    FILE* fp = rex::filesystem::OpenFile(target_path, "wb");
    if (!fp) {
      result.error = "Failed to open output file '" + target_path.string() + "'";
      return false;
    }

    constexpr size_t kChunkBytes = 1024 * 1024;
    const uint8_t* src = mmap->data() + data_offset;
    size_t remaining = data_size;
    size_t offset = 0;
    bool write_ok = true;
    while (remaining > 0) {
      if (cancel_flag && cancel_flag->load(std::memory_order_acquire)) {
        std::fclose(fp);
        std::error_code ec;
        std::filesystem::remove(target_path, ec);
        result.cancelled = true;
        result.error = "Extraction cancelled";
        return false;
      }
      const size_t to_write = std::min(remaining, kChunkBytes);
      if (std::fwrite(src + offset, 1, to_write, fp) != to_write) {
        write_ok = false;
        break;
      }
      offset += to_write;
      remaining -= to_write;
      extracted_bytes += to_write;
      if (progress_cb && total_bytes > 0) {
        const double frac = std::clamp(double(extracted_bytes) / double(total_bytes), 0.0, 1.0);
        progress_cb(frac, rel_path);
      }
    }
    const bool close_ok = (std::fclose(fp) == 0);
    if (!write_ok || !close_ok) {
      result.error = "Write failed for '" + target_path.string() + "'";
      return false;
    }

    ++extracted_files;
    if (progress_cb && data_size == 0) {
      const double frac =
          total_bytes > 0 ? std::clamp(double(extracted_bytes) / double(total_bytes), 0.0, 1.0)
                          : 1.0;
      progress_cb(frac, rel_path);
    }
  }
  return true;
}

}  // namespace

DiscExtractResult ExtractDiscImage(const std::filesystem::path& iso_path,
                                   const std::filesystem::path& output_dir,
                                   const DiscExtractProgressCallback& progress_cb,
                                   const std::atomic<bool>* cancel_flag) {
  DiscExtractResult result;

  std::error_code ec;
  if (!std::filesystem::is_regular_file(iso_path, ec)) {
    result.error = "ISO file not found: " + iso_path.string();
    return result;
  }

  DiscImageDevice device("\\Device\\Cdrom0", iso_path);
  if (!device.Initialize() || !device.root()) {
    result.error = "Not a valid Xbox 360 XDVDFS disc image: " + iso_path.string();
    return result;
  }

  std::filesystem::create_directories(output_dir, ec);
  if (ec) {
    result.error = "Failed to create output directory '" + output_dir.string() + "': " + ec.message();
    return result;
  }

  if (progress_cb) {
    progress_cb(0.0, "Scanning disc image...");
  }

  uint64_t extracted_files = 0;
  uint64_t extracted_bytes = 0;
  const uint64_t total_bytes = device.total_file_size();
  if (!ExtractEntryRecursive(device.root(), output_dir, "", total_bytes, extracted_files,
                             extracted_bytes, progress_cb, cancel_flag, result)) {
    result.files_extracted = extracted_files;
    result.bytes_extracted = extracted_bytes;
    return result;
  }

  result.ok = true;
  result.files_extracted = extracted_files;
  result.bytes_extracted = extracted_bytes;
  if (progress_cb) {
    progress_cb(1.0, "Extraction complete");
  }
  return result;
}

}  // namespace rex::filesystem
