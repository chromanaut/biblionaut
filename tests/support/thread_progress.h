#pragma once

#include <atomic>
#include <cstdint>
#include <thread>

namespace bn::test {

// Counts the passes that one thread makes through its loop, so that other
// threads can wait for it to make progress. A test needs this when it
// checks what one thread saw while the others worked. CTest runs tests side
// by side, and a busy computer can run the other threads' whole share of
// the work before it runs the watching thread at all. The count is a
// relaxed atomic, which orders no memory access, so ThreadSanitizer sees
// the same orderings that it sees without it.
class Progress {
 public:
  // The watched thread calls this after each pass.
  void Passed() noexcept { passes_.fetch_add(1, std::memory_order_relaxed); }

  // Waits until the watched thread has made a whole pass that began after
  // this call began. The watched thread must keep making passes while any
  // thread waits.
  void WaitForAPass() const noexcept {
    const std::uint64_t seen = passes_.load(std::memory_order_relaxed);
    // The pass in progress may have begun before the call, so the next one
    // must end as well.
    while (passes_.load(std::memory_order_relaxed) < seen + 2) {
      std::this_thread::yield();
    }
  }

 private:
  std::atomic<std::uint64_t> passes_{0};
};

}  // namespace bn::test
