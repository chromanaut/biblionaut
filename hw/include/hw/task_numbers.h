#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>

// Assigns each task a small number, in the order in which the tasks first
// request one. The tracer stores the number in each trace record to identify
// the task that recorded it (core::TraceSync::CurrentTask()).
//
// A task requests its number every time it records, on either core, so
// NumberOf() searches the table without a lock. Only a task that has no
// number yet takes the lock, to add itself. The table only grows. NumberOf()
// writes a new entry before it stores the new count with release ordering,
// and a search loads the count with acquire ordering, so the search sees
// every entry below the count.
//
// The firmware numbers its FreeRTOS tasks this way (esp32/trace_sync.cpp).
// Its tests run many threads through one table at once, under
// ThreadSanitizer (docs/checks.md).

namespace bn::hw {

// `Task` identifies a task and compares with ==, as a FreeRTOS task handle
// does. The table holds at most `Size` tasks.
template <typename Task, std::size_t Size>
class TaskNumbers {
  static_assert(Size <= 256, "A task's number must fit in a byte.");

 public:
  // Returns the number of `task`, which must be the calling task, and adds
  // the task to the table if it has no number yet. Returns nothing if the
  // table is full. `lock` provides Lock() and Unlock(); NumberOf() holds it
  // only while it adds a task, and every call must pass the same lock.
  template <typename Lock>
  std::optional<std::uint8_t> NumberOf(Task task, Lock& lock) noexcept {
    const std::size_t known = count_.load(std::memory_order_acquire);
    for (std::size_t i = 0; i < known; ++i) {
      if (tasks_[i] == task) {
        return static_cast<std::uint8_t>(i);
      }
    }

    // Other tasks may have added themselves since the search, but not this
    // one: only a task adds itself.
    std::optional<std::uint8_t> number;
    lock.Lock();
    const std::size_t count = count_.load(std::memory_order_relaxed);
    if (count < Size) {
      tasks_[count] = task;
      number = static_cast<std::uint8_t>(count);
      count_.store(count + 1, std::memory_order_release);
    }
    lock.Unlock();
    return number;
  }

  // Returns how many tasks have numbers.
  std::size_t Count() const noexcept { return count_.load(std::memory_order_acquire); }

 private:
  std::array<Task, Size> tasks_{};
  std::atomic<std::size_t> count_{0};
};

}  // namespace bn::hw
