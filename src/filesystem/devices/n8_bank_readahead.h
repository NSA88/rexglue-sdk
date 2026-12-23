// Read-ahead is optional and never supplies guest data. Run Windows file-cache
// hints off the calling thread and only for confirmed runs within a mapped bank.
#pragma once

#include <windows.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>

namespace rex::filesystem::fable_stream {

struct N8BankPlan {
  static constexpr size_t block = 64 * 1024;
  static constexpr size_t budget = 32 * 1024 * 1024;
  struct Span { size_t offset{}, bytes{}; };

  // N5 limits each immutable view to UINT32_MAX bytes. Remember each block
  // once per mount, including blocks already read before the predictor started.
  std::array<uint64_t, 1024> seen{};
  size_t previous_end{}, run_bytes{}, left{budget};

  bool Seen(size_t index) const {
    return (seen[index / 64] & (uint64_t(1) << (index % 64))) != 0;
  }
  void Mark(size_t index) { seen[index / 64] |= uint64_t(1) << (index % 64); }

  Span Observe(size_t length, size_t at, size_t count, bool available) {
    if (!count || length > UINT32_MAX || at >= length || count > length - at || !left)
      return {};
    const size_t end = at + count;
    const bool contiguous = previous_end &&
        (at == previous_end || at == ((previous_end + 2047) & ~size_t(2047)));
    run_bytes = contiguous ? run_bytes + count : count;
    previous_end = end;
    for (size_t i = at / block; i <= (end - 1) / block; ++i) Mark(i);
    if (!available || !contiguous || run_bytes < 16384) return {};

    // Start small, then allow up to 256 KiB for long scans. Never read past
    // EOF, retry a previous hint or charge more than the per-bank budget.
    const size_t width = run_bytes >= 2 * block ? 4 : 1;
    size_t first = (end + block - 1) / block;
    const size_t limit = (std::min)(first + width, (length + block - 1) / block);
    while (first < limit && Seen(first)) ++first;
    if (first == limit) return {};
    const size_t start = first * block;
    size_t tail = first + 1;
    while (tail < limit && !Seen(tail)) ++tail;
    const size_t size = (std::min)(left, (std::min)(tail * block, length) - start);
    for (size_t i = first; i * block < start + size; ++i) Mark(i);
    left -= size;
    return {start, size};
  }
};

class N8BankReadAhead {
 public:
  N8BankReadAhead(const uint8_t* base, size_t size) : base_(base), size_(size) {}

  // The view owner and at most one outstanding Windows work item own
  // references. Closing a bank never joins a worker under the DLL loader lock.
  void Release() {
    if (owners_.fetch_sub(1, std::memory_order_acq_rel) == 1) delete this;
  }

  void Observe(size_t at, size_t count) {
    std::unique_lock lock(mutex_, std::try_to_lock);
    if (!lock) return;
    const bool available = !busy_.load(std::memory_order_acquire) &&
                           GetTickCount64() >= retry_at_;
    const auto next = plan_.Observe(size_, at, count, available);
    if (!next.bytes) return;

    HMODULE module{};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&Run), &module)) return;
    TP_CALLBACK_ENVIRON environment;
    InitializeThreadpoolEnvironment(&environment);
    SetThreadpoolCallbackPriority(&environment, TP_CALLBACK_PRIORITY_LOW);
    SetThreadpoolCallbackLibrary(&environment, module);
    job_ = next;
    owners_.fetch_add(1, std::memory_order_relaxed);
    busy_.store(true, std::memory_order_release);
    if (!TrySubmitThreadpoolCallback(Run, this, &environment)) {
      retry_at_ = GetTickCount64() + 5000;
      busy_.store(false, std::memory_order_release);
      Release();
    }
    DestroyThreadpoolEnvironment(&environment);
  }

  uint64_t Hinted() const { return hinted_.load(std::memory_order_relaxed); }

 private:
  ~N8BankReadAhead() { UnmapViewOfFile(base_); }

  static void CALLBACK Run(PTP_CALLBACK_INSTANCE, void* context) {
    auto& self = *static_cast<N8BankReadAhead*>(context);
    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof(memory);
    // Keep the existing preload helper's reserve. No private file buffer,
    // pinned pages, retries, or synchronous fallback reads.
    if (GlobalMemoryStatusEx(&memory) && memory.ullAvailPhys >= 900ull * 1024 * 1024 +
                                                                  self.job_.bytes) {
      WIN32_MEMORY_RANGE_ENTRY range{const_cast<uint8_t*>(self.base_) + self.job_.offset,
                                    self.job_.bytes};
      if (PrefetchVirtualMemory(GetCurrentProcess(), 1, &range, 0))
        self.hinted_.fetch_add(self.job_.bytes, std::memory_order_relaxed);
      else
        self.retry_at_ = GetTickCount64() + 5000;
    } else {
      self.retry_at_ = GetTickCount64() + 5000;
    }
    self.busy_.store(false, std::memory_order_release);
    self.Release();
  }

  const uint8_t* const base_;
  const size_t size_;
  std::atomic<unsigned> owners_{1};
  std::atomic<bool> busy_{};
  std::atomic<uint64_t> hinted_{};
  uint64_t retry_at_{};
  std::mutex mutex_;
  N8BankPlan plan_;
  N8BankPlan::Span job_{};
};

}  // namespace rex::filesystem::fable_stream
