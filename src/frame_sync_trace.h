#pragma once

#if defined(_WIN32) && defined(REX_LOCAL_FRAME_TRACE)
#include <windows.h>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>

namespace rex::sync_trace {

inline uint64_t Now() {
  using namespace std::chrono;
  return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}

// One writer per stream. Use the same monotonic clock as FrameTrace. Never
// open an existing file or issue synchronous writes in the rendering loop.
class Stream {
 public:
  explicit Stream(const wchar_t* suffix) {
    wchar_t path[1050]{};
    const DWORD n = GetEnvironmentVariableW(L"REX_FRAME_TRACE_PATH", path, 1024);
    if (n < 4 || n >= 1024 || (path[0] != L'D' && path[0] != L'd') || path[1] != L':' ||
        path[2] != L'\\' || wcscat_s(path, 1050, suffix) != 0)
      return;
    HANDLE file = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                              CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
      return;
    HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READWRITE, 0,
                                        16 + kStride * kCapacity, nullptr);
    CloseHandle(file);
    if (!mapping)
      return;
    data_ = static_cast<unsigned char*>(MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, 0));
    CloseHandle(mapping);
    if (data_)
      std::memcpy(data_, "RXS1", 4);
  }

  void Write(const uint64_t (&row)[10]) {
    if (!data_)
      return;
    if (count_ == kCapacity) {
      data_[12] = 1;
      return;
    }
    std::memcpy(data_ + 16 + count_ * kStride, row, kStride);
    ++count_;
    std::memcpy(data_ + 4, &count_, sizeof(count_));
  }

 private:
  static constexpr uint32_t kStride = 10 * sizeof(uint64_t);
  static constexpr uint32_t kCapacity = 65536;
  unsigned char* data_ = nullptr;
  uint32_t count_ = 0;
};

inline std::atomic<uint64_t> read_pointer_reads{0};

struct QueueTime {
  uint64_t before = 0, after = 0, no_signal = 0, peak_after = 0;
  uint64_t polls = 0, completions = 0, checks = 0, sleeps = 0;

  void Finish() {
    static Stream stream(L".queue");
    stream.Write({Now(), before, after, no_signal, peak_after, polls,
                  read_pointer_reads.load(std::memory_order_relaxed),
                  completions, checks, sleeps});
    *this = {};
  }
};
inline thread_local QueueTime queue;

struct PaintTime {
  uint64_t begin = 0, ui_wait = 0, acquire_begin = 0, acquire_end = 0;
  uint64_t submit_begin = 0, submit_end = 0, present_begin = 0;

  void Finish(uint64_t submission, uint64_t result) {
    static Stream stream(L".paint");
    stream.Write({Now(), submission, begin, ui_wait, acquire_begin, acquire_end,
                  submit_begin, submit_end, present_begin, result});
  }
};
inline thread_local PaintTime paint;
}  // namespace rex::sync_trace
#endif
