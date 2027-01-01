#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>

// Gives each task a small number, in the order in which the tasks first request
// a number. Each trace record stores the number of its task
// (core::TraceSync::CurrentTask()).
//
// A task requests its number for every record, on either core, so NumberOf()
// searches the table without a lock. Only a task without a number takes the
// lock, to add itself. The table only grows. NumberOf() writes an entry before
// it releases the new count, and a search acquires the count, so the search
// sees every entry below it. thread_tests runs many threads through one table
// (docs/checks.md).

namespace bn::hw {

// `Task` identifies a task and compares with ==, as a FreeRTOS task handle
// does. The table holds at most `Size` tasks.
template <typename Task, std::size_t Size>
class TaskNumbers {
  static_assert(Size <= 256, "A task's number must fit in a byte.");

 public:
  // Returns the number of `task`, which must be the calling task, or nothing if
  // the table is full. `lock` provides Lock() and Unlock(), and every call must
  // pass the same lock.
  template <typename Lock>
  std::optional<std::uint8_t> NumberOf(Task task, Lock& lock) noexcept {
    const std::size_t known = count_.load(std::memory_order_acquire);
    for (std::size_t i = 0; i < known; ++i) {
      if (tasks_[i] == task) {
        return static_cast<std::uint8_t>(i);
      }
    }

    // Other tasks may have added themselves since the search, but only this
    // task adds itself.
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
