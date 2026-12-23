// Private to host_path_file.cpp. The four disc assets are immutable while mounted.
#pragma once

#include <windows.h>
#include <array>
#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <new>
#include <span>
#include <string_view>

#if defined(_WIN64) && (defined(_M_X64) || defined(__x86_64__))
#include "n5_disc_view.h"
#endif

namespace rex::filesystem::fable_stream {

constexpr std::array<std::string_view, 4> names{
    "fable2_anims.animation_data", "fable2_anims.animation_toc", "streaming.bnk", "levels.bnk"};
constexpr size_t MiB = 1024 * 1024;
constexpr std::array<size_t, 4> capacities{26 * MiB, MiB, 14 * MiB, 14 * MiB};

inline int Asset(std::string_view path) {
  if (path.starts_with('\\') || path.starts_with('/')) path.remove_prefix(1);
  if (path.size() < 6 || (path[4] != '\\' && path[4] != '/')) return -1;
  auto equal = [](std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
      char c = a[i];
      if ((c >= 'A' && c <= 'Z' ? c + 32 : c) != b[i]) return false;
    }
    return true;
  };
  if (!equal(path.substr(0, 4), "data")) return -1;
  for (size_t i = 0; i < names.size(); ++i)
    if (equal(path.substr(5), names[i])) return static_cast<int>(i);
  return -1;
}

inline bool Flag(const wchar_t* name, wchar_t value) {
  wchar_t text[2]{};
  return GetEnvironmentVariableW(name, text, 2) == 1 && text[0] == value;
}

struct Stats {
  using Clock = std::chrono::steady_clock;
  std::atomic<uint64_t> calls{}, hits{}, repeats{}, bytes{}, saved{}, read_ns{}, total_ns{}, failed{};
  // A mapped read can still cause file I/O. It is not a private-cache hit.
  std::atomic<uint64_t> mapped_calls{}, mapped_bytes{};
  std::atomic<uint64_t> hinted_bytes{};
  std::atomic<int64_t> next_ms{};

  template <class Report>
  void Record(Clock::time_point start, bool ok, bool hit, bool repeat, size_t count,
              uint64_t io_ns, Report report, bool mapped = false) {
    auto now = Clock::now();
    auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(now - start).count();
    calls.fetch_add(1, std::memory_order_relaxed);
    total_ns.fetch_add(ns, std::memory_order_relaxed);
    if (!ok) ++failed;
    if (repeat) ++repeats;
    if (mapped) {
      ++mapped_calls;
      mapped_bytes += count;
    } else if (hit) {
      ++hits;
      saved += count;
    } else {
      read_ns += io_ns;
      bytes += count;
    }
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
    auto next = next_ms.load(std::memory_order_relaxed);
    if (ms >= next && next_ms.compare_exchange_strong(next, ms + 5000)) report(*this);
  }
};

struct Cache {
  // Contiguous direct mapping. Keep exact byte coverage, including unaligned reads.
  static constexpr size_t page = 16 * 1024;
  struct Range { size_t begin{}, end{}; };
  std::array<Range, capacities[0] / page> valid{};
  std::array<Range, 2048> recent{};
  std::unique_ptr<uint8_t[]> data;
  std::mutex mutex;
  std::array<wchar_t, 520> source{};
  uint64_t stamp{};
  size_t size{};
  Stats stats;
#if defined(_WIN64) && (defined(_M_X64) || defined(__x86_64__))
  N5DiscView view;
#endif

