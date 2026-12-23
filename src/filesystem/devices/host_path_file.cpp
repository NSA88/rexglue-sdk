/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2013 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#include <rex/filesystem/devices/host_path_entry.h>
#include <rex/filesystem/devices/host_path_file.h>

#if defined(_WIN32)
#include <rex/filesystem/device.h>
#include <rex/logging.h>
#include "fable_stream_cache.h"
#endif

namespace rex::filesystem {

HostPathFile::HostPathFile(uint32_t file_access, HostPathEntry* entry,
                           std::unique_ptr<rex::filesystem::FileHandle> file_handle)
    : File(file_access, entry), file_handle_(std::move(file_handle)) {}

HostPathFile::~HostPathFile() = default;

void HostPathFile::Destroy() {
  delete this;
}

X_STATUS HostPathFile::ReadSync(std::span<uint8_t> buffer, size_t byte_offset,
                                size_t* out_bytes_read) {
  if (!(file_access_ & (FileAccess::kGenericRead | FileAccess::kFileReadData))) {
    return X_STATUS_ACCESS_DENIED;
  }

#if defined(_WIN32)
  constexpr auto write = FileAccess::kGenericAll | FileAccess::kGenericWrite |
                         FileAccess::kFileWriteData | FileAccess::kFileAppendData;
  if (!(file_access_ & write) && entry_->is_read_only() &&
      entry_->device()->mount_path() == R"(\Device\Harddisk0\Partition1)") {
    const int id = fable_stream::Asset(entry_->path());
    if (id >= 0) {
      static fable_stream::Cache cache[fable_stream::names.size()];
      auto read = [&](uint8_t* dst, size_t length, size_t* done) {
        return file_handle_->Read(byte_offset, dst, length, done);
      };
      auto report = [id](const fable_stream::Stats& s) {
        REXLOG_INFO("[stream-cache] {} calls={} hits={} repeated={} errors={} "
                    "read_bytes={} saved_bytes={} read_ms={:.3f} total_ms={:.3f} "
                    "mapped_calls={} mapped_bytes={} hinted_bytes={}",
                    fable_stream::names[id], s.calls.load(), s.hits.load(), s.repeats.load(),
                    s.failed.load(), s.bytes.load(), s.saved.load(), s.read_ns.load() / 1e6,
                    s.total_ns.load() / 1e6, s.mapped_calls.load(), s.mapped_bytes.load(),
                    s.hinted_bytes.load());
      };
      const bool ok = cache[id].Read(id, file_handle_->path().native(), entry_->write_timestamp(),
                                      entry_->size(), byte_offset, buffer, out_bytes_read, read, report);
      // Opt-in testing only. Emit one record per contiguous run of newly touched
      // 64 KiB pages in a read, not per file request. No file names from saves,
      // no data contents. The native prefetch helper uses a bounded plan.
      static const bool trace_pages = fable_stream::Flag(L"FABLE2_PREFETCH_MAP", L'1');
      if (trace_pages && id >= 2 && ok && *out_bytes_read &&
          byte_offset < entry_->size() && *out_bytes_read <= entry_->size() - byte_offset) {
        constexpr size_t page_bytes = 65536;
        constexpr size_t max_pages = 65536;
        static std::atomic<uint64_t> seen[2][max_pages / 64]{};
        size_t first = byte_offset / page_bytes;
        size_t end = (byte_offset + *out_bytes_read - 1) / page_bytes + 1;
        if (end > max_pages) end = max_pages;
        size_t begin = end;
        for (size_t page = first; page < end; ++page) {
          const uint64_t bit = uint64_t(1) << (page & 63);
          bool fresh = !(seen[id - 2][page / 64].fetch_or(bit, std::memory_order_relaxed) & bit);
          if (fresh && begin == end) begin = page;
          if (!fresh && begin != end) {
            REXLOG_INFO("[preload-map] bank={} first={} count={}", id, begin, page - begin);
            begin = end;
          }
        }
        if (begin < end)
          REXLOG_INFO("[preload-map] bank={} first={} count={}", id, begin, end - begin);
      }
      return ok ? X_STATUS_SUCCESS : X_STATUS_END_OF_FILE;
    }
  }
#endif

  if (file_handle_->Read(byte_offset, buffer.data(), buffer.size(), out_bytes_read)) {
    return X_STATUS_SUCCESS;
  } else {
    return X_STATUS_END_OF_FILE;
  }
}

X_STATUS HostPathFile::WriteSync(std::span<const uint8_t> buffer, size_t byte_offset,
                                 size_t* out_bytes_written) {
  if (!(file_access_ &
        (FileAccess::kGenericWrite | FileAccess::kFileWriteData | FileAccess::kFileAppendData))) {
    return X_STATUS_ACCESS_DENIED;
  }

  if (file_handle_->Write(byte_offset, buffer.data(), buffer.size(), out_bytes_written)) {
    return X_STATUS_SUCCESS;
  } else {
    return X_STATUS_END_OF_FILE;
  }
}

X_STATUS HostPathFile::SetLength(size_t length) {
  if (!(file_access_ & (FileAccess::kGenericWrite | FileAccess::kFileWriteData))) {
    return X_STATUS_ACCESS_DENIED;
  }

  if (file_handle_->SetLength(length)) {
    return X_STATUS_SUCCESS;
  } else {
    return X_STATUS_END_OF_FILE;
  }
}

}  // namespace rex::filesystem
