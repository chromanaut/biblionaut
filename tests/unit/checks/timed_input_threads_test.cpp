#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <span>
#include <thread>

#include "checks/timed_input.h"
#include "core/input.h"

namespace {

using bn::checks::TimedInput;
using bn::core::Button;
using bn::core::InputEvent;
using bn::core::InputEventKind;

// Both threads read this clock, as the firmware's loop and its timer task both
// read ESP-IDF's clock.
std::uint64_t NowUs() {
  const auto now = std::chrono::steady_clock::now().time_since_epoch();
  return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(now).count());
}

constexpr std::array kButtons = {Button::kBack,  Button::kConfirm, Button::kLeft,
                                 Button::kRight, Button::kUp,      Button::kDown};

// Returns step `index` of the script for `round`. Each round has other buttons
// and kinds of events than the previous round. In some rounds, all steps are
// due at the same time. In others, they are one or two microseconds apart, so
// the application can read the first events while the timer still adds the
// rest.
TimedInput::Step StepOf(std::uint32_t round, std::size_t index) {
  return {.afterUs = static_cast<std::uint32_t>(index) * (round % 3),
          .button = kButtons[(round + index) % kButtons.size()],
          .kind = (round + index) % 2 == 0 ? InputEventKind::kPress : InputEventKind::kRelease};
}

// The test's thread represents the firmware's loop: it arms the scripts and
// reads their events. A second thread represents the timer task, and calls
// Sample(). The threads share the script and the events, and only TimedInput
// orders their reads and writes. ThreadSanitizer (the threads preset) fails the
// test if nothing orders two conflicting accesses, even if the results are
// correct.
//
// The test cannot find two kinds of fault, so check Arm() and Sample() for both
// by reading the code. First, two atomics order the accesses to a script: the
// flag that arms it, and the count of its events. ThreadSanitizer reports
// nothing if only the flag's ordering is missing. Second, Arm() must wait until
// the timer has cleared the flag. The timer clears the flag just after it
// counts the last event, and the test cannot reliably call Arm() in that short
// time.
TEST(TimedInput, DeliversEachScriptThatOneThreadArmsWhileAnotherSamples) {
  constexpr std::uint32_t kRounds = 3000;
  // If a script is lost, the test fails at this limit instead of waiting
  // forever. Even on a busy computer, the rounds take far less time.
  constexpr std::uint64_t kLimitUs = 60'000'000;
  const std::uint64_t giveUpAt = NowUs() + kLimitUs;
  TimedInput input;
  // Set after the last round to end the timer's thread. The firmware's timer
  // task never ends.
  std::atomic<bool> over{false};
  std::uint32_t wakes = 0;  // How often the firmware's timer would have woken the loop.
  std::thread timer([&input, &over, &wakes] {
    while (!over.load(std::memory_order_relaxed)) {
      if (input.Sample(NowUs())) {
        ++wakes;
      }
      std::this_thread::yield();
    }
  });

  std::array<TimedInput::Step, TimedInput::kCapacity> script{};
  std::uint32_t wrong = 0;
  std::uint32_t delivered = 0;  // The scripts whose events all arrived.
  bool lost = false;
  for (std::uint32_t round = 0; round < kRounds && !lost; ++round) {
    const std::size_t count = 1 + (round % TimedInput::kCapacity);
    for (std::size_t i = 0; i < count; ++i) {
      script[i] = StepOf(round, i);
    }
    // The loop may have read every event before the timer clears the flag, so
    // try again until Arm() succeeds.
    std::uint64_t armedAt = NowUs();
    while (!lost && !input.Arm(armedAt, std::span<const TimedInput::Step>(script).first(count))) {
      std::this_thread::yield();
      armedAt = NowUs();
      lost = armedAt > giveUpAt;
    }
    std::uint64_t last = armedAt;
    for (std::size_t i = 0; i < count && !lost;) {
      InputEvent event{};
      if (!input.Next(event)) {
        std::this_thread::yield();
        lost = NowUs() > giveUpAt;
        continue;
      }
      // The time of an event is never before its step was due, or before the
      // time of the previous event.
      const bool right = event.button == script[i].button && event.kind == script[i].kind &&
                         event.timeUs >= armedAt + script[i].afterUs && event.timeUs >= last;
      wrong += right ? 0U : 1U;
      last = event.timeUs;
      ++i;
    }
    InputEvent extra{};
    wrong += input.Next(extra) ? 1U : 0U;
    delivered += lost ? 0U : 1U;
  }
  over.store(true, std::memory_order_relaxed);
  timer.join();
  EXPECT_EQ(delivered, kRounds) << "a script was lost";
  EXPECT_EQ(wrong, 0U);
  EXPECT_TRUE(input.Idle());
  // Each script has at least one event, and each Sample() that added events
  // returned true.
  EXPECT_GE(wakes, kRounds);
}

}  // namespace
