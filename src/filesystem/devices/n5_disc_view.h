// Optional x64 view of a single immutable disc asset. Owned by its process-wide
// cache slot. Only the publisher touches the mapping before State::ready.
#pragma once

#include <windows.h>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <new>
#include <string_view>
#include "n8_bank_readahead.h"

namespace rex::filesystem::fable_stream {

class N5DiscView {
 public:
  N5DiscView() = default;
  N5DiscView(const N5DiscView&) = delete;
  N5DiscView& operator=(const N5DiscView&) = delete;

  ~N5DiscView() {
    if (ahead_) ahead_->Release();
    else if (base_) UnmapViewOfFile(base_);
  }

  // Never wait for another thread opening a bank. A missing, unsupported or
  // stale view sends the caller straight to the original handle. The 4 GiB
  // limit is per slot and bounds virtual address space, not private RAM.
  const uint8_t* Range(std::wstring_view path, uint64_t stamp, size_t length,
                       size_t offset, size_t count, bool prefetch = false) {
    if (count == 0 || count > 1024 * 1024 || length > UINT32_MAX ||
        offset >= length || count > length - offset || path.size() < 4 ||
        path.size() >= path_.size() || path[1] != L':' ||
        (path[2] != L'\\' && path[2] != L'/')) return nullptr;

    State observed = state_.load(std::memory_order_acquire);
    if (observed != State::ready) {
      if (observed != State::cold ||
          !state_.compare_exchange_strong(observed, State::opening, std::memory_order_acq_rel))
        return nullptr;
      if (!Open(path, stamp, length)) {
        state_.store(State::failed, std::memory_order_release);
        return nullptr;
      }
      if (prefetch) ahead_ = new (std::nothrow) N8BankReadAhead(base_, length_);
      state_.store(State::ready, std::memory_order_release);
    }
    if (stamp != stamp_ || length != length_ ||
        path != std::wstring_view(path_.data(), chars_)) return nullptr;
    return base_ + offset;
  }

  // Called only after a complete, successful mapped read.
  void Observe(size_t at, size_t count) {
    if (ahead_) ahead_->Observe(at, count);
  }
  uint64_t Hinted() const {
    return state_.load(std::memory_order_acquire) == State::ready && ahead_ ? ahead_->Hinted() : 0;
  }

 private:
  N8BankReadAhead* ahead_{};
  enum class State : uint32_t { cold, opening, ready, failed };
  std::atomic<State> state_{State::cold};
  std::array<wchar_t, 520> path_{};
  const uint8_t* base_{};
  uint64_t stamp_{};
  size_t length_{};
  size_t chars_{};

  bool Open(std::wstring_view path, uint64_t stamp, size_t length) {
    if (path.find(L'\0') != std::wstring_view::npos) return false;
    path.copy(path_.data(), path.size());
    // FileHandle exposes a path, not a HANDLE. Check the reopened file against
    // the mounted entry. Decline reparse points, folders and non-disk handles.
    HANDLE file = CreateFileW(path_.data(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION info{};
    auto joined = [](DWORD high, DWORD low) { return (uint64_t(high) << 32) | low; };
    const bool match = GetFileType(file) == FILE_TYPE_DISK &&
        GetFileInformationByHandle(file, &info) &&
        !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) &&
        joined(info.nFileSizeHigh, info.nFileSizeLow) == length &&
        joined(info.ftLastWriteTime.dwHighDateTime, info.ftLastWriteTime.dwLowDateTime) == stamp;
    HANDLE mapping = match ? CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr) : nullptr;
    CloseHandle(file);
    if (!mapping) return false;
    base_ = static_cast<const uint8_t*>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, length));
    CloseHandle(mapping);
    if (!base_) return false;
    stamp_ = stamp;
    length_ = length;
    chars_ = path.size();
    return true;
  }
};

}  // namespace rex::filesystem::fable_stream