  template <class Reader, class Report>
  bool Read(int id, std::wstring_view path, uint64_t modified, size_t length, size_t offset,
            std::span<uint8_t> dst, size_t* done, Reader read, Report report) {
    static const bool enabled = !Flag(L"FABLE2_STREAM_CACHE", L'0');
    static const bool measure = Flag(L"FABLE2_STREAM_STATS", L'1');
    if (!enabled && !measure) return read(dst.data(), dst.size(), done);
    auto start = measure ? Stats::Clock::now() : Stats::Clock::time_point{};
    bool hit = false, repeat = false;
    uint64_t io_ns = 0;
    auto fetch = [&](uint8_t* dest, size_t* count) {
      if (!measure) return read(dest, dst.size(), count);
      auto before = Stats::Clock::now();
      bool ok = read(dest, dst.size(), count);
      io_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(Stats::Clock::now() - before).count();
      return ok;
    };
#if defined(_WIN64) && (defined(_M_X64) || defined(__x86_64__))
    static const bool n5 = Flag(L"FABLE_N5_STREAM", L'1');
    if (n5 && enabled) {
      // Copy probes the destination exactly as on a private-cache hit. A
      // failed transfer must never cause a second read into the same pages.
      static const bool n8 = Flag(L"FABLE_N8_STREAM", L'1');
      const bool prefetch = n8 && (id == 2 || id == 3);
      const uint8_t* src = view.Range(path, modified, length, offset, dst.size(), prefetch);
      const bool ok = src ? Copy(src, dst.data(), dst.size(), done) : fetch(dst.data(), done);
      if (prefetch && src && ok) {
        view.Observe(offset, dst.size());
        if (measure) stats.hinted_bytes.store(view.Hinted(), std::memory_order_relaxed);
      }
      if (measure) stats.Record(start, ok, false, false, ok ? *done : 0, io_ns, report, src != nullptr);
      return ok;
    }
#endif
    auto run = [&]() {
      // Never wait behind a stalled drive. Keep the normal I/O path for EOF and large reads.
      std::unique_lock lock(mutex, std::try_to_lock);
      auto direct = [&]() {
        if (lock.owns_lock()) lock.unlock();
        return fetch(dst.data(), done);
      };
      if (!lock || path.empty() || path.size() >= source.size() || dst.empty() ||
          offset >= length || dst.size() > length - offset) return direct();
      if (!source[0]) {
        path.copy(source.data(), path.size());
        stamp = modified;
        size = length;
      }
      if (stamp != modified || size != length || path != source.data()) return direct();

      const size_t end = offset + dst.size();
      auto& probe = recent[((offset >> 9) ^ (offset >> 18) ^ offset) % recent.size()];
      repeat = probe.begin == offset && probe.end == end;
      probe = {offset, end};
      const size_t cap = capacities[id], pos = offset % cap;
      if (!enabled || dst.size() > MiB || dst.size() > cap - pos) return direct();
      const size_t first = pos / page, last = (pos + dst.size() - 1) / page;
      bool covered = data != nullptr;
      for (size_t i = first; covered && i <= last; ++i) {
        const auto& r = valid[i];
        const size_t lo = offset - pos + i * page;
        covered = r.begin <= (lo > offset ? lo : offset) && r.end >= (lo + page < end ? lo + page : end);
      }
      // An archive scan should not evict reused regions or allocate a bank on first touch.
      if (!covered && id >= 2 && !repeat) return direct();
      if (!data) data.reset(new (std::nothrow) uint8_t[cap]);
      if (!data) return direct();
      uint8_t* src = data.get() + pos;
      if (!covered) {
        // One file read, exactly the requested bytes. Invalidate before any partial overwrite.
        size_t count = 0;
        bool ok = fetch(src, &count);
        if (!ok || count != dst.size()) {
          for (size_t i = first; i <= last; ++i) valid[i] = {};
          if (!ok || count > dst.size()) {
            *done = 0;
            return false;
          }
          return Copy(src, dst.data(), count, done);
        }
        for (size_t i = first; i <= last; ++i) {
          auto& r = valid[i];
          if (r.end < offset || r.begin > end) r = {offset, end};
          else {
            if (r.begin > offset) r.begin = offset;
            if (r.end < end) r.end = end;
          }
        }
      }
      // The kernel probes the guest destination. Never write directly to guest pages
      // or change their protection. A failed transfer must not trigger a second disk read.
      bool ok = Copy(src, dst.data(), dst.size(), done);
      hit = ok && covered;
      repeat |= hit;
      return ok;
    };
    bool ok = run();
    if (measure) stats.Record(start, ok, hit, repeat, ok ? *done : 0, io_ns, report);
    return ok;
  }

  static bool Copy(const uint8_t* src, uint8_t* dst, size_t count, size_t* done) {
    *done = 0;
    SIZE_T copied = 0;
    if (count && (!ReadProcessMemory(GetCurrentProcess(), src, dst, count, &copied) ||
                  copied != count)) return false;
    *done = count;
    return true;
  }
};

static_assert(sizeof(Cache) * names.size() + capacities[0] + capacities[1] + capacities[2] +
              capacities[3] < 56 * MiB);

}  // namespace rex::filesystem::fable_stream
