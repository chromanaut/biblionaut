#include "hw/task_numbers.h"

#include <gtest/gtest.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace {

using bn::hw::TaskNumbers;

// The lock that guards the table's additions, as the firmware's trace lock
// does.
class TestLock {
 public:
  void Lock() noexcept { mutex_.lock(); }
  void Unlock() noexcept { mutex_.unlock(); }

 private:
  std::mutex mutex_;
};

TEST(TaskNumbers, NumbersTasksInTheOrderOfTheirFirstRequest) {
  TaskNumbers<int, 2> numbers;
  TestLock lock;
  EXPECT_EQ(numbers.Count(), 0u);
  EXPECT_EQ(numbers.NumberOf(7, lock), std::optional<std::uint8_t>{0});
  EXPECT_EQ(numbers.NumberOf(3, lock), std::optional<std::uint8_t>{1});
  EXPECT_EQ(numbers.NumberOf(7, lock), std::optional<std::uint8_t>{0});
  EXPECT_EQ(numbers.NumberOf(9, lock), std::nullopt);  // The table is full.
  EXPECT_EQ(numbers.NumberOf(3, lock), std::optional<std::uint8_t>{1});
  EXPECT_EQ(numbers.Count(), 2u);
}

// More threads than the table holds request their numbers at once, as the
// firmware's tasks do on two cores when they first record a trace. Each thread
// requests its number many times, and searches the table without the lock while
// other threads add themselves to it. Every thread must get the same answer
// each time, and the numbers must go to as many threads as the table holds, one
// each. The threads run through many tables in turn, so that many searches
// overlap additions. Under ThreadSanitizer (the threads preset), a read of an
// entry that nothing orders after its write fails the test as well.
TEST(TaskNumbers, GivesEveryNumberToOneThreadWhenMoreThreadsThanItHoldsRequestAtOnce) {
  constexpr std::size_t kSize = 12;
  constexpr std::size_t kThreads = 16;
  constexpr std::size_t kTables = 500;
  constexpr std::uint32_t kAsks = 20;
  constexpr std::int16_t kNone = -1;

  struct Table {
    TaskNumbers<int, kSize> numbers;
    TestLock lock;
  };
  std::vector<Table> tables(kTables);
  // Each thread's number from each table, and how many of its answers
  // differed from its first one. Each thread writes only its own entries.
  std::vector<std::int16_t> given(kTables * kThreads, kNone);
  std::vector<std::uint32_t> changed(kThreads, 0);
  std::atomic<bool> go{false};

  std::vector<std::thread> threads;
  threads.reserve(kThreads);
  for (std::size_t t = 0; t < kThreads; ++t) {
    threads.emplace_back([&tables, &given, &changed, &go, t] {
      const int task = static_cast<int>(t) + 1;
      while (!go.load(std::memory_order_acquire)) {
        std::this_thread::yield();
      }
      for (std::size_t table = 0; table < kTables; ++table) {
        const std::optional<std::uint8_t> first = tables[table].numbers.NumberOf(task, tables[table].lock);
        given[(table * kThreads) + t] = first ? std::int16_t{*first} : kNone;
        for (std::uint32_t ask = 1; ask < kAsks; ++ask) {
          if (tables[table].numbers.NumberOf(task, tables[table].lock) != first) {
            ++changed[t];
          }
        }
      }
    });
  }
  go.store(true, std::memory_order_release);
  for (std::thread& thread : threads) {
    thread.join();
  }

  for (std::size_t t = 0; t < kThreads; ++t) {
    EXPECT_EQ(changed[t], 0u) << "thread " << t;
  }
  std::size_t wrongTables = 0;
  for (std::size_t table = 0; table < kTables; ++table) {
    std::vector<std::uint8_t> holders(kSize, 0);
    std::size_t numbered = 0;
    for (std::size_t t = 0; t < kThreads; ++t) {
      const std::int16_t number = given[(table * kThreads) + t];
      if (number == kNone) {
        continue;
      }
      ++numbered;
      if (number >= 0 && static_cast<std::size_t>(number) < kSize) {
        ++holders[static_cast<std::size_t>(number)];
      }
    }
    bool right = numbered == kSize && tables[table].numbers.Count() == kSize;
    for (const std::uint8_t holder : holders) {
      right = right && holder == 1;
    }
    wrongTables += right ? 0 : 1;
  }
  EXPECT_EQ(wrongTables, 0u);
}

}  // namespace
