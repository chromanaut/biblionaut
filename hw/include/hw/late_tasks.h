#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <string_view>

#include "core/crash.h"

// Writes the reason of a crash report when the watchdog stops the firmware: the
// names of the tasks that did not report in time.
//
// The rest of the report describes the task that was running, which may not be
// a late task. A task that waits forever is not running, so only this reason
// names it.
//
// ESP-IDF lists the late tasks as text, one message at a time
// (esp_task_wdt_print_triggered_tasks()). A heading comes first, and then three
// messages for each task: a new line that ends in "- ", the task's name, and
// its core. Take() receives those messages. It allocates nothing and takes no
// lock, so the watchdog's interrupt can call it.

namespace bn::hw {

class LateTasks {
 public:
  // Receives the list's next message. If the message is a task's name, and the
  // name fits, adds it to the reason.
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

  // Returns the reason, such as "watchdog: main did not report in time". If the
  // list named no task, the reason is about "a watched task".
  std::string_view Reason() const noexcept { return length_ == 0 ? kNoName : std::string_view(text_.data(), length_); }

 private:
  static constexpr std::string_view kBeforeName = "- ";
  static constexpr std::string_view kStart = "watchdog: ";
  static constexpr std::string_view kBetween = ", ";
  static constexpr std::string_view kEnd = " did not report in time";
  static constexpr std::string_view kNoName = "watchdog: a watched task did not report in time";
  // Leave room for the null at the end of a report's reason.
  static constexpr std::size_t kMostText = sizeof(core::CrashReport::reason) - 1;

  // Writes `piece` at `at`, and returns its end.
  std::size_t Put(std::string_view piece, std::size_t at) noexcept {
    std::ranges::copy(piece, text_.begin() + static_cast<std::ptrdiff_t>(at));
    return at + piece.size();
  }

  // The reason, which is a full sentence after each name. length_ is its end,
  // and end_ is where the next name goes.
  std::array<char, kMostText> text_{};
  std::size_t length_ = 0;
  std::size_t end_ = 0;
  bool nameNext_ = false;
};

}  // namespace bn::hw
