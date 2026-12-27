#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <string_view>

#include "core/crash.h"

// The reason that a crash report gives when the watchdog stops the firmware:
// which of the watched tasks did not report in time.
//
// The task that the report describes is the one that was running when the
// time ran out, and that need not be a late one. A task that waits for
// something that never comes is not running, so the idle task runs in its
// place, and only the reason then names the task that waits.
//
// ESP-IDF lists the late tasks as text, one message at a time
// (esp_task_wdt_print_triggered_tasks()): a heading, and then for each task a
// new line that ends in "- ", its name, and the core it runs on. Take() takes
// those messages. It allocates nothing and takes no lock, so the watchdog's
// interrupt can call it.

namespace bn::hw {

class LateTasks {
 public:
  // Takes the list's next message, and keeps it if it is a task's name. A name
  // that would leave no room for the end of the sentence is left out.
  void Take(std::string_view message) noexcept {
    if (!nameNext_) {
      nameNext_ = message.ends_with(kBeforeName);
      return;
    }
    nameNext_ = false;
    const std::string_view before = end_ == 0 ? kStart : kBetween;
    if (end_ + before.size() + message.size() + kEnd.size() > text_.size()) {
      return;
    }
    end_ = Put(message, Put(before, end_));
    length_ = Put(kEnd, end_);
  }

  // "watchdog: main did not report in time", with each late task's name, or
  // the same of "a watched task" if the list named none.
  std::string_view Reason() const noexcept { return length_ == 0 ? kNoName : std::string_view(text_.data(), length_); }

 private:
  static constexpr std::string_view kBeforeName = "- ";
  static constexpr std::string_view kStart = "watchdog: ";
  static constexpr std::string_view kBetween = ", ";
  static constexpr std::string_view kEnd = " did not report in time";
  static constexpr std::string_view kNoName = "watchdog: a watched task did not report in time";
  // A report's reason ends in a null.
  static constexpr std::size_t kMostText = sizeof(core::CrashReport::reason) - 1;

  // Writes `piece` at `at`, and returns where it ends.
  std::size_t Put(std::string_view piece, std::size_t at) noexcept {
    std::copy(piece.begin(), piece.end(), text_.begin() + static_cast<std::ptrdiff_t>(at));
    return at + piece.size();
  }

  // The sentence so far, complete after each name, and where its last name
  // ends, where the next one goes.
  std::array<char, kMostText> text_{};
  std::size_t length_ = 0;
  std::size_t end_ = 0;
  bool nameNext_ = false;
};

}  // namespace bn::hw
