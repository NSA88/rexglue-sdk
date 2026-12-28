#pragma once

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <queue>
#include <utility>
#include <vector>

namespace rex::graphics {

// Owned by a pipeline cache. The existing creation mutex protects the heap,
// the worker slots, and the wait predicate. Normal dispatch remains a priority
// queue. Only a draw that needs an unfinished pipeline searches for its job.
template <typename Job, typename Compare>
class PipelineCreationQueue : public std::priority_queue<Job, std::vector<Job>, Compare> {
 public:
  template <typename Matches>
  bool TakeRequested(Job& out, Matches matches) {
    auto& heap = this->c;
    auto it = std::find_if(heap.begin(), heap.end(), matches);
    if (it == heap.end()) {
      return false;
    }
    out = std::move(*it);
    if (it == heap.end() - 1) {
      heap.pop_back();
      return true;
    }

    // Fill the hole with the last entry and restore only the affected path.
    size_t i = size_t(it - heap.begin());
    *it = std::move(heap.back());
    heap.pop_back();
    if (i && this->comp(heap[(i - 1) / 2], heap[i])) {
      std::push_heap(heap.begin(), heap.begin() + i + 1, this->comp);
    } else {
      while (i < heap.size() / 2) {
        size_t child = 2 * i + 1;
        if (child + 1 < heap.size() && this->comp(heap[child], heap[child + 1])) {
          ++child;
        }
        if (!this->comp(heap[i], heap[child])) {
          break;
        }
        std::swap(heap[i], heap[child]);
        i = child;
      }
    }
    return true;
  }

  // Record the worker under the same lock as pop(). An absent job is then
  // either being compiled or finished, including a failed compile. Do not
  // rely on a null D3D12 pipeline to distinguish those cases.
  void StartWorker(size_t worker, const void* key) {
    if (worker >= active_.size()) {
      active_.resize(worker + 1);
    }
    active_[worker] = key;
  }

  void FinishWorker(size_t worker) {
    active_[worker] = nullptr;
    if (waiters_) {
      finished_.notify_all();
    }
  }

  bool WaitForWorker(std::unique_lock<std::mutex>& lock, const void* key,
                     std::chrono::steady_clock::time_point deadline) {
    ++waiters_;
    const bool finished = finished_.wait_until(lock, deadline, [&] {
      return std::find(active_.begin(), active_.end(), key) == active_.end();
    });
    --waiters_;
    return finished;
  }

 private:
  std::vector<const void*> active_;
  std::condition_variable finished_;
  size_t waiters_ = 0;
};

}  // namespace rex::graphics
